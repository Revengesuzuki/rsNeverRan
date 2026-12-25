// SPDX-License-Identifier: GPL-3.0-or-later
// Builds small projects for real and runs the program on them.
#include <gtest/gtest.h>

#include "json.h"
#include "record.h"
#include "temp_dir.h"

using namespace rsnr;

namespace {

class Project : public ::testing::Test {
protected:
    void write(const std::string& name, const std::string& text) { dir.write("src/" + name, text); }
    void cmakeLists(const std::string& body, const std::string& package = "GTest REQUIRED") {
        write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nenable_testing()\nfind_package(" + package + ")\ninclude(GoogleTest)\n" + body);
    }
    static std::string gtest(const std::string& body) { return "#include <gtest/gtest.h>\n" + body; }

    bool configure(const std::string& build = "b", std::vector<std::string> extra = {}) {
        std::vector<std::string> a{RSNR_CMAKE, "-S", "src", "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Debug"};
#ifndef __APPLE__  // a bare compiler path loses the SDK there
        a.push_back("-DCMAKE_CXX_COMPILER=" RSNR_CXX);
#endif
        a.insert(a.end(), extra.begin(), extra.end());
        return run(a, dir.path()).code == 0;
    }
    bool make(const std::string& build = "b", const std::string& target = "all") {
        return run({RSNR_CMAKE, "--build", build, "--target", target}, dir.path(), std::chrono::seconds(300)).code == 0;
    }
    int record(const std::string& build = "b", std::vector<std::string> extra = {}) {
        std::vector<std::string> a{RSNR_PROGRAM, "record", "--build", build, "--job", build, "-o", build + ".json"};
        a.insert(a.end(), extra.begin(), extra.end());
        return run(a, dir.path()).code;
    }
    int report(std::vector<std::string> args = {"b.json"}) {
        args.insert(args.begin(), {RSNR_PROGRAM, "report", "--source", "src", "--json", "out.json"});
        const auto r = run(args, dir.path());
        text = r.out;
        causes.clear();
        if (r.code == 2 && r.out.empty()) return 2;
        const Json j = Json::parse(readFile(dir.path() / "out.json"));
        for (const auto& e : j["not_seen"].items()) causes[e["name"].string()] = e["cause"].string();
        seen = j["seen"].integer();
        return r.code;
    }

    TempDir dir;
    std::map<std::string, std::string> causes;
    std::string text;
    int seen = 0;
};
using Causes = std::map<std::string, std::string>;

}  // namespace

TEST_F(Project, NamesTheCauseOfEveryMissingTest) {
    cmakeLists(R"(
add_library(lib STATIC used.cpp dropped.cpp)
target_link_libraries(lib GTest::gtest)
add_library(orphan STATIC orphan.cpp)
target_link_libraries(orphan GTest::gtest)
add_executable(t main.cpp)
target_link_libraries(t lib GTest::gtest)
add_test(NAME t COMMAND t)
add_executable(forgotten forgotten.cpp)
target_link_libraries(forgotten GTest::gtest_main)
add_executable(later EXCLUDE_FROM_ALL later.cpp)
target_link_libraries(later GTest::gtest_main)
if(NO_SUCH_SYSTEM)
  target_sources(t PRIVATE other_system.cpp)
endif()
# target_sources(t PRIVATE commented.cpp)
)");
    write("main.cpp", gtest(R"(
void use();
TEST(Main, Runs) { use(); }
TEST(Main, DISABLED_Off) {}
#ifdef NEVER_DEFINED
TEST(Main, Guarded) {}
#else
TEST(Main, OtherBranch) {}
#endif
int main(int c, char** v) { testing::InitGoogleTest(&c, v); return RUN_ALL_TESTS(); }
)"));
    write("used.cpp", gtest("void use() {}\nTEST(Used, Runs) {}\n"));
    write("dropped.cpp", gtest("TEST(Dropped, A) { FAIL(); }\n"));
    write("orphan.cpp", gtest("TEST(Orphan, A) { FAIL(); }\n"));
    write("forgotten.cpp", gtest("TEST(Forgotten, A) { FAIL(); }\n"));
    write("later.cpp", gtest("TEST(Later, A) {}\n"));
    write("other_system.cpp", gtest("TEST(OtherSystem, A) {}\n"));
    write("commented.cpp", gtest("TEST(Commented, A) {}\n"));
    write("nowhere.cpp", gtest("TEST(Nowhere, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(run({"ctest"}, dir.path() / "b").code, 0) << "the suite must be green";
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(seen, 3);
    EXPECT_EQ(causes, (Causes{{"Main.DISABLED_Off", "switched-off"}, {"Main.Guarded", "compiled-out"}, {"Dropped.A", "not-linked"}, {"Orphan.A", "not-linked"},
                              {"Forgotten.A", "not-in-ctest"}, {"Later.A", "target-not-built"}, {"OtherSystem.A", "condition-false"}, {"Commented.A", "commented-out"},
                              {"Nowhere.A", "no-build-file"}}));
}

TEST_F(Project, CleanProjectPasses) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\ngtest_discover_tests(t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\nclass P : public testing::TestWithParam<int> {};\nTEST_P(P, Q) {}\nINSTANTIATE_TEST_SUITE_P(I, P, testing::Values(1, 2));\n"
                         "template <class T> class Y : public testing::Test {};\nTYPED_TEST_SUITE(Y, testing::Types<int>);\nTYPED_TEST(Y, Z) {}\n"
                         "#define SUITE Renamed\nTEST(SUITE, FromMacro) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    EXPECT_EQ(seen, 4);
}

TEST_F(Project, SameNameInAnotherFileDoesNotHideAMissingTest) {
    cmakeLists("add_executable(t a.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("a.cpp", gtest("TEST(Same, Name) {}\n"));
    write("copy.cpp", gtest("\n\nTEST(Same, Name) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Same.Name", "no-build-file"}}));
}

TEST_F(Project, SameNameInTheBinaryDoesNotHideALinkerLoss) {
    cmakeLists("add_library(l STATIC copy.cpp)\ntarget_link_libraries(l GTest::gtest)\nadd_executable(t a.cpp)\ntarget_link_libraries(t l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("a.cpp", gtest("TEST(Same, Name) {}\n"));
    write("copy.cpp", gtest("\n\nTEST(Same, Name) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(seen, 1);
    EXPECT_EQ(causes, (Causes{{"Same.Name", "not-linked"}}));
}

TEST_F(Project, LinkerLossIsSeenInUnnamedNamespacesAndForParameters) {
    cmakeLists("add_library(l STATIC lost.cpp)\ntarget_link_libraries(l GTest::gtest)\nadd_executable(t t.cpp)\ntarget_link_libraries(t l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("fix.h", gtest("struct P : testing::TestWithParam<int> {};\n"));
    write("t.cpp", "#include \"fix.h\"\nTEST_P(P, Here) {}\nTEST_P(P, AlsoHere) {}\nINSTANTIATE_TEST_SUITE_P(I, P, testing::Values(1));\n");
    write("lost.cpp", "#include \"fix.h\"\nTEST_P(P, Lost) {}\nnamespace n { namespace {\nTEST(Unnamed, Lost) {}\n} }\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"P.Lost", "not-linked"}, {"Unnamed.Lost", "not-linked"}})) << text;
}

TEST_F(Project, AnEmptyCTestListIsNotAPass) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\n");
    write("t.cpp", gtest("TEST(A, B) {}\nTEST(A, DISABLED_C) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 2);
    EXPECT_EQ(causes, (Causes{{"A.B", "unclear"}, {"A.DISABLED_C", "switched-off"}})) << text;
    ASSERT_EQ(record("b", {"--direct", "t"}), 0);
    EXPECT_EQ(report(), 0) << text;
    write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nfind_package(GTest REQUIRED)\nadd_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\n");
    fs::remove_all(dir.path() / "b");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << "a project without CTest starts its tests itself: " << text;
}

TEST_F(Project, CTestSwitchedOnInASubdirectoryIsFound) {
    write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nfind_package(GTest REQUIRED)\nadd_subdirectory(tests)\n");
    write("tests/CMakeLists.txt", "enable_testing()\nadd_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n"
                                  "add_executable(u u.cpp)\ntarget_link_libraries(u GTest::gtest_main)\n");
    write("tests/t.cpp", gtest("TEST(A, B) {}\n"));
    write("tests/u.cpp", gtest("TEST(A, Forgotten) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"A.Forgotten", "not-in-ctest"}})) << text;
    EXPECT_NE(text.find("CTest is switched on in tests"), std::string::npos) << text;
}

TEST_F(Project, ProgramsWithAVersionAreStartedThroughALink) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nset_target_properties(t PROPERTIES VERSION 1.2)\nadd_test(NAME t COMMAND t)\n"
               "add_executable(u u.cpp)\ntarget_link_libraries(u GTest::gtest_main)\nset_target_properties(u PROPERTIES VERSION 1.2)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    write("u.cpp", gtest("TEST(A, Forgotten) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(causes, (Causes{{"A.Forgotten", "not-in-ctest"}}));
}

TEST_F(Project, CTestFilterLeavesTestsOut) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\ngtest_discover_tests(t TEST_FILTER Fast.*)\nadd_test(NAME w COMMAND ${CMAKE_COMMAND} -E env A=1 $<TARGET_FILE:t> --gtest_filter=Wrapped.*)\n");
    write("t.cpp", gtest("TEST(Fast, A) {}\nTEST(Slow, A) {}\nTEST(Wrapped, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Slow.A", "not-in-ctest"}}));
    ASSERT_EQ(record("b", {"--direct", "t"}), 0);
    EXPECT_EQ(report(), 0);
}

TEST_F(Project, TwoConfigurationsCoverEachOther) {
    cmakeLists("option(EXTRA \"\" OFF)\nadd_executable(t t.cpp)\nif(EXTRA)\n  target_sources(t PRIVATE extra.cpp)\n  target_compile_definitions(t PRIVATE EXTRA)\nendif()\n"
               "target_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n#ifdef EXTRA\nTEST(A, Extra) {}\n#endif\n"));
    write("extra.cpp", gtest("TEST(Extra, File) {}\n"));
    ASSERT_TRUE(configure("b1"));
    ASSERT_TRUE(configure("b2", {"-DEXTRA=ON"}));
    ASSERT_TRUE(make("b1"));
    ASSERT_TRUE(make("b2"));
    ASSERT_EQ(record("b1"), 0);
    ASSERT_EQ(record("b2"), 0);
    EXPECT_EQ(report({"--strict", "b1.json"}), 1);
    EXPECT_EQ(causes, (Causes{{"A.Extra", "compiled-out"}, {"Extra.File", "condition-false"}}));
    EXPECT_EQ(report({"--strict", "b1.json", "b2.json"}), 0) << text;
}

TEST_F(Project, WorksThroughASymlink) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    fs::create_directory(dir.path() / "real");
    std::error_code ec;
    fs::create_directory_symlink(dir.path() / "real", dir.path() / "link", ec);
#ifdef _WIN32
    if (ec) GTEST_SKIP() << "Windows did not allow a symlink: " << ec.message();
#endif
    ASSERT_FALSE(ec);
    ASSERT_TRUE(configure((dir.path() / "link/b").string()));
    ASSERT_TRUE(make("link/b"));
    ASSERT_NE(readFile(dir.path() / "real/b/CTestTestfile.cmake").find("/link/b/t"), std::string::npos);
    ASSERT_EQ(run({RSNR_PROGRAM, "record", "--build", "link/b", "-o", "b.json"}, dir.path()).code, 0);
    EXPECT_EQ(report(), 0) << text;
}

TEST_F(Project, UnfinishedBuildGivesNoRecord) {
    cmakeLists("add_library(l STATIC a.cpp)\ntarget_link_libraries(l GTest::gtest)\nadd_executable(t t.cpp)\ntarget_link_libraries(t l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("a.cpp", gtest("TEST(A, A) {}\n"));
    write("t.cpp", gtest("TEST(T, T) {}\n"));
    ASSERT_TRUE(configure());
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make("b", "l"));
    EXPECT_EQ(record(), 2) << "only the library built";
    EXPECT_FALSE(fs::exists(dir.path() / "b.json"));
    ASSERT_TRUE(make());
    EXPECT_EQ(record(), 0);
    write("t.cpp", gtest("TEST(T, T) {}\nTEST(T, New) {}\n"));
    EXPECT_EQ(record(), 2) << "source changed after the build";
}

TEST_F(Project, ExternalProjectsThatAlwaysUpdateAreNoUnfinishedBuild) {
    cmakeLists("include(ExternalProject)\nExternalProject_Add(x SOURCE_DIR ${CMAKE_SOURCE_DIR}/x DOWNLOAD_COMMAND \"\" UPDATE_COMMAND ${CMAKE_COMMAND} -E true CONFIGURE_COMMAND \"\" BUILD_COMMAND \"\" INSTALL_COMMAND \"\")\n"
               "add_executable(t t.cpp)\nadd_dependencies(t x)\nset_property(TARGET t PROPERTY LINK_DEPENDS ${CMAKE_BINARY_DIR}/x-prefix/src/x-stamp/x-install)\n"
               "target_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("x/file", "");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    ASSERT_TRUE(configure());
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make());
    ASSERT_NE(run({"ninja", "-n"}, dir.path() / "b").out.find("Linking"), std::string::npos) << "the case this test is about";
    EXPECT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    write("t.cpp", gtest("TEST(A, B) {}\nTEST(A, New) {}\n"));
    EXPECT_EQ(record(), 2) << "source changed after the build";
}

TEST_F(Project, TestTargetOutsideAllMustBeBuilt) {
    for (const std::string how : {"add_test(NAME u COMMAND u)", "gtest_discover_tests(u)"}) {
        cmakeLists("add_executable(u EXCLUDE_FROM_ALL u.cpp)\ntarget_link_libraries(u GTest::gtest_main)\n" + how + "\n");
        write("u.cpp", gtest("TEST(A, B) {}\n"));
        fs::remove_all(dir.path() / "b");
        ASSERT_TRUE(configure());
        ASSERT_TRUE(make());
        EXPECT_EQ(record(), 2) << how;
        ASSERT_TRUE(make("b", "u"));
        ASSERT_EQ(record(), 0) << how;
        EXPECT_EQ(report(), 0) << text;
    }
}

TEST_F(Project, GlobbedProjectsAreCheckedToo) {
    cmakeLists("file(GLOB S CONFIGURE_DEPENDS *.cpp)\nadd_executable(t ${S})\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\nadd_custom_target(always ALL COMMAND ${CMAKE_COMMAND} -E true)\n");
    write("a.cpp", gtest("TEST(A, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    write("b.cpp", gtest("TEST(B, B) {}\n"));
    EXPECT_EQ(record(), 2) << "a new file matches the glob";
}

TEST_F(Project, BinaryThatCannotListIsNotAPass) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\nint main() { return 3; }\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 2);
    EXPECT_EQ(causes, (Causes{{"A.B", "unclear"}}));
}

TEST_F(Project, TestsInIncludedFilesFollowTheirIncluder) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\nadd_executable(u EXCLUDE_FROM_ALL u.cpp)\ntarget_link_libraries(u GTest::gtest_main)\n");
    write("t.cpp", gtest("#include \"in/used.ipp\"\n#ifdef MORE\n#include \"in/more.ipp\"\n#endif\n"));
    write("u.cpp", gtest("#include \"in/later.ipp\"\n"));
    write("in/used.ipp", "TEST(In, Used) {}\n");
    write("in/more.ipp", "TEST(In, More) {}\n");
    write("in/later.ipp", "TEST(In, Later) {}\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"In.More", "compiled-out"}, {"In.Later", "target-not-built"}}));
    EXPECT_EQ(seen, 1);
}

TEST_F(Project, SameFileNameElsewhereIsNoExcuse) {
    cmakeLists("add_subdirectory(a)\n");
    write("a/CMakeLists.txt", "add_executable(util_test util_test.cpp)\ntarget_link_libraries(util_test GTest::gtest_main)\nadd_test(NAME util_test COMMAND util_test)\n");
    write("a/util_test.cpp", gtest("TEST(Util, A) {}\n"));
    write("b/util_test.cpp", gtest("TEST(Util, B) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Util.B", "no-build-file"}}));
}

TEST_F(Project, ATargetWithTheNameOfTheFileIsNoExcuse) {
    cmakeLists("option(TESTS \"\" ON)\nif(TESTS)\n  add_executable(big_test other.cpp)\n  target_link_libraries(big_test GTest::gtest_main)\n  add_test(NAME big_test COMMAND big_test)\nendif()\n");
    write("other.cpp", gtest("TEST(Other, A) {}\n"));
    write("big_test.cpp", gtest("TEST(Big, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Big.A", "no-build-file"}}));
}

TEST_F(Project, EnvironmentModificationReachesTheBinary) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\nset_tests_properties(t PROPERTIES ENVIRONMENT_MODIFICATION \"RSNR_A=set:b;RSNR_A=string_append:c;RSNR_L=path_list_prepend:/x\")\n");
    write("t.cpp", gtest("#include <cstdlib>\n#include <string>\nTEST(A, B) {}\n"
                         "int main(int c, char** v) {\n  const char *a = std::getenv(\"RSNR_A\"), *l = std::getenv(\"RSNR_L\");\n"
                         "  if (!a || std::string(a) != \"bc\" || !l || std::string(l) != \"/x\") return 3;\n  testing::InitGoogleTest(&c, v);\n  return RUN_ALL_TESTS();\n}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
}

TEST_F(Project, OtherGeneratorsAreRefused) {
    write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(p NONE)\n");
    ASSERT_EQ(run({RSNR_CMAKE, "-S", "src", "-B", "b", "-G", "Unix Makefiles"}, dir.path()).code, 0);
    EXPECT_EQ(record(), 2);
}

// Catch2 v2 is one header of 18,000 lines. This one answers the same questions in the same form.
TEST_F(Project, Catch2VersionTwoFindsTestsByFileAndLine) {
    cmakeLists("add_library(l STATIC lost.cpp)\nadd_executable(t t.cpp)\ntarget_link_libraries(t l)\nadd_test(NAME t COMMAND t)\n");
    write("catch/catch.hpp", R"(#pragma once
#include <cstdio>
#include <cstring>
#include <vector>
struct Case { const char *name, *tags, *file; int line; };
inline std::vector<Case>& cases() { static std::vector<Case> v; return v; }
#define RSNR_JOIN2(a, b) a##b
#define RSNR_JOIN(a, b) RSNR_JOIN2(a, b)
#define TEST_CASE(n, tags) static void RSNR_JOIN(test, __LINE__)(); static int RSNR_JOIN(reg, __LINE__) = (cases().push_back({n, tags, __FILE__, __LINE__}), 0); static void RSNR_JOIN(test, __LINE__)()
inline int answer(int c, char** v) {
    bool names = false, list = false, high = false, hidden = false;
    for (int i = 1; i < c; ++i) {
        names |= !std::strcmp(v[i], "--list-test-names-only");
        list |= !std::strcmp(v[i], "--list-tests");
        high |= !std::strcmp(v[i], "high");
        hidden |= !std::strcmp(v[i], "[.]");
        if (!std::strcmp(v[i], "--reporter")) return 255;
    }
    int n = 0;
    for (auto& t : cases()) {
        if ((t.tags[0] == '[' && t.tags[1] == '.') != hidden) continue;
        ++n;
        if (names) std::printf("%s\n", t.name);
        if (list) std::printf("  %s\n", t.name);
        if (list && high) std::printf("    %.30s\n    %s:%d\n    (NO DESCRIPTION)\n", t.file, t.file + (std::strlen(t.file) > 30 ? 30 : std::strlen(t.file)), t.line);
    }
    if (list) std::printf("%d test cases\n", n);
    return n;
}
)");
    write("t.cpp", "#include \"catch/catch.hpp\"\nTEST_CASE(\"same\", \"\") {}\n#ifdef __cplusplus\nTEST_CASE(\"slow\", \"[.slow]\") {}\n#endif\nint main(int c, char** v) { return answer(c, v); }\n");
    write("lost.cpp", "#include \"catch/catch.hpp\"\n\n\n\nTEST_CASE(\"same\", \"\") {}\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(seen, 1);
    EXPECT_EQ(causes, (Causes{{"slow", "switched-off"}, {"same", "not-linked"}})) << text;
}

#ifdef RSNR_HAVE_CATCH2
TEST_F(Project, Catch2) {
    cmakeLists(R"(
include(Catch)
add_library(lib STATIC lost.cpp)
target_link_libraries(lib Catch2::Catch2)
add_executable(t t.cpp)
target_link_libraries(t lib Catch2::Catch2WithMain)
catch_discover_tests(t)
add_executable(tagged tagged.cpp)
target_link_libraries(tagged Catch2::Catch2WithMain)
add_test(NAME tagged COMMAND tagged "[quick]" --colour-mode none)
)", "Catch2 3 REQUIRED");
    const std::string inc = "#include <catch2/catch_test_macros.hpp>\n#include <catch2/catch_template_test_macros.hpp>\n";
    write("t.cpp", inc + "TEST_CASE(\"plain, with [odd] chars\") {}\nTEST_CASE(\"hidden\", \"[.]\") {}\nSCENARIO(\"story\") {}\nTEMPLATE_TEST_CASE(\"typed\", \"\", int, char) {}\n#if 0\nTEST_CASE(\"guarded\") {}\n#endif\n");
    write("lost.cpp", inc + "TEST_CASE(\"lost by the linker\") {}\n");
    write("tagged.cpp", inc + "TEST_CASE(\"q\", \"[quick]\") {}\nTEST_CASE(\"s\", \"[slow]\") {}\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"hidden", "switched-off"}, {"guarded", "compiled-out"}, {"lost by the linker", "not-linked"}, {"s", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 4);
}
#endif

TEST(GtestNames, DropPrefixesAndIndexes) {
    EXPECT_EQ(plainGtestName("Suite.Name"), "Suite.Name");
    EXPECT_EQ(plainGtestName("Inst/Suite.Name/0"), "Suite.Name");
    EXPECT_EQ(plainGtestName("Suite/3.Name"), "Suite.Name");
    EXPECT_EQ(plainGtestName("Inst/Suite/3.Name"), "Suite.Name");
}

TEST(GtestNames, FilterFollowsGoogleTestRules) {
    EXPECT_TRUE(gtestFilterMatches("*", "A.B"));
    EXPECT_TRUE(gtestFilterMatches("X.*:A.?", "A.B"));
    EXPECT_FALSE(gtestFilterMatches("A.*-A.B", "A.B"));
    EXPECT_TRUE(gtestFilterMatches("-A.B", "A.C"));
    EXPECT_FALSE(gtestFilterMatches("A", "A.B"));
}

TEST(Paths, CompareBySuffix) {
    EXPECT_TRUE(samePath("t/a.cpp", "/w/src/t/a.cpp"));
    EXPECT_TRUE(samePath("t/a.cpp", "../src/t/a.cpp"));
    EXPECT_TRUE(samePath("sub/t/a.cpp", "../t/a.cpp"));
    EXPECT_FALSE(samePath("t/a.cpp", "/w/src/u/a.cpp"));
    EXPECT_FALSE(samePath("t/a.cpp", "/w/src/ta.cpp"));
}
