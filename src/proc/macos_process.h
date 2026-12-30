// license:BSD-3-Clause
// Experimental process-group lifecycle primitive for the local macOS port.
// It is not a sandbox; descendants can leave the group. Single owner only:
// no other thread or signal handler may reap the child.
#pragma once

#include <string>
#include <sys/types.h>
#include <vector>

namespace vpmu_proc {

class macos_process {
public:
    macos_process() = default;
    ~macos_process();
    macos_process(const macos_process &) = delete;
    macos_process &operator=(const macos_process &) = delete;

    bool start(const std::string &executable, const std::vector<std::string> &arguments,
               const std::vector<std::string> &environment, const std::string &working_directory,
               std::string &error, const std::string &log_path = std::string(), int inherited_fd = -1);
    bool poll(bool &running, int &status, std::string &error);
    bool pause(std::string &error);
    bool resume(std::string &error);
    bool stop(std::string &error);
    pid_t pid() const { return pid_; }
    bool cleanup_uncertain() const { return cleanup_uncertain_; }

private:
    bool signal_group(int signal, std::string &error);
    bool cleanup_signal(int signal, std::string &error);
    bool reap(std::string &error);
    pid_t pid_ = 0;
    int status_ = 0;
    bool cleanup_uncertain_ = false;
};

} // namespace vpmu_proc
