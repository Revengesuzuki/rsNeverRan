// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan.h"

#include <gtest/gtest.h>

#include "temp_dir.h"

using namespace rsnr;

namespace {
std::vector<std::string> names(std::string_view text) {
    std::vector<std::string> v;
    for (const auto& t : scanText("x.cpp", text).tests) v.push_back(t.fullName());
    return v;
}
using Names = std::vector<std::string>;
}  // namespace

TEST(Scan, FindsGoogleTestMacros) {
    EXPECT_EQ(names("TEST(A, B) {}\nTEST_F(C, D)\n{}\nTEST_P(E, F) {}\nTYPED_TEST(G, H) {}\n"), (Names{"A.B", "C.D", "E.F", "G.H"}));
}

TEST(Scan, SkipsCommentsStringsAndRawStrings) {
    EXPECT_EQ(names(R"x(
// TEST(A, LineComment) {}
/* TEST(A, BlockComment) {} */
const char* s = "TEST(A, String) {}";
const char* r = R"(TEST(A, Raw) {} " )";
const char* d = u8R"tag(TEST(A, RawTag) {} )" )tag";
TEST(A, Real) {}
)x"), Names{"A.Real"});
}

TEST(Scan, KeepsGoingAfterCharLiteralsAndDigitSeparators) {
    EXPECT_EQ(names("char q = '\"'; int n = 1'000'000; int h = 0xFF'FF; char e = '\\'';\nTEST(A, B) {}\n"), Names{"A.B"});
}

TEST(Scan, NeedsABody) {
    EXPECT_EQ(names("TEST(A, Declared);\nx = TEST(A, Call) + 1;\nobj.TEST(A, Member) {}\nTEST(A, B) // why\n{}\n"), Names{"A.B"});
}

TEST(Scan, IgnoresMacroDefinitions) {
    EXPECT_EQ(names("#define MY(x) \\\n  TEST(A, x) {}\nTEST(A, B) {}\n"), Names{"A.B"});
}

TEST(Scan, RecordsLinesOfMacrosSpreadOverLines) {
    const auto f = scanText("x.cpp", "\n\nTEST(Suite,\n     Name)\n{}\n");
    ASSERT_EQ(f.tests.size(), 1u);
    EXPECT_EQ(f.tests[0].line, 3);
    EXPECT_EQ(f.tests[0].endLine, 4);
}

TEST(Scan, RemembersTheInnermostCondition) {
    const auto f = scanText("x.cpp", "#ifdef A\n#if B > 1 // note\nTEST(S, One) {}\n#else\nTEST(S, Two) {}\n#endif\nTEST(S, Three) {}\n#endif\nTEST(S, Four) {}\n");
    ASSERT_EQ(f.tests.size(), 4u);
    EXPECT_EQ(f.tests[0].guard, "2:#if B > 1");
    EXPECT_EQ(f.tests[1].guard, "4:#else of #if B > 1");
    EXPECT_EQ(f.tests[2].guard, "1:#ifdef A");
    EXPECT_EQ(f.tests[3].guard, "");
}

TEST(Scan, ReadsCatch2NamesAndTags) {
    const auto f = scanText("x.cpp", R"x(
TEST_CASE("adds, \"quoted\"", "[math]") {}
TEST_CASE("split "
          "name", "[.][slow]") {}
SCENARIO("a user logs in") {}
TEST_CASE_METHOD(Fixture, "uses a fixture", "[!benchmark]") {}
CATCH_TEST_CASE("prefixed") {}
TEST_CASE() {}
)x");
    ASSERT_EQ(f.tests.size(), 6u);
    EXPECT_EQ(f.tests[0].fullName(), "adds, \"quoted\"");
    EXPECT_FALSE(f.tests[0].switchedOff());
    EXPECT_EQ(f.tests[1].fullName(), "split name");
    EXPECT_TRUE(f.tests[1].switchedOff());
    EXPECT_EQ(f.tests[2].fullName(), "Scenario: a user logs in");
    EXPECT_EQ(f.tests[3].fullName(), "uses a fixture");
    EXPECT_TRUE(f.tests[3].switchedOff());
    EXPECT_EQ(f.tests[4].fullName(), "prefixed");
    EXPECT_FALSE(f.tests[5].literalName);
}

TEST(Scan, ReadsDoctestDecorators) {
    const auto f = scanText("x.cpp", "TEST_CASE(\"a * b\" * doctest::description(\"x, y\") * doctest::skip()) {}\nTEST_CASE_FIXTURE(F, \"f\") {}\nTEST_CASE_TEMPLATE_DEFINE(\"d\", T, id) {}\n");
    ASSERT_EQ(f.tests.size(), 3u);
    EXPECT_EQ(f.tests[0].fullName(), "a * b");
    EXPECT_TRUE(f.tests[0].literalName);
    EXPECT_TRUE(f.tests[0].switchedOff());
    EXPECT_EQ(f.tests[1].fullName(), "f");
    EXPECT_TRUE(f.tests[2].needsInstance());
}

TEST(Scan, PutsBoostCasesIntoTheirSuites) {
    const auto f = scanText("x.cpp", "BOOST_AUTO_TEST_SUITE(a)\nBOOST_FIXTURE_TEST_SUITE(b, F)\nBOOST_AUTO_TEST_CASE(c, * utf::disabled()) {}\nBOOST_AUTO_TEST_SUITE_END()\n"
                                     "BOOST_DATA_TEST_CASE_F(F, d, x ^ y, p, q) {}\nBOOST_AUTO_TEST_SUITE_END()\nBOOST_FIXTURE_TEST_CASE(e, F) {}\n");
    ASSERT_EQ(f.tests.size(), 3u);
    EXPECT_EQ(f.tests[0].fullName(), "a/b/c");
    EXPECT_TRUE(f.tests[0].switchedOff());
    EXPECT_EQ(f.tests[1].fullName(), "a/d");
    EXPECT_EQ(f.tests[2].fullName(), "e");
    EXPECT_EQ(f.tests[2].framework, Framework::BoostTest);
}

TEST(Scan, KeepsTheLiteralPartsOfAMacroMadeName) {
    const auto f = scanText("x.cpp", "TEST_CASE(\"read \" TYPE \" field\") {}\nTEST_CASE(NAME \"ab\") {}\n");
    ASSERT_EQ(f.tests.size(), 2u);
    EXPECT_EQ(f.tests[0].pattern, "read * field");
    EXPECT_TRUE(wildcardMatch(f.tests[0].pattern, "read int32 field"));
    EXPECT_FALSE(wildcardMatch(f.tests[0].pattern, "write int32 field"));
    EXPECT_EQ(f.tests[1].pattern, "") << "too short to tell tests apart";
}

TEST(Scan, KnowsNamesBuiltByMacros) {
    const auto f = scanText("x.cpp", "TEST(SUITE(x), Name) {}\nTEST(DISABLED_A, B) {}\n");
    ASSERT_EQ(f.tests.size(), 2u);
    EXPECT_FALSE(f.tests[0].literalName);
    EXPECT_TRUE(f.tests[1].switchedOff());
}

TEST(ScanTree, TellsFrameworksApartByIncludes) {
    TempDir d;
    d.write("a.cpp", "#include \"helper.h\"\nTEST(A, Gtest) {}\n");
    d.write("util/helper.h", "#include <gtest/gtest.h>\n");
    d.write("b.cpp", "#include \"mine.h\"\nTEST(B, OwnMacro) {}\n");
    d.write("mine.h", "#define TEST(a, b) void a##b()\n");
    d.write("c.cpp", "#include <catch2/catch_test_macros.hpp>\nTEST_CASE(\"c\") {}\n");
    d.write("e.cpp", "#include <doctest/doctest.h>\nTEST_CASE(\"e\") {}\n");
    const auto t = scanTree(d.path(), {});
    EXPECT_EQ(t.files.at("a.cpp").tests[0].framework, Framework::GoogleTest);
    EXPECT_EQ(t.files.at("b.cpp").tests[0].framework, Framework::Unknown);
    EXPECT_EQ(t.files.at("c.cpp").tests[0].framework, Framework::Catch2);
    EXPECT_EQ(t.files.at("e.cpp").tests[0].framework, Framework::Doctest);
}

TEST(ScanTree, SkipsThirdPartyCodeAndSaysSo) {
    TempDir d;
    const std::string body = "#include <gtest/gtest.h>\nTEST(A, B) {}\n";
    d.write("test/a.cpp", body);
    d.write("third_party/x/a.cpp", body);
    d.write("libs/mod/a.cpp", body);
    d.write("old/a.cpp", body);
    d.write("external/ours/a.cpp", body);
    d.write("out/CMakeCache.txt", "");
    d.write("out/gen.cpp", body);
    d.write(".gitmodules", "[submodule \"mod\"]\n\tpath = libs/mod\n\turl = x\n");
    ScanOptions o;
    o.exclude = {"old"};
    o.include = {"external"};
    const auto t = scanTree(d.path(), o);
    EXPECT_EQ(t.testCount(Framework::GoogleTest), 2u);
    EXPECT_TRUE(t.files.count("external/ours/a.cpp"));
    EXPECT_EQ(t.skippedDirs, (std::vector<std::string>{"libs/mod", "old", "third_party"}));
}

// A package manager may unpack its sources into a directory of the repository that Git ignores.
TEST(ScanTree, SkipsWhatGitIgnores) {
    TempDir d;
    auto git = [&](std::vector<std::string> a) { a.insert(a.begin(), "git"); return run(a, d.path()).code; };
    if (git({"init", "-q"}) != 0) GTEST_SKIP() << "no git";
    const std::string body = "#include <gtest/gtest.h>\nTEST(A, B) {}\n";
    d.write("test/a.cpp", body);
    d.write("new/a.cpp", body);
    d.write(".packages/x/test/a.cpp", body);
    d.write(".packages/x/CMakeLists.txt", "");
    d.write("kept/a.cpp", body);
    d.write("logs/a.txt", "");
    d.write(".gitignore", ".packages/\n/logs/\n/kept/\n");
    ScanOptions o;
    o.include = {"kept"};
    const auto t = scanTree(d.path(), o);
    EXPECT_EQ(t.testCount(Framework::GoogleTest), 3u) << "a file that is only new counts";
    EXPECT_EQ(t.skippedDirs, std::vector<std::string>{".packages"});
    EXPECT_EQ(scanTree(d.path() / ".packages", {}).testCount(Framework::GoogleTest), 1u) << "asked for something ignored";
    EXPECT_EQ(scanTree(d.path() / ".packages/x", {}).testCount(Framework::GoogleTest), 1u);
}

TEST(Hash, IgnoresCarriageReturns) {
    EXPECT_EQ(textHash("a\r\nb\r\n"), textHash("a\nb\n"));
    EXPECT_NE(textHash("a\nb\n"), textHash("a\nc\n"));
}

TEST(Scan, SeesAnIncludeAfterACommentOnTheSameLine) {
    EXPECT_EQ(scanText("a.cpp", "/* licence\n*/#include \"pch.h\"\n").includes, std::vector<std::string>{"pch.h"});
}

TEST(ScanTree, ReadsOwnTestsInADirectoryCalledGtest) {
    TempDir d;
    const std::string body = "#include <gtest/gtest.h>\nTEST(A, B) {}\n";
    d.write("test/gtest/a.cpp", body);
    d.write("lib/gtest/include/gtest/gtest.h", "");
    d.write("lib/gtest/test/a.cpp", body);
    const auto t = scanTree(d.path(), {});
    EXPECT_EQ(t.testCount(Framework::GoogleTest), 1u);
    EXPECT_EQ(t.skippedDirs, std::vector<std::string>{"lib/gtest"});
}

TEST(ScanTree, KnowsCatch2ByItsTagsWhenTheIncludeIsMissing) {
    TempDir d;
    d.write("a.cpp", "TEST_CASE(\"x\", \"[tag]\") {}\nTEST_CASE(\"y\") {}\n");
    d.write("own.cpp", "#define TEST_CASE(a, b) void f()\nTEST_CASE(\"x\", \"[tag]\") {}\n");
    const auto t = scanTree(d.path(), {});
    EXPECT_EQ(t.files.at("a.cpp").tests[0].framework, Framework::Catch2);
    EXPECT_EQ(t.files.at("a.cpp").tests[1].framework, Framework::Unknown);
    EXPECT_EQ(t.files.at("own.cpp").tests[0].framework, Framework::Unknown);
}

TEST(ScanTree, AnIncludeMeansTheFileBesideItFirst) {
    TempDir d;
    d.write("src/all.cpp", "#include \"url.cpp\"\n");
    d.write("src/url.cpp", "");
    d.write("tests/url.cpp", "#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    d.write("tests/one.cpp", "#include \"../tests/url.cpp\"\n");
    const auto t = scanTree(d.path(), {});
    EXPECT_EQ(includersOf(t, "tests/url.cpp"), std::vector<std::string>{"tests/one.cpp"});
    EXPECT_EQ(includersOf(t, "src/url.cpp"), std::vector<std::string>{"src/all.cpp"});
}
