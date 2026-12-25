// SPDX-License-Identifier: GPL-3.0-or-later
#include "util.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rsnr {

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd, std::chrono::seconds timeout) {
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
        close(out[0]);
        close(err[0]);
        if (dir.empty() || chdir(dir.c_str()) == 0) execvp(args[0], args.data());
        int e = errno;
        [[maybe_unused]] auto n = write(err[1], &e, sizeof e);
        _exit(127);
    }
    setpgid(pid, pid);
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
    }
    close(out[0]);
    if (r.timedOut) kill(-pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return r;
}

ScratchDir::ScratchDir() {
    std::string t = (fs::temp_directory_path() / "rsneverran-XXXXXX").string();
    if (!mkdtemp(t.data())) throw CannotCheck("cannot create a temporary directory");
    path_ = t;
}
ScratchDir::~ScratchDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw CannotCheck("cannot read " + p.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return std::move(ss).str();
}

void writeFile(const fs::path& p, const std::string& text) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << text;
    out.close();
    if (!out) throw CannotCheck("cannot write " + p.string());
}

std::vector<std::string> splitLines(std::string_view text) {
    std::vector<std::string> v;
    while (!text.empty()) {
        auto n = text.find('\n');
        auto line = text.substr(0, n);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        v.emplace_back(line);
        if (n == std::string_view::npos) break;
        text.remove_prefix(n + 1);
    }
    return v;
}

std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

std::string textHash(std::string_view text) {
    std::uint64_t h = 1469598103934665603ull;
    for (char c : text) {
        if (c == '\r') continue;
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

std::string relativeInside(const fs::path& p, const fs::path& root) {
    std::error_code ec;
    fs::path full = fs::weakly_canonical(p, ec);
    if (ec) full = p.lexically_normal();
    std::string rel = full.lexically_relative(root).generic_string();
    if (rel.empty() || rel == "." || rel == ".." || startsWith(rel, "../")) return "";
    return rel;
}

}  // namespace rsnr
