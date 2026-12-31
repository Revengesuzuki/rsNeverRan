// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <atomic>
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

volatile std::sig_atomic_t waitingFor = 0, stoppedBy = 0;
std::atomic<int> pending = 0;
static_assert(std::atomic<int>::is_always_lock_free);
constexpr int kSignals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};

void stopBoth(int signal) {
    if (waitingFor > 0) kill(-static_cast<pid_t>(waitingFor), SIGKILL);
    if (pending > 0 && stoppedBy == 0) { stoppedBy = signal; return; }  // whoever asks twice does not wait
    std::signal(signal, SIG_DFL);
    raise(signal);
}

}  // namespace

void stopTogether() {
    // Without this our own files would become standard output if somebody closed that.
    for (int fd = open("/dev/null", O_RDWR); fd >= 0; fd = open("/dev/null", O_RDWR))
        if (fd > 2) { close(fd); break; }
    for (const int s : kSignals)
        if (std::signal(s, stopBoth) == SIG_IGN) std::signal(s, SIG_IGN);  // nohup
}

Pending::Pending() { ++pending; }
Pending::~Pending() {
    if (--pending > 0 || stoppedBy == 0) return;
    std::signal(stoppedBy, SIG_DFL);
    raise(stoppedBy);
}
void stopIfAsked() {
    if (stoppedBy != 0) throw Stopped();
}

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd, std::chrono::seconds timeout, const Environment& env, bool withErrors, std::size_t maxOutput) {
    stopIfAsked();
    RunResult r;
    int out[2], err[2];  // err carries errno if exec fails
    if (pipe(out) != 0) return r;
    if (pipe(err) != 0) { close(out[0]); close(out[1]); return r; }
    // The program gets the end for writing as its output and must not hand on a second one.
    for (const int fd : {err[1], out[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);

    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const std::string dir = cwd.string();

    // Until we know whom to stop, a signal has to wait.
    sigset_t ours, before;
    sigemptyset(&ours);
    for (const int s : kSignals) sigaddset(&ours, s);
    sigprocmask(SIG_BLOCK, &ours, &before);
    pid_t pid = fork();
    if (pid < 0) {
        sigprocmask(SIG_SETMASK, &before, nullptr);
        for (int fd : {out[0], out[1], err[0], err[1]}) close(fd);
        return r;
    }
    if (pid == 0) {
        setpgid(0, 0);
        for (const int s : kSignals) if (std::signal(s, SIG_DFL) == SIG_IGN) std::signal(s, SIG_IGN);
        sigprocmask(SIG_SETMASK, &before, nullptr);
        int null = open("/dev/null", O_RDWR | O_CLOEXEC);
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
    sigprocmask(SIG_SETMASK, &before, nullptr);
    close(out[1]);
    close(err[1]);
    int e = 0;
    r.started = read(err[0], &e, sizeof e) <= 0;
    close(err[0]);

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    char buf[65536];
    bool ended = false;  // what it wrote last may still be in the pipe
    while (true) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { r.timedOut = true; break; }
        pollfd p{out[0], POLLIN, 0};
        const int n = poll(&p, 1, static_cast<int>(std::min<decltype(left)>(left, ended ? 0 : 100)));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) break;
        if (n == 0) {  // something that the program started may hold its output open
            if (ended) break;
            siginfo_t done{};
            ended = waitid(P_PID, static_cast<id_t>(pid), &done, WEXITED | WNOWAIT | WNOHANG) == 0 && done.si_pid == pid;
            continue;
        }
        ssize_t got = read(out[0], buf, sizeof buf);
        if (got <= 0) break;
        r.out.append(buf, static_cast<std::size_t>(got));
        if (r.out.size() > maxOutput) { r.timedOut = true; break; }
    }
    close(out[0]);
    if (r.timedOut) kill(-pid, SIGKILL);
    while (true) {  // it may have closed its output and still run
        siginfo_t done{};
        if (waitid(P_PID, static_cast<id_t>(pid), &done, WEXITED | WNOWAIT | (r.timedOut ? 0 : WNOHANG)) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (done.si_pid == pid) break;
        if (std::chrono::steady_clock::now() >= deadline) { r.timedOut = true; kill(-pid, SIGKILL); }
        else poll(nullptr, 0, 5);
    }
    kill(-pid, SIGKILL);  // what it left running. The number is still taken, because nobody has collected it.
    waitingFor = 0;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    stopIfAsked();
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
