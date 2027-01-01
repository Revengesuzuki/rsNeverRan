// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan.h"

#include <gtest/gtest.h>

#include <chrono>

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

// Visual C++ compiles them.
TEST(Scan, ReadsFilesInUtf16) {
    TempDir dir;
    const std::string text = "#include <gtest/gtest.h>\nTEST(A, B) {}\n";
    for (const bool big : {false, true}) {
        std::string wide = big ? "\xFE\xFF" : "\xFF\xFE";
        for (char c : text) wide += big ? std::string(1, '\0') + c : c + std::string(1, '\0');
        dir.write(big ? "b_test.cpp" : "a_test.cpp", wide);
    }
    const auto tree = scanTree(dir.path(), {});
    EXPECT_EQ(tree.testCount(Framework::GoogleTest), 2u);
    EXPECT_EQ(tree.files.at("b_test.cpp").tests.at(0).line, 2);
    EXPECT_EQ(toUtf8(std::string("\xFF\xFE\x3D\xD8\x00\xDE\x3D\xD8x\0", 10)), "\xF0\x9F\x98\x80\xEF\xBF\xBDx");
}

TEST(Scan, ReadsTheFirstLineAfterAByteOrderMark) {
    const auto f = scanText("x.cpp", "\xEF\xBB\xBF#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    EXPECT_EQ(f.includes, std::vector<std::string>{"gtest/gtest.h"});
    ASSERT_EQ(f.tests.size(), 1u);
    EXPECT_EQ(f.tests[0].line, 2);
    EXPECT_EQ(scanText("x.cpp", "\xEF\xBB\xBF#if X\nTEST(A, B) {}\n#endif\n").tests.at(0).guard, "1:#if X");
}

TEST(Scan, NeedsABody) {
    EXPECT_EQ(names("TEST(A, Declared);\nx = TEST(A, Call) + 1;\nobj.TEST(A, Member) {}\nTEST(A, B) // why\n{}\n"), Names{"A.B"});
}

TEST(Scan, KnowsUnusualBodies) {
    EXPECT_EQ(names("TEST(A, B) try {} catch (...) {}\nTEST(A, C)\n  try // why\n{} catch (...) {}\nTEST(A, No) tryit {}\nTEST(A, No) try;\n"), (Names{"A.B", "A.C"}));
    EXPECT_EQ(names("TEST(A, B)\n#if X /* {\n */ \\\n && Y\n{ f(); }\n# else\n{}\n#endif\nTEST(A, C)\n#pragma x\nTEST(A, D) {}\n"), (Names{"A.B", "A.D"}));
    EXPECT_EQ(names("GTEST_TEST(A, B) {}\nGTEST_TEST_F(A, C) {}\n"), (Names{"A.B", "A.C"}));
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
TEST(ScanTree, ReadsEveryFileThatCMakeCompilesAsCpp) {
    TempDir dir;
    const std::vector<std::string> kinds{"C", "c++", "cc", "cpp", "cxx", "mm", "mpp", "CPP", "ixx", "cppm", "ccm", "cxxm", "c++m"};
    for (std::size_t i = 0; i < kinds.size(); ++i) dir.write(std::to_string(i) + "." + kinds[i], "#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    dir.write("no.c", "TEST(A, B) {}\n");
    EXPECT_EQ(scanTree(dir.path(), {}).testCount(Framework::GoogleTest), kinds.size());
}

TEST(ScanTree, ReadsOneDirectoryInsideASkippedOne) {
    TempDir d;
    for (const char* f : {"third_party/ours/a/t.cpp", "third_party/ours/b/t.cpp", "third_party/theirs/t.cpp", "third_party/t.cpp", "out/gen/t.cpp", "out/t.cpp", "t.cpp"}) d.write(f, "#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    d.write(".gitignore", "out/\n");
    if (run({"git", "init", "-q"}, d.path()).code != 0) GTEST_SKIP() << "no git";
    ScanOptions o;
    o.include = {"third_party/ours/a", "out/gen"};
    const auto t = scanTree(d.path(), o);
    std::vector<std::string> read;
    for (const auto& [name, _] : t.files) read.push_back(name);
    EXPECT_EQ(read, (std::vector<std::string>{"out/gen/t.cpp", "t.cpp", "third_party/ours/a/t.cpp"}));
    EXPECT_EQ(t.skippedDirs, (std::vector<std::string>{"third_party/ours/b", "third_party/theirs"}));
}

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

// name@line of every test, with its guard
static std::vector<std::string> found(const std::string& text) {
    std::vector<std::string> v;
    for (const auto& t : scanText("t.cpp", "#include <catch2/catch.hpp>\n" + text).tests) v.push_back(t.fullName() + "@" + std::to_string(t.line - 1) + (t.guard.empty() ? "" : " " + t.guard) + (t.literalName ? "" : " ?") + (t.tags.empty() ? "" : " " + t.tags));
    return v;
}

TEST(Lexer, SkipsWhatIsNoCode) {
    using V = std::vector<std::string>;
    EXPECT_EQ(found("auto a = R\"(TEST_CASE(\"no\"))\";\nTEST_CASE(\"a\") {}\n"), V{"a@2"});
    EXPECT_EQ(found("auto a = R\"x(\n)\" TEST_CASE(\"no\")\n)x\";\nTEST_CASE(\"a\") {}\n"), V{"a@4"});
    EXPECT_EQ(found("auto a = u8R\"--(TEST_CASE(\"no\"))--\", LR\"(\")\", b = FOR\"(\"; TEST_CASE(\"a\") {}\n"), V{"a@1"}) << "FOR is no prefix";
    EXPECT_EQ(found("char c = '\"'; char d = '\\''; char e = L'\"';\nTEST_CASE(\"a\") {}\n"), V{"a@2"});
    EXPECT_EQ(found("int n = 1'000'000 + 0xAB'CD; TEST_CASE(\"a\") {} // TEST_CASE(\"no\") {}\n/* TEST_CASE(\"no\") {}\n*/ TEST_CASE(\"b\") {}\n"), (V{"a@1", "b@3"}));
    EXPECT_EQ(found("// one \\\nTEST_CASE(\"no\") {}\n// two \\\r\nTEST_CASE(\"no\") {}\r\nTEST_CASE(\"a\") {}\r\n"), V{"a@5"});
    EXPECT_EQ(found("auto s = \"TEST_CASE(\\\"no\\\")\"; TEST_CASE(\"a\") {}\n"), V{"a@1"});
    EXPECT_EQ(found("NOT_A_TEST_CASE(\"no\") {}\nTEST_CASES(\"no\")\nTEST_CASE\n  (\n\"a\"\n, \"[x]\") {}\n"), V{"a@3 [x]"});
    EXPECT_EQ(found("TEST_CASE(\"open"), V{});
    EXPECT_EQ(found("#define Q '\"' /* x\nTEST_CASE(\"no\") {}\n*/\n#define P '\\'' // \"\nTEST_CASE(\"a\") {}\n"), V{"a@5"});
    EXPECT_EQ(found("R\"(never closed TEST_CASE(\"no\") {}"), V{});
    EXPECT_EQ(found("/* never closed TEST_CASE(\"no\") {}"), V{});
}

TEST(Lexer, CommentsAndLineEndsMayBeAnywhere) {
    using V = std::vector<std::string>;
    for (const std::string end : {"\n", "\r\n"}) {
        EXPECT_EQ(found("TEST_CASE /* TEST_CASE(\"no\") {} */ // no" + end + "(\"a\") // why" + end + "{}\n").size(), 1u);
        EXPECT_EQ(found("TEST_CASE \\" + end + " ( \\" + end + "\"a\" \\" + end + ", \\" + end + "\"[x]\" ) \\" + end + "{}\n"), V{"a@1 [x]"});
        EXPECT_EQ(found("const char* s = \"a\\" + end + "TEST_CASE(\\\"no\\\") {}\"; TEST_CASE(\"a\") {}\n"), V{"a@2"});
    }
}

TEST(Lexer, ReadsNamesAsTheCompilerDoes) {
    using V = std::vector<std::string>;
    EXPECT_EQ(found("TEST_CASE(\"a\\\"b\\\\c\\n\\t\\'d\") {}\n"), V{"a\"b\\c\n\t'd@1"});
    EXPECT_EQ(found("TEST_CASE(\"one \"\n  \"two\" /* no */ \" three\") {}\n"), V{"one two three@1"});
    EXPECT_EQ(found("TEST_CASE(R\"(a\\n\"b\")\", \"[x]\" \"[y]\") {}\n"), V{"a\\n\"b\"@1 [x][y]"});
    EXPECT_EQ(found("TEST_CASE(\"a, (b)\", \"[x]\") {}\n"), V{"a, (b)@1 [x]"});
    EXPECT_EQ(found("TEST_CASE(PREFIX \" a\") {}\n").at(0).find(" ?") != std::string::npos, true);
}

TEST(Lexer, KnowsTheInnermostGuard) {
    using V = std::vector<std::string>;
    EXPECT_EQ(found("#if A\n#  ifdef B\nTEST_CASE(\"b\") {}\n#  else\nTEST_CASE(\"not b\") {}\n#  endif\nTEST_CASE(\"a\") {}\n#elif C && \\\n  D // why\nTEST_CASE(\"c\") {}\n#else\nTEST_CASE(\"none\") {}\n#endif\nTEST_CASE(\"free\") {}\n#endif\nTEST_CASE(\"too many\") {}\n"),
              (V{"b@3 3:#ifdef B", "not b@5 5:#else of #ifdef B", "a@7 2:#if A", "c@10 9:#elif C &&    D", "none@12 12:#else of #elif C &&    D", "free@14", "too many@16"}));
    EXPECT_EQ(found("int x; # if A\nTEST_CASE(\"a\") {}\n"), V{"a@2"}) << "not at the start of a line";
    EXPECT_EQ(found("  /* c */ #if A\nTEST_CASE(\"a\") {}\n#elifdef B\nTEST_CASE(\"b\") {}\n"), (V{"a@2 2:#if A", "b@4 4:#elifdef B"}));
}

// None of these is C++, but reading it must not take for ever or all memory.
TEST(Lexer, OddTextStaysCheap) {
    std::string digits = "int n = 1", others = "#if A\n";
    for (int i = 0; i < 300'000; ++i) digits += "'1";
    for (int i = 0; i < 30'000; ++i) others += "#else\n";
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(found(digits + ";\nTEST_CASE(\"a\") {}\n"), std::vector<std::string>{"a@2"});
    EXPECT_EQ(found(others + "TEST_CASE(\"a\") {}\n"), std::vector<std::string>{"a@30002 30002:#else of #if A"});
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(30));
    const auto cut = found("#if " + std::string(5000, 'A') + "\nTEST_CASE(\"a\") {}\n").at(0);
    EXPECT_LT(cut.size(), 400u);
}

TEST(Lexer, WildcardsMatchLikeInAShell) {
    for (const auto& [p, t] : std::vector<std::pair<std::string, std::string>>{{"", ""}, {"*", ""}, {"a*c", "abbc"}, {"a*c", "ac"}, {"*b*b", "abab"}, {"a?c*", "abc"}, {"**x", "x"}, {"a*b*c", "a1b2b3c"}}) EXPECT_TRUE(wildcardMatch(p, t)) << p << " " << t;
    for (const auto& [p, t] : std::vector<std::pair<std::string, std::string>>{{"", "a"}, {"?", ""}, {"a*c", "abcd"}, {"*b", "ba"}, {"a?", "a"}, {"a*b*c", "a1c"}}) EXPECT_FALSE(wildcardMatch(p, t)) << p << " " << t;
}
