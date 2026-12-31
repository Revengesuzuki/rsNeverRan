// SPDX-License-Identifier: GPL-3.0-or-later
// What programs write about skipped tests, copied from GoogleTest 1.14, Catch2 3.4 and Boost.Test 1.83.
#include "results.h"

#include <gtest/gtest.h>

using namespace rsnr;

namespace {

const std::string kLine(79, '-');

// The reason, or "ran".
std::string of(const Results& r, const std::string& name) {
    std::string why;
    return r.skips(name, why) ? why : "ran";
}
std::string header(const std::string& name) { return kLine + "\n" + name + "\n" + kLine + "\nc.cpp:3\n" + std::string(79, '.') + "\n\n"; }

}  // namespace

TEST(Results, GoogleTest) {
    const auto r = readOutput("[==========] Running 5 tests from 2 test suites.\n"
                              "[ RUN      ] A.Runs\nno line end[       OK ] A.Runs (0 ms)\n"
                              "[ RUN      ] A.Skips\r\ng.cpp:3: Skipped\r\nno GPU\r\nsecond line\r\n\r\n[  SKIPPED ] A.Skips (0 ms)\r\n"
                              "[ RUN      ] I/P.Q/0\n\x1B[0;32mg.cpp(9): Skipped\n\n\n\x1B[0;32m[  SKIPPED ] \x1B[mI/P.Q/0 (12 ms)\n"
                              "[ RUN      ] I/P.Q/1\n[  FAILED  ] I/P.Q/1, where GetParam() = (1, 2) (0 ms)\n"
                              "[ RUN      ] A.Plain\n[  SKIPPED ] A.Plain (0 ms)\n"
                              "[ RUN      ] A.Crashes\n"
                              "[  PASSED  ] 1 test.\n[  SKIPPED ] 3 tests, listed below:\n[  SKIPPED ] A.Skips\n");
    EXPECT_EQ(of(r, "A.Runs"), "ran");
    EXPECT_EQ(of(r, "A.Skips"), "no GPU");
    EXPECT_EQ(of(r, "I/P.Q/0"), "");
    EXPECT_EQ(of(r, "I/P.Q/1"), "ran");
    EXPECT_EQ(of(r, "A.Plain"), "") << "the reason belongs to another test";
    EXPECT_EQ(of(r, "A.Crashes"), "ran");
    EXPECT_EQ(r.skipped.size(), 3u);
    EXPECT_EQ(of(readOutput("[  SKIPPED ] A.B (0 ms)\n[       OK ] A.B (0 ms)\n"), "A.B"), "ran") << "one of two rounds is enough";
}

TEST(Results, AnEnvironmentOfGoogleTestMaySkipEverything) {
    const std::string start = "[==========] Running 2 tests from 1 test suite.\n[----------] Global test environment set-up.\n", end = "[==========] 2 tests from 1 test suite ran. (0 ms total)\n[  PASSED  ] 2 tests.\n";
    EXPECT_EQ(of(readOutput(start + "e.cpp:5: Skipped\nno server\n\n" + end), "A.B"), "no server");
    EXPECT_EQ(of(readOutput(start + end), "A.B"), "its environment skips all tests");
    EXPECT_EQ(of(readOutput(start + "e.cpp:5: Skipped\nno server\n"), "A.B"), "ran") << "it did not come to an end";
    EXPECT_EQ(of(readOutput(start + "[ RUN      ] A.B\n" + end), "A.B"), "ran");
    EXPECT_EQ(of(readOutput("[==========] Running 0 tests from 0 test suites.\n[==========] 0 tests from 0 test suites ran. (0 ms total)\n[  PASSED  ] 0 tests.\n"), "A.B"), "ran") << "a filter did that";
}

TEST(Results, Catch2) {
    const std::string skipped = "c.cpp:3: SKIPPED:\nexplicitly with message:\n  no GPU\n\n", end = std::string(79, '=') + "\n";
    EXPECT_EQ(of(readOutput(header("one") + skipped + end + "test cases: 1 | 1 skipped\nassertions: - none -\n"), "one"), "no GPU");
    EXPECT_EQ(of(readOutput(header("one") + "c.cpp:3: SKIPPED:\n\n" + end + "test cases: 3 | 2 passed | 1 skipped\n"), "one"), "");
    // A long name goes over several lines.
    const auto r = readOutput(header("a long name that\nwas wrapped") + skipped + header("half\n  a section") + skipped + end + "test cases: 4 | 2 passed | 2 skipped\n");
    EXPECT_EQ(of(r, "a long name that was wrapped"), "no GPU");
    EXPECT_EQ(of(r, "half"), "ran") << "another section may have run";
    EXPECT_EQ(of(readOutput(header("one") + skipped + end + "test cases: 2 | 2 skipped\n"), "one"), "ran") << "the numbers do not fit";
    EXPECT_EQ(of(readOutput(header("one") + skipped), "one"), "ran") << "it did not come to an end";
}

TEST(Results, BoostTest) {
    const auto r = readOutput("b.cpp(6): Test case \"s/pre\" is skipped because precondition failed\n\x1B[1;33;49mb.cpp(7): Test case \"off\" is skipped because disabled\n"
                              "b.cpp(8): Test suite \"w\" is skipped because no server\n");
    EXPECT_EQ(of(r, "s/pre"), "precondition failed");
    EXPECT_EQ(of(r, "off"), "ran") << "that is another cause";
    EXPECT_EQ(of(r, "w/in/one"), "no server");
    EXPECT_EQ(of(r, "wide"), "ran");
}

TEST(Results, TheLogOfCTest) {
    const auto log = readTestLog("Start testing: now\r\n----------\r\n1/2 Testing: a b\r\n1/2 Test: a b\r\nCommand: \"t\"\r\nOutput:\r\n----------\r\n"
                                 "[  SKIPPED ] A.B (0 ms)\r\n2/2 Testing: no entry\r\nno line end<end of output>\r\nTest Passed.\r\n"
                                 "2/2 Testing: c\nOutput:\n----------\n[       OK ] A.B (0 ms)\n<end of output>\n1/2 Testing: a b\nOutput:\n----\n[  SKIPPED ] A.C (0 ms)\n<end of output>\n");
    ASSERT_EQ(log.size(), 2u);
    EXPECT_EQ(of(log.at("a b"), "A.B"), "");
    EXPECT_EQ(of(log.at("a b"), "A.C"), "") << "it was started twice";
    EXPECT_EQ(of(log.at("c"), "A.B"), "ran");
    for (const std::string broken : {"", "1/2 Testing: a\n", "1/2 Testing: a\nOutput:\n", "1/2 Testing: a\nOutput:", "Output:\n<end of output>\n", "Start testing: now\nEnd testing: now\n"}) EXPECT_TRUE(readTestLog(broken).empty()) << broken;
}
