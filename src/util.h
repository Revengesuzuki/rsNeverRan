// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rsnr {

namespace fs = std::filesystem;

// Something could not be checked. main() turns this into exit code 2.
struct CannotCheck : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct RunResult {
    int code = -1;          // exit code, or 128 + signal
    bool started = false;
    bool timedOut = false;
    std::string out;        // stdout only
};

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd,
              std::chrono::seconds timeout = std::chrono::seconds(120));

// A private directory for our own scratch files, removed at the end.
class ScratchDir {
public:
    ScratchDir();
    ~ScratchDir();
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    fs::path operator/(const std::string& name) const { return path_ / name; }

private:
    fs::path path_;
};

std::string readFile(const fs::path& p);              // throws CannotCheck
void writeFile(const fs::path& p, const std::string& text);
std::vector<std::string> splitLines(std::string_view text);
std::string trim(std::string_view s);
bool startsWith(std::string_view s, std::string_view p);
bool endsWith(std::string_view s, std::string_view p);

// FNV-1a over the text with CR removed, so CRLF checkouts hash the same.
std::string textHash(std::string_view text);

// Path relative to root with forward slashes, or "" when p is outside root.
std::string relativeInside(const fs::path& p, const fs::path& root);

}  // namespace rsnr
