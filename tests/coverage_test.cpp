// SPDX-License-Identifier: GPL-3.0-or-later
#include "coverage.h"

#include <gtest/gtest.h>

#include "scan.h"
#include "temp_dir.h"

using namespace rsnr;

namespace {

std::vector<std::string> checksIn(const std::string& body) {
    std::vector<std::string> v;
    for (const auto& c : scanText("t.cpp", body).checks) v.push_back(std::to_string(c.line) + "-" + std::to_string(c.endLine) + " " + c.text);
    return v;
}
using Lines = std::vector<std::string>;

}  // namespace

TEST(Checks, AreFoundInTheBodyOfATest) {
    EXPECT_EQ(checksIn("void helper() { EXPECT_TRUE(a); }\nTEST(A, B) {\n  // EXPECT_TRUE(b);\n  const char* s = \"EXPECT_TRUE(c)\";\n  if (x) {\n    EXPECT_EQ(d,\n              \")\");\n  }\n}\nvoid other() { CHECK(e); }\n"),
              (Lines{"6-7 EXPECT_EQ(d, \")\")"}));
    EXPECT_EQ(checksIn("TEST_CASE(\"a\") {\n  CHECK(a);\n  CATCH_REQUIRE_THAT(b, c);\n  DOCTEST_CHECK_EQ(d, e);\n}\n"), (Lines{"2-2 CHECK(a)", "3-3 CATCH_REQUIRE_THAT(b, c)", "4-4 DOCTEST_CHECK_EQ(d, e)"}));
    EXPECT_EQ(checksIn("BOOST_AUTO_TEST_CASE(a) {\n  BOOST_TEST(a);\n  BOOST_CHECK_EQUAL(b, c);\n  BOOST_TEST_MESSAGE(\"x\");\n}\n"), (Lines{"2-2 BOOST_TEST(a)", "3-3 BOOST_CHECK_EQUAL(b, c)"}));
}

TEST(Checks, ThatMustNotBeReachedDoNotCount) {
    EXPECT_EQ(checksIn("TEST(A, B) {\n  FAIL();\n  ADD_FAILURE() << 1;\n  EXPECT_TRUE(false) << 2;\n  ASSERT_FALSE( true );\n  EXPECT_TRUE(!\"no\");\n  CHECK(false);\n  EXPECT_FALSE(false_);\n}\n"), (Lines{"8-8 EXPECT_FALSE(false_)"}));
    EXPECT_EQ(checksIn("TEST(A, B) {\n  EXPECT_TRUE(0 && \"no\");\n  EXPECT_FALSE(\"no\");\n  EXPECT_FALSE(true || x);\n  EXPECT_FALSE(1); CHECK(!true); CHECK_FALSE(!false);\n  ASSERT_TRUE(nullptr);\n  EXPECT_TRUE(0 < x);\n  EXPECT_FALSE(\"no\"_s == x);\n  EXPECT_EQ(0, x);\n  CHECK_EQ(false, x);\n  BOOST_CHECK_EQUAL(0, x);\n  EXPECT_FALSE(\"a, \\\"b)\" );\n}\n"),
              (Lines{"7-7 EXPECT_TRUE(0 < x)", "8-8 EXPECT_FALSE(\"no\"_s == x)", "9-9 EXPECT_EQ(0, x)", "10-10 CHECK_EQ(false, x)", "11-11 BOOST_CHECK_EQUAL(0, x)"}));
}

TEST(Checks, InAProcessThatDiesAreLeftOut) {
    EXPECT_EQ(checksIn("TEST(A, B) {\n  EXPECT_DEATH({\n    EXPECT_TRUE(a);\n  }, \"\");\n  EXPECT_TRUE(b);\n  ASSERT_EXIT(EXPECT_TRUE(c), x, \"\");\n}\n"),
              (Lines{"2-4 EXPECT_DEATH({ EXPECT_TRUE(a); }, \"\")", "5-5 EXPECT_TRUE(b)", "6-6 ASSERT_EXIT(EXPECT_TRUE(c), x, \"\")"}));
}

// The new process may leave with _exit(), and then nothing says what it has reached.
TEST(Checks, InATestThatForksAreLeftOut) {
    EXPECT_EQ(checksIn("TEST(A, B) {\n  EXPECT_TRUE(a);\n  if (fork() == 0) {\n    EXPECT_TRUE(b);\n    _exit(0);\n  }\n}\nTEST(A, C) {\n  if (::vfork () == 0) EXPECT_TRUE(c);\n}\nTEST(A, D) {\n  int fork = 1;\n  repo.fork();\n  EXPECT_TRUE(fork);\n}\n"),
              (Lines{"14-14 EXPECT_TRUE(fork)"}));
}

TEST(Checks, BelongToTheirTest) {
    // Each branch opens a brace, so the first body seems to have no end.
    const auto f = scanText("t.cpp", "TEST(A, One) {\n#if X\n  if (a) {\n#else\n  if (b) {\n#endif\n    EXPECT_TRUE(c);\n  }\n}\nTEST(A, Two) {\n  EXPECT_TRUE(d);\n}\n");
    ASSERT_EQ(f.checks.size(), 2u);
    EXPECT_EQ(f.checks[0].test, 0u);
    EXPECT_EQ(f.checks[1].test, 1u);
    EXPECT_EQ(f.tests[0].bodyEnd, 9);
    EXPECT_GE(f.tests[1].bodyEnd, 12);
}

TEST(Checks, ManyInEachOtherTakeNoTime) {
    std::string s = "TEST(A, B) {";
    for (int i = 0; i < 100000; ++i) s += "EXPECT_TRUE(";
    EXPECT_LT(scanText("t.cpp", s).checks.size(), 100u);
    s.clear();
    for (int i = 0; i < 100000; ++i) s += "TEST(A, B) {";
    EXPECT_EQ(scanText("t.cpp", s).tests.size(), 100000u);
}

TEST(Gcov, ReadsWhichLinesRan) {
    LineCounts l;
    EXPECT_EQ(readGcov("        -:    0:Source:/s/t.cpp\n        -:    0:Runs:1\n        -:    1:#include <x>\n        2:    2:TEST(A, B) {\n       1*:    3:  a();\n    #####:    4:  b();\n    =====:    5:  c(); // 7: 8:\n        0:    6:x\n    $$$$$:    7:y\n    %%%%%:    8:z\n"
                       "        -:    0:Source:sub/u.cpp\r\n        1:    9:  a();\r\n", "/b", l), "");
#ifndef _WIN32
    ASSERT_EQ(l.size(), 2u);
    EXPECT_TRUE(l["/b/sub/u.cpp"].at(9));
    std::string all;
    for (const auto& [n, r] : l["/s/t.cpp"]) all += std::to_string(n) + (r ? "+" : "-");
    EXPECT_EQ(all, "2+3+4-5-6-7-8-");
#endif
}

TEST(Gcov, AddsUpTheCopiesOfATemplate) {
    LineCounts l;
    EXPECT_EQ(readGcov("        -:    0:Source:/s/t.cpp\n        1:    3:  a();\n------------------\nvoid f<int>():\n    #####:    3:  a();\n------------------\nvoid f<bool>():\n        1:    3:  a();\n", "/b", l), "");
    EXPECT_EQ(readGcov("        -:    0:Source:/s/t.cpp\n    #####:    3:  a();\n", "/b", l), "");
    ASSERT_EQ(l.size(), 1u);
    EXPECT_TRUE(l.begin()->second.at(3));
}

TEST(Gcov, TakesNoNameForAComplaint) {
    LineCounts l;
    EXPECT_EQ(readGcov("        -:    0:Source:/s/corrupt_test.cpp\n        1:    3:  a();\n------------------\n_ZN23Zip_corrupt_header_TestIiE8TestBodyEv:\n    #####:    4:  b();\n", "/b", l), "");
    ASSERT_EQ(l.size(), 1u);
    EXPECT_EQ(l.begin()->second.size(), 2u);
}

TEST(Gcov, SaysWhatIsWrong) {
    LineCounts l;
    EXPECT_EQ(readGcov("t.gcda:stamp mismatch with notes file\n        -:    0:Source:/s/t.cpp\n    #####:    3:  a();\n", "/b", l), "t.gcda:stamp mismatch with notes file");
    EXPECT_NE(readGcov("t.gcno:version 'B33*', prefer 'B14*'\n", "/b", l), "");
    EXPECT_NE(readGcov("t.gcno:cannot open notes file\n", "/b", l), "");
    EXPECT_TRUE(l.empty());
}

TEST(Gcov, IsTheOneOfTheCompiler) {
#ifdef _WIN32
    GTEST_SKIP() << "there is no gcov for Visual C++";
#else
    TempDir dir;
    const auto d = fs::canonical(dir.path());
    auto tool = [&](const std::string& name) {
        dir.write(name, "");
        fs::permissions(d / name, fs::perms::owner_all);
        return (d / name).string();
    };
    for (const char* c : {"g++", "g++-13", "x86_64-linux-gnu-g++-12", "clang++-18", "clang++", "odd"}) tool(c);
    EXPECT_EQ(gcovOf(d / "g++-13"), Lines{});
    EXPECT_EQ(gcovOf(d / "g++-13"), Lines{});
    const auto plain = tool("gcov"), old = tool("gcov-13"), cross = tool("x86_64-linux-gnu-gcov-12"), llvm = tool("llvm-cov-18");
    EXPECT_EQ(gcovOf(d / "g++"), Lines{plain});
    EXPECT_EQ(gcovOf(d / "g++-13"), Lines{old});
    EXPECT_EQ(gcovOf(d / "x86_64-linux-gnu-g++-12"), Lines{cross});
    EXPECT_EQ(gcovOf(d / "clang++-18"), (Lines{llvm, "gcov"}));
    EXPECT_EQ(gcovOf(d / "clang++"), Lines{});
    EXPECT_EQ(gcovOf(d / "odd"), Lines{});
    fs::create_symlink(d / "g++-13", d / "c++");
    EXPECT_EQ(gcovOf(d / "c++"), Lines{old});
#endif
}
