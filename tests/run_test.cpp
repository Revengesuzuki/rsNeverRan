// SPDX-License-Identifier: GPL-3.0-or-later
// Starting programs works differently on Windows, so its edges are tested here.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif
#ifdef __linux__
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "temp_dir.h"
#include "util.h"

using namespace rsnr;

namespace {
std::vector<std::string> cmake(std::vector<std::string> args) {
    args.insert(args.begin(), {RSNR_CMAKE, "-E"});
    return args;
}
}  // namespace

#ifdef __linux__
// run() gets this poll(). On a busy machine it may get no time right after poll() has given up.
static bool busy = false;
extern "C" int poll(pollfd* p, nfds_t n, int milliseconds) {
    timespec t{milliseconds / 1000, milliseconds % 1000 * 1'000'000L};
    const auto r = static_cast<int>(syscall(SYS_ppoll, p, n, milliseconds < 0 ? nullptr : &t, nullptr, 0));
    if (busy && r == 0 && milliseconds > 0) usleep(100'000);
    return r;
}

TEST(Run, ReadsWhatAProgramWritesAtItsEnd) {
    TempDir dir;
    busy = true;
    // One of them ends in the time between.
    for (const char* wait : {"0.13", "0.15", "0.17"}) EXPECT_EQ(run({"sh", "-c", std::string("sleep ") + wait + "; echo x"}, dir.path()).out, "x\n") << wait;
    busy = false;
}
#endif

TEST(Run, ArgumentsArriveUnchanged) {
    TempDir dir;
    for (const std::string a : {"plain", "two words", "", "say \"hi\"", "C:\\dir\\", "C:\\some dir\\", "a\\\"b c\\\\", "*.cpp", "%PATH%", "a;b", "tab\there"}) {
        const auto r = run(cmake({"echo", a}), dir.path());
        ASSERT_TRUE(r.started);
        EXPECT_EQ(splitLines(r.out), std::vector<std::string>{a});
    }
}

TEST(Run, EnvironmentIsChangedForTheProgramOnly) {
    TempDir dir;
    const auto r = run(cmake({"environment"}), dir.path(), std::chrono::seconds(60), {{"RSNR_ONE", "a b"}, {"RSNR_TWO", "x"}, {"RSNR_TWO", std::nullopt}});
    const auto lines = splitLines(r.out);
    EXPECT_EQ(std::count(lines.begin(), lines.end(), "RSNR_ONE=a b"), 1);
    EXPECT_EQ(r.out.find("RSNR_TWO"), std::string::npos);
    EXPECT_EQ(std::getenv("RSNR_ONE"), nullptr);
}

TEST(Run, ExitCodeTimeoutAndMissingProgram) {
    TempDir dir;
    EXPECT_EQ(run(cmake({"false"}), dir.path()).code, 1);
    const auto before = std::chrono::steady_clock::now();
    // The outer program waits for the inner one, so both have to go.
    const auto r = run(cmake({"env", "A=1", RSNR_CMAKE, "-E", "sleep", "30"}), dir.path(), std::chrono::seconds(1));
    EXPECT_TRUE(r.timedOut);
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(20));
    EXPECT_FALSE(run({"no-such-program-rsnr"}, dir.path()).started);
}

TEST(Run, StopsAProgramThatWritesTooMuch) {
    TempDir dir;
    dir.write("big", std::string(5'000'000, 'x'));
    const auto r = run(cmake({"cat", "big"}), dir.path(), std::chrono::seconds(60), {}, false, 1'000'000);
    EXPECT_TRUE(r.timedOut);
    EXPECT_LT(r.out.size(), 2'000'000u);
    EXPECT_EQ(run(cmake({"cat", "big"}), dir.path()).out.size(), 5'000'000u);
}

#ifndef _WIN32
TEST(Run, StopsAProgramThatClosesItsOutputAndStays) {
    TempDir dir;
    const auto before = std::chrono::steady_clock::now();
    EXPECT_TRUE(run({"sh", "-c", "exec >&-; sleep 30"}, dir.path(), std::chrono::seconds(1)).timedOut);
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(20));
}
#endif

// Windows looks for a program in the current directory first.
TEST(Run, StartsNoProgramFromTheWorkingDirectory) {
    TempDir dir;
#ifdef _WIN32
    const char* name = "rsnr-planted.exe";
    _putenv("NoDefaultCurrentDirectoryInExePath=");  // or Windows does not do that
#else
    const char* name = "rsnr-planted";
#endif
    fs::copy_file(RSNR_CMAKE, dir.path() / name);
    const fs::path before = fs::current_path();
    fs::current_path(dir.path());
    const auto r = run({"rsnr-planted", "-E", "true"}, dir.path());
    fs::current_path(before);
    EXPECT_FALSE(r.started);
}

// "C:\\a b.exe" without quotes would start C:\\a.exe if there is one.
TEST(Run, StartsTheProgramWithTheSpace) {
    TempDir dir;
#ifdef _WIN32
    const std::string end = ".exe";
#else
    const std::string end;
#endif
    fs::copy_file(RSNR_CMAKE, dir.path() / ("a b" + end));
    dir.write("a" + end, "no program");
    fs::permissions(dir.path() / ("a" + end), fs::perms::owner_all);
    const auto r = run({(dir.path() / ("a b" + end)).string(), "-E", "true"}, dir.path());
    EXPECT_TRUE(r.started);
}

TEST(Files, HalfAFileIsNotLeft) {
    TempDir dir;
#ifndef _WIN32
    // With a limit for files the disk looks full.
    rlimit before{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &before), 0);
    rlimit small = before;
    small.rlim_cur = 5000;
    const auto handler = std::signal(SIGXFSZ, SIG_IGN);
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &small), 0);
    EXPECT_THROW(writeFile(dir.path() / "big", std::string(100'000, 'x')), CannotCheck);
    setrlimit(RLIMIT_FSIZE, &before);
    std::signal(SIGXFSZ, handler);
    EXPECT_EQ(fs::file_size(dir.path() / "big"), 0u);
#endif
    std::error_code ec;  // Windows may not allow links
    fs::create_symlink(dir.path() / "elsewhere", dir.path() / "link", ec);
    if (ec) return;
    EXPECT_THROW(writeFile(dir.path() / "link", "text"), CannotCheck);
    EXPECT_FALSE(fs::exists(dir.path() / "elsewhere"));
}

TEST(Run, UsesTheWorkingDirectory) {
    TempDir dir;
    dir.write("here.txt", "text");
    EXPECT_EQ(run(cmake({"cat", "here.txt"}), dir.path()).out, "text");
}
