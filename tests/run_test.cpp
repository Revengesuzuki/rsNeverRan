// SPDX-License-Identifier: GPL-3.0-or-later
// Starting programs works differently on Windows, so its edges are tested here.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>

#include "temp_dir.h"
#include "util.h"

using namespace rsnr;

namespace {
std::vector<std::string> cmake(std::vector<std::string> args) {
    args.insert(args.begin(), {RSNR_CMAKE, "-E"});
    return args;
}
}  // namespace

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

TEST(Run, UsesTheWorkingDirectory) {
    TempDir dir;
    dir.write("here.txt", "text");
    EXPECT_EQ(run(cmake({"cat", "here.txt"}), dir.path()).out, "text");
}
