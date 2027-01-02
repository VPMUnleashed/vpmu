// license:BSD-3-Clause
#include "macos_process.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace vpmu_proc {
namespace {
bool fail(std::string &error, const char *what, int code)
{
    error = std::string(what) + ": " + std::strerror(code);
    return false;
}
}

macos_process::~macos_process()
{
    std::string ignored;
    stop(ignored);
}

bool macos_process::start(const std::string &exe, const std::vector<std::string> &args,
                          const std::vector<std::string> &env, const std::string &cwd,
                          std::string &error, const std::string &log_path, int inherited_fd)
{
    error.clear();
    if (pid_) { error = "a child is already being managed"; return false; }
    if (exe.empty() || exe[0] != '/' || cwd.empty() || cwd[0] != '/') {
        error = "executable and working directory must be absolute paths";
        return false;
    }
    std::vector<char *> argv, envp;
    argv.push_back(const_cast<char *>(exe.c_str()));
    for (const auto &arg : args) argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);
    for (const auto &entry : env) envp.push_back(const_cast<char *>(entry.c_str()));
    envp.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc) return fail(error, "file actions", rc);
    posix_spawnattr_t attributes;
    rc = posix_spawnattr_init(&attributes);
    if (rc) { posix_spawn_file_actions_destroy(&actions); return fail(error, "spawn attributes", rc); }
    rc = posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
    if (!rc && !log_path.empty()) rc = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (!rc && !log_path.empty()) rc = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (!rc && !log_path.empty()) rc = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    if (!rc && inherited_fd >= 0) rc = posix_spawn_file_actions_addinherit_np(&actions, inherited_fd);
    if (!rc) rc = posix_spawnattr_setpgroup(&attributes, 0);
    short flags = POSIX_SPAWN_SETPGROUP;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    if (!log_path.empty()) flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    if (!rc) rc = posix_spawnattr_setflags(&attributes, flags);
    pid_t child = 0;
    if (!rc) rc = posix_spawn(&child, exe.c_str(), &actions, &attributes, argv.data(), envp.data());
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (rc) return fail(error, "spawn", rc);
    pid_ = child;
    status_ = 0;
    cleanup_uncertain_ = false;
    return true;
}

bool macos_process::poll(bool &running, int &status, std::string &error)
{
    error.clear();
    running = false;
    if (pid_) {
        siginfo_t info{};
        int rc;
        // Keep the leader waitable until the group has been signalled. Its PID
        // cannot be reused while it remains our unreaped child.
        do { rc = waitid(P_PID, pid_, &info, WEXITED | WNOHANG | WNOWAIT); } while (rc < 0 && errno == EINTR);
        if (rc < 0) {
            int code = errno;
            if (code == ECHILD) pid_ = 0;
            return fail(error, "waitid", code);
        }
        // Darwin may report a stopped child even when WEXITED was requested.
        // Treat state changes as live; only an actual exit justifies cleanup.
        if (!info.si_pid || info.si_code == CLD_STOPPED || info.si_code == CLD_CONTINUED || info.si_code == CLD_TRAPPED) running = true;
        else if (info.si_code == CLD_EXITED || info.si_code == CLD_KILLED || info.si_code == CLD_DUMPED) {
            // The leader exited: do not leave remaining group members running.
            if (!cleanup_signal(SIGKILL, error)) return false;
            if (!reap(error)) return false;
        } else { error = "waitid returned an unknown child state"; return false; }
    }
    status = status_;
    return true;
}

bool macos_process::signal_group(int sig, std::string &error)
{
    bool running;
    int status;
    if (!poll(running, status, error)) return false;
    if (!running) { error = "child is not running"; return false; }
    if (kill(-pid_, sig) != 0) return fail(error, "signal group", errno);
    return true;
}

bool macos_process::pause(std::string &error) { return signal_group(SIGSTOP, error); }
bool macos_process::resume(std::string &error) { return signal_group(SIGCONT, error); }

bool macos_process::cleanup_signal(int sig, std::string &error)
{
    if (kill(-pid_, sig) == 0 || errno == ESRCH) return true;
    // Darwin may return EPERM for a group containing only an unreaped zombie.
    // It may also indicate a real permission problem: report uncertainty rather
    // than claiming that all group members were successfully signalled.
    if (errno == EPERM) { cleanup_uncertain_ = true; return true; }
    return fail(error, "clean group", errno);
}

bool macos_process::stop(std::string &error)
{
    bool running;
    int status;
    if (!poll(running, status, error)) return false;
    if (!running) return true;
    // Keep the leader unreaped until after the final group signal, even if it
    // exits before its children. Grace period is experimental, not a policy.
    if (!cleanup_signal(SIGCONT, error)) return false;
    if (!cleanup_signal(SIGTERM, error)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    if (!cleanup_signal(SIGKILL, error)) return false;
    return reap(error);
}

bool macos_process::reap(std::string &error)
{
    int result = 0;
    pid_t ret;
    do { ret = waitpid(pid_, &result, 0); } while (ret < 0 && errno == EINTR);
    if (ret < 0) {
        int code = errno;
        if (code == ECHILD) pid_ = 0;
        return fail(error, "waitpid", code);
    }
    pid_ = 0;
    status_ = result;
    return true;
}

} // namespace vpmu_proc
