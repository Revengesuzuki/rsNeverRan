// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsnr {

namespace fs = std::filesystem;

// Something could not be checked. main() turns this into exit code 2.
struct CannotCheck : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct RunResult {
    int code = -1;          // exit code; after a signal 128 + its number
    bool started = false;
    bool timedOut = false;  // or it wrote more than maxOutput, and was stopped
    std::string out;        // stdout, and stderr if asked for
};

// Changes to the environment of a program. No value means the variable is removed.
using Environment = std::vector<std::pair<std::string, std::optional<std::string>>>;

RunResult run(const std::vector<std::string>& argv, const fs::path& cwd,
              std::chrono::seconds timeout = std::chrono::seconds(120), const Environment& env = {}, bool withErrors = false,
              std::size_t maxOutput = std::size_t{1} << 31);

// Stops the program that run() is waiting for if somebody stops us. Called once by main().
void stopTogether();

// There is something on the disk to put back or remove. While one of these lives, a signal does not end
// the program at once. run() and stopIfAsked() throw Stopped, and the last one to go ends it.
class Pending {
public:
    Pending();
    ~Pending();
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;
};
struct Stopped {};
void stopIfAsked();

std::string systemName();                 // "Linux x86_64"
bool isExecutable(const fs::path& p);

// A private directory for our own scratch files, removed at the end.
class ScratchDir {
public:
    explicit ScratchDir(const std::string& prefix = "rsneverran", const fs::path& in = fs::temp_directory_path());
    ~ScratchDir();
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    const fs::path& path() const { return path_; }
    fs::path operator/(const std::string& name) const { return path_ / name; }

private:
    Pending pending_;  // goes after the directory
    fs::path path_;
};

std::string readFile(const fs::path& p);              // throws CannotCheck
void writeFile(const fs::path& p, const std::string& text);
std::vector<std::string> splitLines(std::string_view text);
std::string trim(std::string_view s);
std::string toUtf8(std::string text);  // from UTF-16, if it begins with the mark of that
std::string_view withoutByteOrderMark(std::string_view text);
// One line of text from elsewhere, without control characters and commands for GitHub's log.
std::string printable(std::string_view s);
bool startsWith(std::string_view s, std::string_view p);
bool endsWith(std::string_view s, std::string_view p);

// FNV-1a over the text with CR removed, so CRLF checkouts hash the same.
std::string textHash(std::string_view text);

std::string slashes(std::string p);   // \ becomes / on Windows, where both separate directories
std::string foldCase(std::string p);  // lower case on Windows, unchanged elsewhere

// Path relative to root with forward slashes, or "" when p is outside root.
std::string relativeInside(const fs::path& p, const fs::path& root);

}  // namespace rsnr
