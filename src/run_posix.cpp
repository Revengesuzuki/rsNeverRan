// SPDX-License-Identifier: GPL-3.0-or-later
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include "util.h"

namespace rsnr {
namespace {

volatile std::sig_atomic_t waitingFor = 0;

void stopBoth(int signal) {
    if (waitingFor > 0) kill(-static_cast<pid_t>(waitingFor), SIGKILL);
    std::signal(signal, SIG_DFL);
    raise(signal);
}

}  // namespace

void stopTogether() {
    for (const int s : {SIGINT, SIGTERM, SIGHUP})
        if (std::signal(s, stopBoth) == SIG_IGN) std::signal(s, SIG_IGN);  // nohup
}

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd, std::chrono::seconds timeout, const Environment& env, bool withErrors, std::size_t maxOutput) {
    RunResult r;
    int out[2], err[2];  // err carries errno if exec fails
    if (pipe(out) != 0) return r;
    if (pipe(err) != 0) { close(out[0]); close(out[1]); return r; }
    fcntl(err[1], F_SETFD, FD_CLOEXEC);

    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const std::string dir = cwd.string();

    pid_t pid = fork();
    if (pid < 0) {
        for (int fd : {out[0], out[1], err[0], err[1]}) close(fd);
        return r;
    }
    if (pid == 0) {
        setpgid(0, 0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 2); }
        dup2(out[1], 1);
        if (withErrors) dup2(out[1], 2);
        close(out[0]);
        close(err[0]);
        for (const auto& [k, v] : env) {
            if (v) setenv(k.c_str(), v->c_str(), 1);
            else unsetenv(k.c_str());
        }
        if (dir.empty() || chdir(dir.c_str()) == 0) execvp(args[0], args.data());
        int e = errno;
        [[maybe_unused]] auto n = write(err[1], &e, sizeof e);
        _exit(127);
    }
    setpgid(pid, pid);
    waitingFor = pid;
    close(out[1]);
    close(err[1]);
    int e = 0;
    r.started = read(err[0], &e, sizeof e) <= 0;
    close(err[0]);

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    char buf[65536];
    while (true) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { r.timedOut = true; break; }
        pollfd p{out[0], POLLIN, 0};
        int n = poll(&p, 1, static_cast<int>(left));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { r.timedOut = n == 0; break; }
        ssize_t got = read(out[0], buf, sizeof buf);
        if (got <= 0) break;
        r.out.append(buf, static_cast<std::size_t>(got));
        if (r.out.size() > maxOutput) { r.timedOut = true; break; }
    }
    close(out[0]);
    if (r.timedOut) kill(-pid, SIGKILL);
    int status = 0;
    while (true) {  // it may have closed its output and still run
        const pid_t done = waitpid(pid, &status, r.timedOut ? 0 : WNOHANG);
        if (done == pid || (done < 0 && errno != EINTR)) break;
        if (done < 0) continue;
        if (std::chrono::steady_clock::now() >= deadline) { r.timedOut = true; kill(-pid, SIGKILL); }
        else poll(nullptr, 0, 5);
    }
    waitingFor = 0;
    r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return r;
}

std::string systemName() {
    utsname u{};
    return uname(&u) == 0 ? std::string(u.sysname) + " " + u.machine : "unknown";
}

bool isExecutable(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0;
}

}  // namespace rsnr
