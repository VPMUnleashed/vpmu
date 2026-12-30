// license:BSD-3-Clause
#include "../macos_process.h"

#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using vpmu_proc::macos_process;

static void check(bool value, const std::string &message)
{
    if (!value) throw std::runtime_error(message);
}

static bool wait_for_exit(macos_process &child, int &status, std::string &error)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        bool running = false;
        if (!child.poll(running, status, error)) return false;
        if (!running) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    error = "child did not exit in time";
    return false;
}

struct pipe_pair {
    int read_fd = -1;
    int write_fd = -1;
    ~pipe_pair() { if (read_fd >= 0) close(read_fd); if (write_fd >= 0) close(write_fd); }
};

static void check_pipe(int fd, bool expect_data)
{
    pollfd ready{fd, POLLIN | POLLHUP, 0};
    int ret;
    do { ret = ::poll(&ready, 1, 5000); } while (ret < 0 && errno == EINTR);
    check(ret > 0, "timed out waiting for synthetic process tree");
    char byte = 0;
    ssize_t count;
    do { count = read(fd, &byte, 1); } while (count < 0 && errno == EINTR);
    check(expect_data ? count == 1 && byte == 'R' : count == 0,
          expect_data ? "tree readiness" : "a tree member still holds the pipe");
}

static void check_tree(const char *executable, const char *cwd, bool leader_exits)
{
    pipe_pair pipe;
    int fds[2];
    check(::pipe(fds) == 0, "create test pipe");
    pipe.read_fd = fds[0];
    pipe.write_fd = fds[1];
    macos_process child;
    std::string error;
    check(child.start(executable, {"fixture-tree", std::to_string(pipe.write_fd), leader_exits ? "exit" : "stay"}, {}, cwd, error), error);
    close(pipe.write_fd);
    pipe.write_fd = -1;
    check_pipe(pipe.read_fd, true);
    if (leader_exits) {
        int status = 0;
        check(wait_for_exit(child, status, error), error);
        check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "leader exit status");
    } else {
        check(getpgid(child.pid()) == child.pid() && getpgrp() != child.pid(), "isolated process group");
        check(child.stop(error), error);
        bool running = false;
        int status = 0;
        check(child.poll(running, status, error) && !running && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL,
              "SIGTERM-resistant leader needed SIGKILL");
    }
    // Both leader and descendant inherited the write end. EOF means neither
    // still has it, regardless of when the OS reaps the orphaned descendant.
    check_pipe(pipe.read_fd, false);
}

static int run(int argc, char **argv)
{
    if (argc > 1 && std::strcmp(argv[1], "fixture") == 0) {
        char cwd[PATH_MAX];
        const char *value = std::getenv("VPMU_SYNTHETIC");
        if (argc != 4 || !getcwd(cwd, sizeof cwd) || std::strcmp(cwd, argv[2]) ||
            std::strcmp(argv[3], "spaces ; not a shell") || !value || std::strcmp(value, "test value")) return 3;
        return 23;
    }
    if (argc == 3 && std::strcmp(argv[1], "fixture-lifeline") == 0) {
        char byte = 0;
        return read(std::atoi(argv[2]), &byte, 1) == 0 ? 42 : 4;
    }
    if (argc == 4 && std::strcmp(argv[1], "fixture-tree") == 0) {
        int fd = std::atoi(argv[2]);
        if (signal(SIGTERM, SIG_IGN) == SIG_ERR) return 4;
        pid_t descendant = fork();
        if (descendant < 0) return 5;
        if (descendant == 0) { for (;;) pause(); }
        if (write(fd, "R", 1) != 1) return 6;
        if (std::strcmp(argv[3], "exit") == 0) return 0;
        for (;;) pause();
    }
    check(argc == 1, "unexpected test arguments");
    char executable[PATH_MAX];
    check(realpath(argv[0], executable) != nullptr, "resolve test executable");
    char cwd[PATH_MAX];
    check(getcwd(cwd, sizeof cwd) != nullptr, "getcwd");
    std::string error;
    macos_process child;
    check(!child.start("relative", {}, {}, cwd, error) && !error.empty(), "reject relative executable");
    check(!child.start("/no-such-vpmu-test-executable", {}, {}, cwd, error) && !error.empty(), "missing executable");
    check(!child.start(executable, {}, {}, "/no-such-vpmu-test-directory", error) && !error.empty(), "missing working directory");
    check(child.start(executable, {"fixture", cwd, "spaces ; not a shell"}, {"VPMU_SYNTHETIC=test value"}, cwd, error), error);
    int status = 0;
    check(wait_for_exit(child, status, error), error);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 23, "arguments, environment, cwd and exit status");
    check(!child.pause(error) && !error.empty(), "cannot pause an exited child");

    check(child.start("/bin/sleep", {"30"}, {}, cwd, error), error);
    check(!child.start("/bin/sleep", {"30"}, {}, cwd, error), "reject a second child");
    check(child.pause(error), error);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool stopped = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t state{};
        int ret = waitid(P_PID, child.pid(), &state, WNOHANG | WSTOPPED | WNOWAIT);
        check(ret == 0, "wait for stopped child");
        if (state.si_pid) { stopped = state.si_code == CLD_STOPPED; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(stopped, "child actually stopped");
    bool still_running = false;
    check(child.poll(still_running, status, error) && still_running, "a paused child must remain live");
    check(child.resume(error), error);
    check(child.stop(error), error);
    check(child.pid() == 0 && child.stop(error), "stop reaps child and is repeatable");
    check(child.poll(stopped, status, error) && !stopped && WIFSIGNALED(status), "termination status");
    int life[2];
    check(pipe(life) == 0, "create lifeline pipe");
    pipe_pair lifetime{life[0], life[1]};
    check(fcntl(life[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(life[1], F_SETFD, FD_CLOEXEC) == 0, "protect lifeline descriptors");
    check(child.start(executable, {"fixture-lifeline", std::to_string(life[0])}, {}, cwd, error, "/dev/null", life[0]), error);
    close(lifetime.read_fd); lifetime.read_fd = -1;
    close(lifetime.write_fd); lifetime.write_fd = -1;
    check(wait_for_exit(child, status, error) && WIFEXITED(status) && WEXITSTATUS(status) == 42, "lifeline inherited and closes on parent end");
    check(child.start("/bin/sleep", {"30"}, {}, cwd, error), error);
    check(child.pause(error), error);
    check(child.stop(error), "stop a paused child: " + error);
    check(child.pid() == 0, "paused child was reaped");
    check_tree(executable, cwd, false);
    check_tree(executable, cwd, true);
    std::puts("macOS synthetic process lifecycle passed");
    return 0;
}

int main(int argc, char **argv)
{
    try { return run(argc, argv); }
    catch (const std::exception &e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
