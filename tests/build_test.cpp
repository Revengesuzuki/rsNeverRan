// SPDX-License-Identifier: GPL-3.0-or-later
// Builds small projects for real and runs the program on them.
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "buildsystem.h"
#include "json.h"
#include "record.h"
#include "temp_dir.h"

using namespace rsnr;

namespace {

// Every project is built once per generator.
class Project : public ::testing::TestWithParam<std::string> {
protected:
    void write(const std::string& name, const std::string& text) { dir.write("src/" + name, text); }
    void cmakeLists(const std::string& body, const std::string& package = "GTest REQUIRED") {
        write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nenable_testing()\nfind_package(" + package + ")\ninclude(GoogleTest)\n" + body);
    }
    static std::string gtest(const std::string& body) { return "#include <gtest/gtest.h>\n" + body; }

    static bool visualStudio() { return startsWith(GetParam(), "Visual Studio"); }
    static bool several() { return GetParam() == "Ninja Multi-Config" || visualStudio(); }
    // Where a program is, seen from the build directory.
    static std::string program(const std::string& name) { return several() ? "Debug/" + name : name; }

    bool configure(const std::string& build = "b", std::vector<std::string> extra = {}) {
        std::vector<std::string> a{RSNR_CMAKE, "-S", "src", "-B", build, "-G", GetParam()};
        if (!several()) a.push_back("-DCMAKE_BUILD_TYPE=Debug");
#ifndef __APPLE__  // a bare compiler path loses the SDK there
        if (!visualStudio()) a.push_back("-DCMAKE_CXX_COMPILER=" RSNR_CXX);
#endif
        a.insert(a.end(), extra.begin(), extra.end());
        return worked(a);
    }
    bool make(const std::string& build = "b", const std::string& target = "all") {
        const std::string name = target == "all" && visualStudio() ? "ALL_BUILD" : target;
        return worked({RSNR_CMAKE, "--build", build, "--config", "Debug", "--target", name});
    }
    // Shows the end of the output if it did not. CI is the only place to see some generators.
    bool worked(const std::vector<std::string>& command) const {
        const auto r = run(command, dir.path(), std::chrono::seconds(300), {}, true);
        if (r.code != 0) std::cout << r.out.substr(r.out.size() - std::min<std::size_t>(r.out.size(), 3000)) << std::endl;
        return r.code == 0;
    }
    int record(const std::string& build = "b", std::vector<std::string> extra = {}) {
        std::vector<std::string> a{RSNR_PROGRAM, "record", "--build", build, "--job", build, "-o", build + ".json"};
        a.insert(a.end(), extra.begin(), extra.end());
        const auto r = run(a, dir.path(), std::chrono::seconds(300), {}, true);
        std::cout << r.out;
        said = r.out;
        std::erase(said, '\r');
        return r.code;
    }
    int report(std::vector<std::string> args = {"b.json"}) {
        args.insert(args.begin(), {RSNR_PROGRAM, "report", "--source", "src", "--json", "out.json"});
        const auto r = run(args, dir.path());
        text = r.out;
        std::erase(text, '\r');
        causes.clear();
        if (r.code == 2 && r.out.empty()) return 2;
        const Json j = Json::parse(readFile(dir.path() / "out.json"));
        for (const auto& e : j["not_seen"].items()) causes[e["name"].string()] = e["cause"].string();
        seen = j["seen"].integer();
        return r.code;
    }

    using Names = std::set<std::string>;
    static std::string inNotes(const std::string& name) {
#ifdef _WIN32
        return program(name) + ".exe";
#else
        return program(name);
#endif
    }
    std::string built(const std::string& name) const { return fs::canonical(dir.path() / "b" / inNotes(name)).generic_string(); }
    // What a program that prints "RAN name" in every test starts with these arguments, and what
    // the record says about a CTest entry with them.
    Names ran(const std::string& name, std::vector<std::string> args, const Environment& env = {}) const {
        args.insert(args.begin(), built(name));
        Names v;
        for (const auto& l : splitLines(run(args, dir.path(), std::chrono::seconds(60), env).out)) if (startsWith(l, "RAN ")) v.insert(trim(l.substr(4)));
        return v;
    }
    Names recorded(const std::string& name, const std::vector<std::string>& args, const std::string& properties = "", const std::vector<std::string>& options = {}) {
        return recordedAll(name, {args}, properties, options);
    }
    Names recordedAll(const std::string& name, const std::vector<std::vector<std::string>>& entries, const std::string& properties = "", const std::vector<std::string>& options = {}) {
        std::string text;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const std::string x = "x" + std::to_string(i);
            text += "add_test(" + x + " \"" + built(name) + "\"";
            for (const auto& a : entries[i]) text += " [==[" + a + "]==]";
            text += ")\n" + (properties.empty() ? "" : "set_tests_properties(" + x + " PROPERTIES " + properties + ")\n");
        }
        dir.write("b/CTestTestfile.cmake", text);
        Names v;
        if (record("b", options) != 0) return {"not recorded"};
        const Json j = Json::parse(readFile(dir.path() / "b.json"));
        for (const auto& t : j["tests"].items()) if (t["state"].string() == "runs") v.insert(t["name"].string());
        return v;
    }

    // Compares the two. If a test runs, there is no note about a filter that selects nothing.
    void compare(const std::vector<std::string>& args, const Environment& env = {}) {
        std::string set;
        for (const auto& [k, v] : env) set += (set.empty() ? "" : ";") + k + "=" + *v;
        const Names really = ran("t", args, env);
        EXPECT_EQ(recorded("t", args, set.empty() ? "" : "ENVIRONMENT \"" + set + "\""), really) << set << ::testing::PrintToString(args);
        if (!really.empty()) EXPECT_EQ(said.find("selects no test"), said.npos) << said;
    }

    // The same for everything CTest starts.
    Names ranByCTest() const {
        Names v;
        for (const auto& l : splitLines(run({(fs::path(RSNR_CMAKE).parent_path() / "ctest").string(), "-V", "-C", "Debug"}, dir.path() / "b").out))
            if (const auto at = l.find(": RAN "); at != l.npos) v.insert(trim(l.substr(at + 6)));
        return v;
    }
    Names recordedAsRunning() {
        if (record() != 0) return {"not recorded"};
        const Json j = Json::parse(readFile(dir.path() / "b.json"));
        Names v;
        for (const auto& t : j["tests"].items()) if (t["state"].string() == "runs") v.insert(t["name"].string());
        return v;
    }
    // One test case per name, written as in the source, each of which prints its name.
    static std::string printing(const std::vector<std::string>& names) {
        std::string s = "#include <cstdio>\n";
        for (const auto& n : names) s += "TEST_CASE(\"" + n + "\") { std::puts(\"RAN " + n + "\"); }\n";
        return s;
    }

    TempDir dir;
    std::map<std::string, std::string> causes;
    std::string text, said;  // by report and by record
    int seen = 0;
};
using Causes = std::map<std::string, std::string>;
class SeveralConfigurations : public Project {};

}  // namespace

TEST_P(Project, NamesTheCauseOfEveryMissingTest) {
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
    ASSERT_EQ(run({"ctest", "-C", "Debug"}, dir.path() / "b").code, 0) << "the suite must be green";
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(seen, 3);
    EXPECT_EQ(causes, (Causes{{"Main.DISABLED_Off", "switched-off"}, {"Main.Guarded", "compiled-out"}, {"Dropped.A", "not-linked"}, {"Orphan.A", "not-linked"},
                              {"Forgotten.A", "not-in-ctest"}, {"Later.A", "target-not-built"}, {"OtherSystem.A", "condition-false"}, {"Commented.A", "commented-out"},
                              {"Nowhere.A", "no-build-file"}}));
}

TEST_P(Project, CleanProjectPasses) {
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

TEST_P(Project, SameNameInAnotherFileDoesNotHideAMissingTest) {
    cmakeLists("add_executable(t a.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("a.cpp", gtest("TEST(Same, Name) {}\n"));
    write("copy.cpp", gtest("\n\nTEST(Same, Name) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Same.Name", "no-build-file"}}));
}

TEST_P(Project, ADirectNameOfTwoProgramsIsNoticed) {
    cmakeLists("add_subdirectory(a)\nadd_subdirectory(b)\n");
    for (const std::string d : {"a", "b"}) {
        write(d + "/CMakeLists.txt", "add_executable(" + d + " t.cpp)\nset_target_properties(" + d + " PROPERTIES OUTPUT_NAME t)\ntarget_link_libraries(" + d + " GTest::gtest_main)\n");
        write(d + "/t.cpp", gtest("TEST(" + d + ", One) {}\n"));
    }
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record("b", {"--direct", "t"}), 0);
    EXPECT_NE(said.find("--direct t names several programs: a/" + inNotes("t") + " b/" + inNotes("t")), said.npos) << said;
    ASSERT_EQ(record("b", {"--direct", "a/" + inNotes("t")}), 0);
    EXPECT_EQ(said.find("several programs"), said.npos) << said;
    EXPECT_NE(said.find("recorded 2 tests, 1 of them"), said.npos) << said;
}

// util/x_test.cpp ends the path of lib/util/x_test.cpp, and both have a test in line 2.
TEST_P(Project, AFileWithTheEndOfAnotherPathIsAnotherFile) {
    cmakeLists("add_executable(t lib/util/x_test.cpp lib/util/y_test.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\nadd_executable(u util/x_test.cpp util/y_test.cpp)\ntarget_link_libraries(u GTest::gtest_main)\n");
    write("lib/util/x_test.cpp", gtest("TEST(Lib, Runs) {}\n"));
    write("util/x_test.cpp", gtest("TEST(Util, DoesNot) {}\n"));
    write("lib/util/y_test.cpp", gtest("TEST(Same, Name) {}\n"));
    write("util/y_test.cpp", gtest("TEST(Same, Name) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Util.DoesNot", "not-in-ctest"}, {"Same.Name", "not-in-ctest"}}));
    EXPECT_EQ(seen, 2);
}

TEST_P(Project, SameNameInTheBinaryDoesNotHideALinkerLoss) {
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

TEST_P(Project, LinkerLossIsSeenInUnnamedNamespacesAndForParameters) {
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

TEST_P(Project, AnEmptyCTestListIsNotAPass) {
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

TEST_P(Project, CTestSwitchedOnInASubdirectoryIsFound) {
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

TEST_P(Project, ProgramsWithAVersionAreStartedThroughALink) {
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

TEST_P(Project, AUnityTargetThatWasNotBuiltIsNamed) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n"
               "add_executable(j EXCLUDE_FROM_ALL j.cpp k.cpp)\nset_target_properties(j PROPERTIES UNITY_BUILD ON)\ntarget_link_libraries(j GTest::gtest_main)\n");
    for (const std::string name : {"t", "j", "k"}) write(name + ".cpp", gtest("TEST(A, " + name + ") {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(causes, (Causes{{"A.j", "target-not-built"}, {"A.k", "target-not-built"}})) << text;
}

TEST_P(Project, ADirectoryMayHaveASpace) {
    cmakeLists("set(CMAKE_LINK_DEPENDS_USE_LINKER OFF)\nadd_subdirectory(\"my tests\")\n");
    write("my tests/CMakeLists.txt", "add_executable(t t.cpp u.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n"
                                     "add_executable(j j.cpp k.cpp)\nset_target_properties(j PROPERTIES UNITY_BUILD ON)\ntarget_link_libraries(j GTest::gtest_main)\nadd_test(NAME j COMMAND j)\n");
    write("my tests/t.cpp", gtest("#include \"more.h\"\n"));
    for (const std::string name : {"u.cpp", "j.cpp", "k.cpp", "more.h"}) write("my tests/" + name, gtest("TEST(A, " + name.substr(0, 1) + ") {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    EXPECT_EQ(seen, 4);
    fs::last_write_time(dir.path() / "src/my tests/more.h", fs::file_time_type::clock::now() + std::chrono::seconds(5));
    EXPECT_EQ(record(), 2) << "a header changed";
}

TEST_P(Project, ADirectoryMayBeginWithADot) {
    cmakeLists("add_subdirectory(.tests)\n");
    write(".tests/CMakeLists.txt", "add_library(l STATIC l.cpp)\ntarget_link_libraries(l GTest::gtest)\nadd_executable(t t.cpp)\ntarget_link_libraries(t l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write(".tests/t.cpp", gtest("TEST(A, B) {}\n"));
    write(".tests/l.cpp", gtest("TEST(A, Lost) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(causes, (Causes{{"A.Lost", "not-linked"}})) << text;
    write(".tests/l.cpp", gtest("TEST(A, Lost) { }\n"));
    fs::last_write_time(dir.path() / "src/.tests/l.cpp", fs::file_time_type::clock::now() + std::chrono::seconds(5));
    EXPECT_EQ(record(), 2) << "the library is out of date";
}

TEST_P(Project, CTestFilterLeavesTestsOut) {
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

TEST_P(Project, TwoConfigurationsCoverEachOther) {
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

TEST_P(Project, WorksThroughASymlink) {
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
    ASSERT_NE(readFile(dir.path() / "real/b/CTestTestfile.cmake").find("/link/b/" + program("t")), std::string::npos);
    ASSERT_EQ(run({RSNR_PROGRAM, "record", "--build", "link/b", "-o", "b.json"}, dir.path()).code, 0);
    EXPECT_EQ(report(), 0) << text;
}

TEST_P(Project, UnfinishedBuildGivesNoRecord) {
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

TEST_P(Project, ExternalProjectsThatAlwaysUpdateAreNoUnfinishedBuild) {
    cmakeLists("include(ExternalProject)\nExternalProject_Add(x SOURCE_DIR ${CMAKE_SOURCE_DIR}/x DOWNLOAD_COMMAND \"\" UPDATE_COMMAND ${CMAKE_COMMAND} -E true CONFIGURE_COMMAND \"\" BUILD_COMMAND \"\" INSTALL_COMMAND \"\")\n"
               "add_executable(t t.cpp)\nadd_dependencies(t x)\nset_property(TARGET t PROPERTY LINK_DEPENDS ${CMAKE_BINARY_DIR}/x-prefix/src/x-stamp/" + program("x-install") + ")\n"
               "target_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("x/file", "");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    ASSERT_TRUE(configure());
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make());
    if (startsWith(GetParam(), "Ninja")) {
        ASSERT_NE(run({"ninja", "-n"}, dir.path() / "b").out.find("Linking"), std::string::npos) << "the case this test is about";
    }
    EXPECT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    write("t.cpp", gtest("TEST(A, B) {}\nTEST(A, New) {}\n"));
    EXPECT_EQ(record(), 2) << "source changed after the build";
}

TEST_P(Project, AHeaderCheckedInEveryBuildIsNoUnfinishedBuild) {
    // The usual way to get the version from Git into a program.
    cmakeLists("add_custom_target(version BYPRODUCTS ${CMAKE_BINARY_DIR}/version.h COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/version.cmake)\n"
               "add_custom_command(OUTPUT made.cpp COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/made.in made.cpp DEPENDS made.in)\n"
               "set(CMAKE_LINK_DEPENDS_USE_LINKER OFF)\nadd_executable(t t.cpp made.cpp)\nset_target_properties(t PROPERTIES OUTPUT_NAME \"my t\")\nadd_dependencies(t version)\ntarget_include_directories(t PRIVATE ${CMAKE_BINARY_DIR})\n"
               "target_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("version.cmake", "file(WRITE version.tmp \"#define VERSION 1\\n\")\nfile(COPY_FILE version.tmp version.h ONLY_IF_DIFFERENT)\n");
    write("made.in", "int made() { return 1; }\n");
    write("t.cpp", gtest("#include \"version.h\"\nTEST(A, B) {}\n"));
    ASSERT_TRUE(configure());
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make());
    ASSERT_TRUE(make()) << "the first build learns that the object reads the header";
    EXPECT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    if (startsWith(GetParam(), "Ninja")) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        write("made.in", "int made() { return 2; }\n");
        EXPECT_EQ(record(), 2) << "a custom command has to run";
    }
    write("t.cpp", gtest("#include \"version.h\"\nTEST(A, B) {}\nTEST(A, New) {}\n"));
    EXPECT_EQ(record(), 2) << "source changed after the build";
}

// CMake 3.28 looks for modules in every C++20 source, and Ninja then has more to explain.
TEST_P(Project, AHeaderCheckedInEveryBuildIsFineWithModuleScanningToo) {
    cmakeLists("add_custom_target(version BYPRODUCTS ${CMAKE_BINARY_DIR}/version.h COMMAND ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/version.cmake)\n"
               "set(CMAKE_CXX_STANDARD 20)\nadd_executable(t t.cpp)\nadd_dependencies(t version)\ntarget_include_directories(t PRIVATE ${CMAKE_BINARY_DIR})\n"
               "target_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("version.cmake", "file(WRITE version.tmp \"#define VERSION 1\\n\")\nfile(COPY_FILE version.tmp version.h ONLY_IF_DIFFERENT)\n");
    write("t.cpp", gtest("#include \"version.h\"\nTEST(A, B) {}\n"));
    ASSERT_TRUE(configure("b", {"-DCMAKE_POLICY_DEFAULT_CMP0155=NEW"}));
    ASSERT_TRUE(make() && make());
    EXPECT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
}

TEST_P(Project, GlobbedProjectsAreCheckedToo) {
    cmakeLists("file(GLOB S CONFIGURE_DEPENDS *.cpp)\nadd_executable(t ${S})\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\nadd_custom_target(always ALL COMMAND ${CMAKE_COMMAND} -E true)\n");
    write("a.cpp", gtest("TEST(A, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    write("b.cpp", gtest("TEST(B, B) {}\n"));
    EXPECT_EQ(record(), 2) << "a new file matches the glob";
}

TEST_P(Project, AMacroOfAnInstalledModuleMayAddTheTests) {
    dir.write("house/House.cmake", "macro(house_layout)\n  add_subdirectory(src)\n  if(HOUSE_TESTS)\n    add_subdirectory(test)\n  endif()\nendmacro()\n");
    cmakeLists("list(APPEND CMAKE_MODULE_PATH \"${CMAKE_SOURCE_DIR}/../house\")\ninclude(House)\nhouse_layout()\n", "GTest REQUIRED");
    write("src/CMakeLists.txt", "add_executable(a a_test.cpp)\ntarget_link_libraries(a GTest::gtest_main)\nadd_test(NAME a COMMAND a)\n");
    write("src/a_test.cpp", gtest("TEST(A, Runs) {}\n"));
    write("test/CMakeLists.txt", "add_executable(b b_test.cpp)\n");
    write("test/b_test.cpp", gtest("TEST(B, NeedsAnOption) {}\n"));
    write("old/CMakeLists.txt", "add_executable(c c_test.cpp)\n");
    write("old/c_test.cpp", gtest("TEST(C, Forgotten) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(causes, (std::map<std::string, std::string>{{"B.NeedsAnOption", "condition-false"}, {"C.Forgotten", "directory-not-added"}})) << text;
}

TEST_P(Project, BinaryThatCannotListIsNotAPass) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\nint main() { return 3; }\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 2);
    EXPECT_EQ(causes, (Causes{{"A.B", "unclear"}}));
}

TEST_P(Project, TestsInIncludedFilesFollowTheirIncluder) {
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

TEST_P(Project, SameFileNameElsewhereIsNoExcuse) {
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

TEST_P(Project, ATargetWithTheNameOfTheFileIsNoExcuse) {
    cmakeLists("option(TESTS \"\" ON)\nif(TESTS)\n  add_executable(big_test other.cpp)\n  target_link_libraries(big_test GTest::gtest_main)\n  add_test(NAME big_test COMMAND big_test)\nendif()\n");
    write("other.cpp", gtest("TEST(Other, A) {}\n"));
    write("big_test.cpp", gtest("TEST(Big, A) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Big.A", "no-build-file"}}));
}

TEST_P(Project, EnvironmentModificationReachesTheBinary) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\nset_tests_properties(t PROPERTIES ENVIRONMENT \"RSNR_E=1=2;RSNR_U=x\" ENVIRONMENT_MODIFICATION "
               "\"RSNR_S=set:b;RSNR_S=string_append:c;RSNR_S=string_prepend:a;RSNR_U=unset:;RSNR_P=path_list_append:/a;RSNR_P=path_list_append:/b;RSNR_P=path_list_prepend:/c;RSNR_Q=path_list_prepend:/q;"
               "RSNR_C=cmake_list_append:m;RSNR_C=cmake_list_append:n;RSNR_C=cmake_list_prepend:l;RSNR_D=cmake_list_prepend:d\")\n");
    write("t.cpp", gtest(R"(#include <cstdlib>
#include <string>
TEST(A, B) {}
std::string value(const char* name) { const char* v = std::getenv(name); return v ? v : "-"; }
int main(int c, char** v) {
#ifdef _WIN32
  const std::string p = "/c;/a;/b";
#else
  const std::string p = "/c:/a:/b";
#endif
  if (value("RSNR_E") != "1=2" || value("RSNR_S") != "abc" || value("RSNR_U") != "-" || value("RSNR_P") != p || value("RSNR_Q") != "/q" || value("RSNR_C") != "l;m;n" || value("RSNR_D") != "d") return 3;
  testing::InitGoogleTest(&c, v);
  return RUN_ALL_TESTS();
}
)"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
}

TEST_P(Project, WhatCTestIsToldIsFollowed) {
    cmakeLists(R"(add_executable(t t.cpp)
target_link_libraries(t GTest::gtest)
add_test(NAME plain COMMAND t --gtest_filter=A.Plain)
add_test(NAME env COMMAND t)
set_tests_properties(env PROPERTIES ENVIRONMENT "GTEST_FILTER=A.Env*-A.EnvNot")
add_test(NAME off COMMAND t --gtest_filter=A.Switched)
set_tests_properties(off PROPERTIES DISABLED TRUE)
add_test(NAME also COMMAND t --gtest_also_run_disabled_tests --gtest_filter=A.DISABLED_On)
set_tests_properties(plain env off also PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/data")
)");
    write("data/here.txt", "");
    write("t.cpp", gtest("#include <fstream>\nTEST(A, Plain) {}\nTEST(A, Env) {}\nTEST(A, EnvNot) {}\nTEST(A, Switched) {}\nTEST(A, DISABLED_On) {}\nTEST(A, DISABLED_Off) {}\n"
                         "int main(int c, char** v) {\n  if (!std::ifstream(\"here.txt\")) return 3;\n  testing::InitGoogleTest(&c, v);\n  return RUN_ALL_TESTS();\n}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(causes, (std::map<std::string, std::string>{{"A.EnvNot", "not-in-ctest"}, {"A.Switched", "switched-off"}, {"A.DISABLED_Off", "switched-off"}})) << text;
}

// "all" is finished, and CTest has entries for programs that are not part of it.
TEST_P(Project, ProgramsOutsideAllDoNotMakeTheBuildUnfinished) {
    cmakeLists(R"(
add_executable(t t.cpp)
target_link_libraries(t GTest::gtest_main)
add_test(NAME t COMMAND t)
add_executable(slow EXCLUDE_FROM_ALL slow.cpp)
target_link_libraries(slow GTest::gtest_main)
gtest_discover_tests(slow)
add_executable(plain EXCLUDE_FROM_ALL plain.cpp)
target_link_libraries(plain GTest::gtest_main)
set_target_properties(plain PROPERTIES OUTPUT_NAME other)
add_test(NAME "plain one" COMMAND plain)
if(GHOST)
  add_test(NAME ghost COMMAND ${CMAKE_BINARY_DIR}/nowhere/t)
endif()
)");
    write("t.cpp", gtest("TEST(A, Runs) {}\n"));
    write("slow.cpp", gtest("TEST(Slow, NotBuilt) {}\n"));
    write("plain.cpp", gtest("TEST(Plain, NotBuilt) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Slow.NotBuilt", "target-not-built"}, {"Plain.NotBuilt", "target-not-built"}})) << text;
    ASSERT_TRUE(make("b", "slow") && make("b", "plain"));
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    ASSERT_TRUE(configure("b", {"-DGHOST=ON"}) && make());
    EXPECT_EQ(record(), 2) << "nothing says where that program comes from";
}

// Whatever a program does when it is asked for its tests, the answer is never a pass.
TEST_P(Project, ProgramsThatAnswerBadlyAreNamed) {
    cmakeLists("foreach(n fails hangs crowds)\n  add_executable(${n} ${n}.cpp)\n  target_link_libraries(${n} GTest::gtest)\n  add_test(NAME ${n} COMMAND ${n})\nendforeach()\n");
    write("fails.cpp", gtest("TEST(Fails, X) {}\nint main() { return 7; }\n"));
    write("hangs.cpp", gtest("#include <chrono>\n#include <thread>\nTEST(Hangs, X) {}\nint main() { std::this_thread::sleep_for(std::chrono::seconds(30)); }\n"));
    write("crowds.cpp", gtest("#include <cstdio>\nTEST(Crowds, X) {}\nint main() { std::puts(\"hello\"); }\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record("b", {"--timeout", "2"}), 0);
    EXPECT_EQ(report(), 2) << text;
    EXPECT_EQ(causes, (std::map<std::string, std::string>{{"Fails.X", "unclear"}, {"Hangs.X", "unclear"}, {"Crowds.X", "unclear"}})) << text;
    EXPECT_NE(text.find("exit code 7"), std::string::npos) << text;
    EXPECT_NE(text.find("did not answer in time"), std::string::npos) << text;
}

TEST(Record, RefusesOtherGenerators) {
    TempDir dir;
    dir.write("b/CMakeCache.txt", "CMAKE_GENERATOR:INTERNAL=Xcode\nCMAKE_HOME_DIRECTORY:INTERNAL=" + dir.path().generic_string() + "\n");
    RecordOptions o;
    o.build = dir.path() / "b";
    EXPECT_THROW(makeRecord(o), CannotCheck);
}

// Catch2 v2 is one header of 18,000 lines. This one answers the same questions in the same form.
TEST_P(Project, Catch2VersionTwoFindsTestsByFileAndLine) {
    cmakeLists("add_library(l STATIC lost.cpp)\nadd_executable(t t.cpp)\ntarget_link_libraries(t l)\nadd_test(NAME t COMMAND t)\n"
               "add_executable(escaped escaped.cpp)\nadd_test(NAME e1 COMMAND escaped [==[v\\[0\\]]==])\nadd_test(NAME e2 COMMAND escaped [==[v\\[1\\]]==])\nadd_test(NAME p COMMAND escaped p)\nadd_executable(twin twin/escaped.cpp)\n");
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
    bool names = false, list = false, high = false, hidden = false, none = false;
    for (int i = 1; i < c; ++i) {
        names |= !std::strcmp(v[i], "--list-test-names-only");
        list |= !std::strcmp(v[i], "--list-tests");
        high |= !std::strcmp(v[i], "high");
        hidden |= !std::strcmp(v[i], "[.]");
        if (!std::strcmp(v[i], "--reporter")) return 255;
        none |= v[i][0] != '-' && std::strchr(v[i], '\\');  // as in 2.9.2, where an escaped name selects nothing
    }
    int n = 0;
    for (auto& t : cases()) {
        if (none || (t.tags[0] == '[' && t.tags[1] == '.') != hidden) continue;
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
    write("twin/escaped.cpp", "#include \"../catch/catch.hpp\"\n\n\nTEST_CASE(\"p\", \"\") {}\nint main(int c, char** v) { return answer(c, v); }\n");
    write("escaped.cpp", "#include \"catch/catch.hpp\"\nTEST_CASE(\"v[0]\", \"\") {}\nTEST_CASE(\"v[1]\", \"\") {}\nTEST_CASE(\"p\", \"\") {}\nint main(int c, char** v) { return answer(c, v); }\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1) << text;
    EXPECT_EQ(seen, 2);
    EXPECT_EQ(causes, (Causes{{"p", "not-in-ctest"}, {"slow", "switched-off"}, {"same", "not-linked"}, {"v[0]", "not-in-ctest"}, {"v[1]", "not-in-ctest"}})) << text;
}

#ifdef RSNR_HAVE_CATCH2
TEST_P(Project, Catch2) {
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
add_executable(by_file one.cpp two.cpp)
target_link_libraries(by_file Catch2::Catch2WithMain)
add_test(NAME one COMMAND by_file -\# [\#one])
)", "Catch2 3 REQUIRED");
    const std::string inc = "#include <catch2/catch_test_macros.hpp>\n#include <catch2/catch_template_test_macros.hpp>\n";
    write("t.cpp", inc + "TEST_CASE(\"plain, with [odd] chars\") {}\nTEST_CASE(\"hidden\", \"[.]\") {}\nSCENARIO(\"story\") {}\nTEMPLATE_TEST_CASE(\"typed\", \"\", int, char) {}\n#if 0\nTEST_CASE(\"guarded\") {}\n#endif\n");
    write("lost.cpp", inc + "TEST_CASE(\"lost by the linker\") {}\nSCENARIO(\"lost story\") {}\nTEMPLATE_TEST_CASE(\"lost type\", \"\", int) {}\n");
    write("one.cpp", inc + "TEST_CASE(\"in one\") {}\n");
    write("two.cpp", inc + "TEST_CASE(\"in two\") {}\n");
    write("tagged.cpp", inc + "TEST_CASE(\"q\", \"[quick]\") {}\nTEST_CASE(\"s\", \"[slow]\") {}\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"hidden", "switched-off"}, {"guarded", "compiled-out"}, {"lost by the linker", "not-linked"}, {"Scenario: lost story", "not-linked"}, {"lost type", "not-linked"}, {"s", "not-in-ctest"}, {"in two", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 5);
}
#endif

TEST_P(Project, AChangedHeaderMakesTheBuildUnfinished) {
    cmakeLists("add_subdirectory(sub)\n");
    write("sub/CMakeLists.txt", "include_directories(.)\nadd_library(l STATIC \"a b.cpp\")\nadd_executable(t t.cpp)\ntarget_link_libraries(t l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("sub/h.h", "int one();\n");
    write("sub/a b.cpp", "#include \"h.h\"\nint one() { return 1; }\n");
    write("sub/t.cpp", gtest("#include <h.h>\nTEST(A, B) { one(); }\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    // make 3.81 on macOS compares whole seconds and would not see a faster change.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    write("sub/h.h", "int one(); // changed\n");
    EXPECT_EQ(record(), 2);
    ASSERT_TRUE(make());
    EXPECT_EQ(record(), 0);
    write("sub/CMakeLists.txt", readFile(dir.path() / "src/sub/CMakeLists.txt") + "add_executable(u t.cpp)\n");
    EXPECT_EQ(record(), 2) << "CMake has to run again";
}

TEST_P(Project, QuietMakefilesAndSharedLibrariesAreUnderstood) {
    cmakeLists("set_property(GLOBAL PROPERTY RULE_MESSAGES OFF)\nset(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)\n"
               "add_library(l STATIC lost.cpp)\ntarget_link_libraries(l GTest::gtest)\nadd_library(s SHARED s.cpp)\nadd_library(o OBJECT o.cpp)\ntarget_link_libraries(o GTest::gtest)\n"
               "add_executable(t t.cpp $<TARGET_OBJECTS:o>)\ntarget_link_libraries(t s l GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n"
               "add_custom_target(util ALL)\nadd_custom_command(TARGET util POST_BUILD COMMAND ${CMAKE_COMMAND} -E true)\n");
    write("s.cpp", "int s() { return 1; }\n");
    write("lost.cpp", gtest("TEST(Lost, A) {}\n"));
    write("o.cpp", gtest("TEST(Object, A) {}\n"));
    write("t.cpp", gtest("int s();\nTEST(A, B) { s(); }\n"));
    ASSERT_TRUE(configure());
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Lost.A", "not-linked"}})) << text;
    EXPECT_EQ(seen, 2);
}

TEST_P(Project, HeadersThatCMakeLooksForItselfAreEnough) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include \"in.ipp\"\n"));
    write("in.ipp", "TEST(In, A) {}\n");
    ASSERT_TRUE(configure("b", {"-DCMAKE_DEPENDS_USE_COMPILER=OFF"}));
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    EXPECT_EQ(seen, 1);
}

// The header is forced into every file of the target, so a file nobody compiles shows no framework.
TEST_P(Project, AForgottenFileThatReliesOnAPrecompiledHeaderIsFound) {
    write("fixture.h", "#include <gtest/gtest.h>\nstruct Fixture : testing::Test {};\n");
    write("t/a.cpp", gtest("TEST(A, Runs) {}\n"));
    write("t/forgotten.cpp", "TEST_F(Fixture, Forgotten) {}\n");
    write("t/net/forgotten.cpp", "TEST(Net, Forgotten) {}\n");
    write("t/later.cpp", "TEST(Later, NotBuilt) {}\n");
    write("t/own.cpp", "#define TEST(a, b) void a##b()\nTEST(Own, Macro) {}\n");
    write("elsewhere/other.cpp", "TEST(Other, Framework) {}\n");
    cmakeLists("add_executable(t t/a.cpp)\ntarget_precompile_headers(t PRIVATE fixture.h)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n"
               "add_executable(later EXCLUDE_FROM_ALL t/later.cpp)\ntarget_precompile_headers(later PRIVATE fixture.h)\ntarget_link_libraries(later GTest::gtest_main)\n");
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Fixture.Forgotten", "no-build-file"}, {"Net.Forgotten", "no-build-file"}, {"Later.NotBuilt", "target-not-built"}})) << text;
    EXPECT_NE(text.find("Not checked: 2 test macros"), std::string::npos) << text;
}

// One larger project with the habits of real ones side by side: other output directories and names,
// object libraries, unity builds, precompiled headers, sources for one configuration, odd file names.
TEST_P(Project, AMixedProjectIsReadCorrectly) {
    write("CMakeLists.txt", R"(cmake_minimum_required(VERSION 3.20)
project(Mixed VERSION 1.2 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_DEBUG_POSTFIX d)
set(CMAKE_LINK_DEPENDS_USE_LINKER OFF)  # GNU ld does not escape the spaces in its list, and Ninja reads nonsense
enable_testing()
find_package(GTest REQUIRED)
include(GoogleTest)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
foreach(part core whole objects unity pch shared "odd (dir) x")
  add_subdirectory("${part}")
endforeach()
add_subdirectory(own)
)");
    // A library with C, a generated source and a version, and its tests under another file name.
    write("core/CMakeLists.txt", R"(
add_custom_command(OUTPUT made.cpp COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/made.cpp.in made.cpp DEPENDS made.cpp.in)
add_library(core STATIC core.c "${CMAKE_CURRENT_BINARY_DIR}/made.cpp")
add_executable(unit.core-1.2 core_test.cpp a/same.cpp b/same.cpp $<$<CONFIG:Release>:release_only.cpp>)
set_target_properties(unit.core-1.2 PROPERTIES OUTPUT_NAME core-tests DEBUG_POSTFIX -dbg)
target_link_libraries(unit.core-1.2 PRIVATE core GTest::gtest_main)
gtest_discover_tests(unit.core-1.2 TEST_PREFIX core: PROPERTIES LABELS core)
add_executable(variant core_test.cpp)
target_compile_definitions(variant PRIVATE VARIANT)
target_link_libraries(variant PRIVATE core GTest::gtest_main)
add_test(NAME variant COMMAND ${CMAKE_COMMAND} -E env "MODE=a b" $<TARGET_FILE:variant> --gtest_filter=-*.LeftOut)
)");
    write("core/core.c", "int core(void) { return 1; }\n");
    write("core/made.cpp.in", "int made() { return 2; }\n");
    write("core/core_test.cpp", gtest("extern \"C\" int core(void);\nint made();\nTEST(Core, C) { EXPECT_EQ(core() + made(), 3); }\n#ifdef VARIANT\nTEST(Core, OnlyInTheVariant) {}\nTEST(Core, LeftOut) {}\n#endif\n"));
    write("core/a/same.cpp", gtest("TEST(SameA, Runs) {}\n"));
    write("core/b/same.cpp", gtest("TEST(SameB, Runs) {}\n"));
    write("core/release_only.cpp", gtest("TEST(Release, Only) {}\n"));
    // Nothing but tests in a library that is linked as a whole, and next to it one that is not.
    write("whole/CMakeLists.txt", R"(
add_library(whole STATIC whole.cpp)
target_link_libraries(whole PRIVATE GTest::gtest)
add_library(lost STATIC lost.cpp)
target_link_libraries(lost PRIVATE GTest::gtest)
add_executable(all_of_it main.cpp)
if(CMAKE_VERSION VERSION_LESS 3.24)
  target_sources(all_of_it PRIVATE whole.cpp)
else()
  target_link_libraries(all_of_it PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,whole>")
endif()
target_link_libraries(all_of_it PRIVATE lost GTest::gtest)
add_test(NAME all_of_it COMMAND all_of_it)
)");
    write("whole/main.cpp", gtest("int main(int c, char** v) { testing::InitGoogleTest(&c, v); return RUN_ALL_TESTS(); }\n"));
    write("whole/whole.cpp", gtest("TEST(Whole, Runs) {}\n"));
    write("whole/lost.cpp", gtest("TEST(Whole, Lost) {}\n"));
    write("objects/CMakeLists.txt", R"(
add_library(cases OBJECT one.cpp deep/one.cpp)
target_link_libraries(cases PUBLIC GTest::gtest)
add_library(more OBJECT more.cpp)
target_link_libraries(more PUBLIC GTest::gtest)
add_executable(objects $<TARGET_OBJECTS:more>)
target_link_libraries(objects PRIVATE cases GTest::gtest_main)
add_test(NAME objects COMMAND objects)
)");
    write("objects/one.cpp", gtest("TEST(Objects, One) {}\n"));
    write("objects/deep/one.cpp", gtest("TEST(Objects, DeepOne) {}\n"));
    write("objects/more.cpp", gtest("TEST(Objects, More) {}\n"));
    write("unity/CMakeLists.txt", R"(
add_executable(unity a.cpp b.cpp alone.cpp)
set_target_properties(unity PROPERTIES UNITY_BUILD ON)
set_source_files_properties(alone.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
target_link_libraries(unity PRIVATE GTest::gtest_main)
add_test(NAME unity COMMAND unity)
)");
    write("unity/a.cpp", gtest("TEST(Unity, A) {}\n"));
    write("unity/b.cpp", gtest("#include \"cases.inc\"\nTEST(Unity, B) {}\n#if 0\nTEST(Unity, Never) {}\n#endif\n"));
    write("unity/cases.inc", "TEST(Unity, Included) {}\n");
    write("unity/alone.cpp", gtest("TEST(Unity, Alone) {}\n"));
    // No file here includes GoogleTest itself.
    write("pch/CMakeLists.txt", R"(
add_executable(pch p.cpp own.cpp)
target_precompile_headers(pch PRIVATE <gtest/gtest.h> "fixture.h")
target_link_libraries(pch PRIVATE GTest::gtest_main)
add_test(NAME pch COMMAND pch)
add_executable(pch_again q.cpp)
target_precompile_headers(pch_again REUSE_FROM pch)
target_link_libraries(pch_again PRIVATE GTest::gtest_main)
add_executable(other EXCLUDE_FROM_ALL other.cpp)
target_link_libraries(other PRIVATE GTest::gtest_main)
)");
    write("pch/fixture.h", "struct Fixture : testing::Test {};\n");
    write("pch/p.cpp", "TEST(Pch, Runs) {}\nTEST_F(Fixture, Runs) {}\n");
    write("pch/own.cpp", "#include \"fixture2.h\"\nTEST_F(Own, Runs) {}\n");
    write("pch/fixture2.h", "struct Own : testing::Test {};\n");
    write("pch/q.cpp", "TEST(Pch, NotStarted) {}\n");
    write("pch/other.cpp", gtest("TEST(Pch, NotBuilt) {}\n"));
    write("shared/CMakeLists.txt", R"(
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
add_library(engine SHARED engine.cpp)
set_target_properties(engine PROPERTIES VERSION 1.2.3 SOVERSION 1 OUTPUT_NAME engine-1)
add_library(plugin MODULE plugin.cpp)
target_link_libraries(plugin PRIVATE engine)
add_executable(engine_test engine_test.cpp)
set_target_properties(engine_test PROPERTIES VERSION 1.2 FOLDER "Tests/Engine")
target_link_libraries(engine_test PRIVATE engine GTest::gtest_main)
gtest_add_tests(TARGET engine_test)
add_custom_command(TARGET engine_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:plugin> $<TARGET_FILE_DIR:engine_test>)
)");
    write("shared/engine.cpp", "int engine() { return 1; }\n");
    write("shared/plugin.cpp", "int engine();\nint plugin() { return engine(); }\n");
    write("shared/engine_test.cpp", gtest("int engine();\nTEST(Engine, Runs) { EXPECT_EQ(engine(), 1); }\n"));
    write("odd (dir) x/CMakeLists.txt", "add_executable(odd \"a b + c.cpp\" \"x,y=z.cpp\")\ntarget_link_libraries(odd PRIVATE GTest::gtest_main)\nadd_test(NAME odd COMMAND odd)\n");
    write("odd (dir) x/a b + c.cpp", gtest("TEST(Odd, Runs) {}\n"));
    write("odd (dir) x/x,y=z.cpp", gtest("TEST(Odd, Comma) {}\n"));
    // A project of its own inside, which has its own solution in Visual Studio.
    write("own/CMakeLists.txt", R"(project(Own CXX)
add_executable(own own.cpp)
target_link_libraries(own PRIVATE GTest::gtest_main)
set_target_properties(own PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR} RUNTIME_OUTPUT_DIRECTORY_DEBUG ${PROJECT_BINARY_DIR}/dbg)
add_test(NAME own COMMAND own WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
)");
    write("own/own.cpp", gtest("TEST(Own, Project) {}\n"));

    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(run({"ctest", "-C", "Debug"}, dir.path() / "b").code, 0) << "the suite must be green";
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Core.LeftOut", "not-in-ctest"}, {"Release.Only", "condition-false"}, {"Whole.Lost", "not-linked"}, {"Unity.Never", "compiled-out"},
                              {"Pch.NotStarted", "not-in-ctest"}, {"Pch.NotBuilt", "target-not-built"}})) << text;
    EXPECT_EQ(seen, 19) << text;
}

TEST_P(SeveralConfigurations, AreRecordedOneAtATime) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n#ifdef NDEBUG\nTEST(A, OnlyInRelease) {}\n#endif\n"));
    // Visual C++ links GoogleTest's debug build only to programs with the same runtime.
    ASSERT_TRUE(configure("b", {"-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebugDLL"}));
    EXPECT_EQ(record(), 2) << "nothing built";
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0) << "only one has been built";
    EXPECT_EQ(report({"--strict", "b.json"}), 1);
    EXPECT_EQ(causes, (Causes{{"A.OnlyInRelease", "compiled-out"}}));
    EXPECT_EQ(record("b", {"--config", "Release"}), 2) << "not built";
    EXPECT_EQ(record("b", {"--config", "Fast"}), 2) << "no such configuration";
    ASSERT_EQ(run({RSNR_CMAKE, "--build", "b", "--config", "Release"}, dir.path(), std::chrono::seconds(300)).code, 0);
    EXPECT_EQ(record(), 2) << "Debug or Release?";
    ASSERT_EQ(record("b", {"--config", "Release"}), 0);
    EXPECT_EQ(report({"--strict", "b.json"}), 0) << text;
}

// Sources, file names, directories, test plans and #if that differ between the configurations.
TEST_P(SeveralConfigurations, EachHasItsOwnTests) {
    cmakeLists(R"(
add_library(lib STATIC lost.cpp)
target_link_libraries(lib GTest::gtest)
add_executable(t t.cpp $<$<CONFIG:Release>:release_only.cpp>)
target_link_libraries(t lib GTest::gtest_main)
set_target_properties(t PROPERTIES DEBUG_POSTFIX _d RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/out")
add_test(NAME t COMMAND t)
add_executable(debug debug.cpp)
target_link_libraries(debug GTest::gtest_main)
add_test(NAME debug COMMAND debug CONFIGURATIONS Debug)
add_executable(found found.cpp)
target_link_libraries(found GTest::gtest_main)
gtest_discover_tests(found)
)");
    write("t.cpp", gtest("TEST(A, Always) {}\n#ifdef NDEBUG\nTEST(A, InRelease) {}\n#else\nTEST(A, InDebug) {}\n#endif\n"));
    write("release_only.cpp", gtest("TEST(Release, File) {}\n"));
    write("lost.cpp", gtest("TEST(Lost, Everywhere) {}\n"));
    write("debug.cpp", gtest("TEST(Debug, Planned) {}\n"));
    write("found.cpp", gtest("TEST(Found, ByCMake) {}\n"));
    ASSERT_TRUE(configure("b", {"-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebugDLL"}));
    // One after the other: gtest_discover_tests() has one list for all configurations, that of the last build.
    ASSERT_TRUE(make());
    ASSERT_EQ(record("b", {"--config", "Debug", "--job", "debug", "-o", "debug.json"}), 0);
    ASSERT_EQ(run({RSNR_CMAKE, "--build", "b", "--config", "Release"}, dir.path(), std::chrono::seconds(300)).code, 0);
    ASSERT_EQ(record("b", {"--config", "Release", "--job", "release", "-o", "release.json"}), 0);
    EXPECT_EQ(report({"debug.json"}), 1);
    EXPECT_EQ(causes, (Causes{{"A.InRelease", "compiled-out"}, {"Release.File", "condition-false"}, {"Lost.Everywhere", "not-linked"}})) << text;
    EXPECT_EQ(seen, 4) << text;
    EXPECT_EQ(report({"release.json"}), 1);
    EXPECT_EQ(causes, (Causes{{"A.InDebug", "compiled-out"}, {"Debug.Planned", "not-in-ctest"}, {"Lost.Everywhere", "not-linked"}})) << text;
    EXPECT_EQ(seen, 4) << text;
    EXPECT_EQ(report({"debug.json", "release.json"}), 1);
    EXPECT_EQ(causes, (Causes{{"Lost.Everywhere", "not-linked"}})) << text;
    EXPECT_EQ(seen, 6) << text;
    // A change makes both unfinished, and building one of them finishes only that one.
    write("found.cpp", gtest("TEST(Found, ByCMake) {}\nTEST(Found, Later) {}\n"));
    EXPECT_EQ(record("b", {"--config", "Debug"}), 2);
    EXPECT_EQ(record("b", {"--config", "Release"}), 2);
    ASSERT_TRUE(make());
    EXPECT_EQ(record("b", {"--config", "Debug"}), 0);
    EXPECT_EQ(record("b", {"--config", "Release"}), 2);
}

static std::vector<std::string> generators() {
    std::vector<std::string> v{"Ninja", "Ninja Multi-Config"};
#ifdef RSNR_MAKEFILES
    v.push_back(RSNR_MAKEFILES);
#endif
#ifdef RSNR_VISUAL_STUDIO
    v.push_back(RSNR_VISUAL_STUDIO);
#endif
    return v;
}
static std::vector<std::string> multiConfigGenerators() {
    std::vector<std::string> v;
    for (auto& g : generators()) if (g == "Ninja Multi-Config" || startsWith(g, "Visual Studio")) v.push_back(g);
    return v;
}
INSTANTIATE_TEST_SUITE_P(With, SeveralConfigurations, ::testing::ValuesIn(multiConfigGenerators()));
INSTANTIATE_TEST_SUITE_P(With, Project, ::testing::ValuesIn(generators()), [](const auto& i) {
    std::string name;
    for (char c : i.param) if (std::isalnum(static_cast<unsigned char>(c))) name += c;
    return name;
});

// Two old ways to answer --list-test-cases: up to 2.2 there was no XML, up to 2.3.5 no file and line in it.
TEST_P(Project, OldDoctestListsNamesOnly) {
    cmakeLists(R"(
add_library(lib STATIC lost.cpp)
add_executable(text t.cpp)
target_link_libraries(text lib)
add_test(NAME text COMMAND text)
add_executable(xml x.cpp)
target_compile_definitions(xml PRIVATE XML)
add_test(NAME xml COMMAND xml)
add_executable(twin twin.cpp)
add_executable(commas commas.cpp)
add_test(NAME one COMMAND commas --test-case=one)
add_test(NAME two COMMAND commas "--test-case=one\\, two")
foreach(i RANGE 60)  # more than there are questions to a program
  add_test(NAME three${i} COMMAND commas "--test-case=one\\, three")
endforeach()
)");
    write("doctest.h", R"(#include <cstdio>
#include <cstring>
#include <vector>
inline std::vector<const char*>& names() { static std::vector<const char*> v; return v; }
struct Case { Case(const char* n) { names().push_back(n); } };
#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)
#define TEST_CASE(n) static Case JOIN(c, __LINE__)(n); void JOIN(f, __LINE__)()
#define SCENARIO(n) TEST_CASE("  Scenario: " n)
#define TEST_CASE_TEMPLATE(n, T, ...) static Case JOIN(c, __LINE__)(n "<int>"); template <class T> void JOIN(f, __LINE__)()
#ifdef DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <string>
int main(int n, char** arg) {
    bool list = false;
    for (int i = 1; i < n; ++i) {
        list |= !std::strcmp(arg[i], "--dt-list-test-cases");
        if (std::strncmp(arg[i], "--test-case=", 12)) continue;
        std::vector<const char*> chosen;  // every comma separates two filters
        for (auto c : names()) if (("," + std::string(arg[i] + 12) + ",").find("," + std::string(c) + ",") != std::string::npos) chosen.push_back(c);
        names() = chosen;
    }
    if (!list) return 1;
#ifdef XML
    std::puts("<?xml version=\"1.0\"?>\n<doctest binary=\"x\">");
    for (auto c : names()) std::printf("  <TestCase name=\"%s\"/>\n", std::strstr(c, "<int>") ? "typed&lt;int>" : c);
    std::puts("</doctest>");
#else
    std::puts("[doctest] listing all test case names\n===============");
    for (auto c : names()) std::puts(c);
    std::puts("===============\n[doctest] unskipped test cases passing the current filters: 3");
#endif
}
#endif
)");
    const std::string main = "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include \"doctest.h\"\n";
    write("t.cpp", main + "TEST_CASE(\"plain\") {}\nSCENARIO(\"story\") {}\nTEST_CASE_TEMPLATE(\"typed\", T, int) {}\n");
    write("x.cpp", main + "TEST_CASE(\"plain x\") {}\nSCENARIO(\"story x\") {}\nTEST_CASE_TEMPLATE(\"typed\", T, int) {}\n");
    write("twin.cpp", main + "TEST_CASE(\"plain\") {}\n");  // CTest starts only the one in t.cpp
    write("lost.cpp", "#include \"doctest.h\"\nTEST_CASE(\"lost\") {}\nSCENARIO(\"lost story\") {}\n");
    // CMake's part of doctest writes a comma in a name as \, since 2.3.3, and doctest reads that since 2.4.7.
    write("commas.cpp", main + "TEST_CASE(\"one\") {}\nTEST_CASE(\"one, two\") {}\nTEST_CASE(\"one, three\") {}\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"plain", "not-in-ctest"}, {"lost", "not-linked"}, {"Scenario: lost story", "not-linked"}, {"one, two", "not-in-ctest"}, {"one, three", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 7);
    EXPECT_NE(text.find("--test-case=one\\, two, which selects no test"), text.npos) << text;
    EXPECT_NE(text.find("Before version 2.4.7"), text.npos) << text;
}

class OneGenerator : public Project {};  // for tests that say nothing about the build
#ifdef RSNR_VISUAL_STUDIO
INSTANTIATE_TEST_SUITE_P(With, OneGenerator, ::testing::Values("Ninja", RSNR_VISUAL_STUDIO));
#else
INSTANTIATE_TEST_SUITE_P(With, OneGenerator, ::testing::Values("Ninja"));
#endif

// A list that ends too early must not look like a program without the rest of the tests.
TEST_P(OneGenerator, ListsThatAreNoListsAreNamed) {
    cmakeLists(R"(include_directories(.)
foreach(n doctest boost catch)
  add_library(${n}_lib STATIC ${n}_lib.cpp)
  add_executable(${n} ${n}.cpp)
  target_link_libraries(${n} ${n}_lib)
  add_test(NAME ${n} COMMAND ${n})
endforeach()
)");
    const std::string answer = R"(#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>
int answer(int n, char** arg, std::string all) {
    const char* set = std::getenv("ANSWER");
    const std::string how = set ? set : "";
    if (how == "hang") std::this_thread::sleep_for(std::chrono::seconds(60));
    bool filter = false;
    for (int i = 1; i < n; ++i) filter |= std::string(arg[i]).find('*') != std::string::npos;
    if (how == "nothing" || (how == "no filter" && filter)) return 0;
    if (how == "slow filter" && filter) std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    if (how == "noise") all = "hello\n";
    if (how == "cut" || how == "crash") all = all.substr(0, all.find("SECOND"));
    std::fputs(all.c_str(), stdout);
    return how == "crash" ? 3 : 0;
}
int in_lib();
)";
    write("doctest.h", "#define TEST_CASE(n) static const char* name() { return n; } const char* kept = name(); static void f()\n");
    write("boost/test/unit_test.hpp", "#define BOOST_AUTO_TEST_CASE(n) struct n { void test_method(); }; void n::test_method()\n");
    write("catch2/catch_test_macros.hpp", "#define TEST_CASE(n) static const char* name() { return n; } const char* kept_too = name(); static void f()\n");
    const std::string doctest = "#include \"doctest.h\"\n", boost = "#include <boost/test/unit_test.hpp>\n", catch2 = "#include <catch2/catch_test_macros.hpp>\n";
    write("doctest_lib.cpp", doctest + "namespace lib {\nTEST_CASE(\"doctest two\") {}\n}\nint in_lib() { return 0; }\n");
    write("boost_lib.cpp", boost + "BOOST_AUTO_TEST_CASE(boost_two) {}\nint in_lib() { return 0; }\n");
    write("catch_lib.cpp", catch2 + "namespace lib {\nTEST_CASE(\"catch two\") {}\n}\nint in_lib() { return 0; }\n");
    write("doctest.cpp", doctest + "TEST_CASE(\"doctest one\") {}\n" + answer + "int main(int n, char** arg) { return in_lib() + answer(n, arg, \"<doctest binary=\\\"list-test-cases\\\">\\n"
                         "<TestCase name=\\\"doctest one\\\" filename=\\\"doctest.cpp\\\" line=\\\"2\\\"/>\\n<!--SECOND-->\\n"
                         "<TestCase name=\\\"doctest two\\\" filename=\\\"doctest_lib.cpp\\\" line=\\\"3\\\"/>\\n</doctest>\\n\"); }\n");
    write("boost.cpp", boost + "BOOST_AUTO_TEST_CASE(boost_one) {}\n" + answer + "int main(int n, char** arg) { return in_lib() + answer(n, arg, \"digraph G {rankdir=LR;\\n"
                       "tu1[color=green,label=\\\"m\\\"];\\n{\\ntu65536[shape=x,color=green,label=\\\"boost_one|boost.cpp(2)\\\"];\\ntu1 -> tu65536;\\n\"\n"
                       "\"tu65537[SECOND,color=green,label=\\\"boost_two|boost_lib.cpp(2)\\\"];\\ntu1 -> tu65537;\\n}\\n}\\n\"); }\n");
    write("catch.cpp", catch2 + "TEST_CASE(\"catch one\") {}\n" + answer + "int main(int n, char** arg) { return in_lib() + answer(n, arg, \"<MatchingTests>\\n"
                       "<TestCase><Name>catch one</Name><File>catch.cpp</File><Line>2</Line></TestCase>\\n<!--SECOND-->\\n"
                       "<TestCase><Name>catch two</Name><File>catch_lib.cpp</File><Line>3</Line></TestCase>\\n</MatchingTests>\\n\"); }\n");
    ASSERT_TRUE(configure() && make());
    for (const std::string f : {"doctest", "boost", "catch"}) {
        const std::string one = f + (f == "boost" ? "_one" : " one"), two = f + (f == "boost" ? "_two" : " two");
        EXPECT_EQ(recorded(f, {}), (Names{one, two}));
        for (const std::string how : {"nothing", "noise", "cut", "crash", "hang"}) {
            EXPECT_EQ(recorded(f, {}, "ENVIRONMENT ANSWER=" + how, {"--timeout", how == "hang" ? "2" : "30"}), Names{}) << how;
            report();  // the other two are not started now
            EXPECT_EQ(causes[one], "unclear") << how << "\n" << text;
            EXPECT_EQ(causes[two], "unclear") << how << "\n" << text;
        }
        if (f == "boost") continue;  // is not asked
        // It lists its tests, but not with a filter, or that takes too long. In doubt all are started.
        const std::vector<std::string> some{(f == "doctest" ? "-tc=" : "") + f + " o*"};
        EXPECT_EQ(recorded(f, some, "ENVIRONMENT \"ANSWER=no filter\""), (Names{one, two}));
        EXPECT_NE(said.find("could not be resolved; all its tests are counted as started"), said.npos) << said;
        EXPECT_EQ(recordedAll(f, {some, some, some}, "ENVIRONMENT \"ANSWER=slow filter\"", {"--timeout", "2"}), (Names{one, two}));
        EXPECT_NE(said.find("could not be resolved"), said.npos) << said;
    }
}

TEST_P(OneGenerator, OverwritesNothingButItsOwnFiles) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    ASSERT_TRUE(configure() && make());
    const std::string before = readFile(dir.path() / "src/t.cpp");
    auto exit = [&](std::vector<std::string> a) {
        a.insert(a.begin(), RSNR_PROGRAM);
        return run(a, dir.path()).code;
    };
    EXPECT_EQ(exit({"record", "--build", "b", "-o", "src/t.cpp"}), 2);
    dir.write("empty.json", "");
    for (int i = 0; i < 2; ++i) EXPECT_EQ(exit({"record", "--build", "b", "-o", i ? "empty.json" : "r.json"}), 0);
    EXPECT_EQ(exit({"record", "--build", "b", "-o", "r.json"}), 0) << "a record may be replaced";
    const std::string record = readFile(dir.path() / "r.json");
    EXPECT_EQ(exit({"report", "--source", "src", "--json", "src/t.cpp", "r.json"}), 2);
    EXPECT_EQ(exit({"report", "--source", "src", "--json", "./r.json", "r.json"}), 2);
    EXPECT_EQ(readFile(dir.path() / "src/t.cpp"), before);
    EXPECT_EQ(readFile(dir.path() / "r.json"), record);
    for (int i = 0; i < 2; ++i) EXPECT_EQ(exit({"report", "--source", "src", "--json", "out.json", "r.json"}), 0);
    // Other JSON files are somebody's work as well.
    const std::string presets = "{\n  \"version\": 3\n}\n";
    write("CMakePresets.json", presets);
    EXPECT_EQ(exit({"record", "--build", "b", "-o", "src/CMakePresets.json"}), 2);
    EXPECT_EQ(exit({"report", "--source", "src", "--json", "src/CMakePresets.json", "r.json"}), 2);
    EXPECT_EQ(readFile(dir.path() / "src/CMakePresets.json"), presets);
    EXPECT_EQ(exit({"record", "--build", "b", "-o", "out.json"}), 2) << "a report is no record";
}

// Every file and directory with its time and text.
using Contents = std::map<std::string, std::string>;
static Contents contents(const fs::path& dir) {
    Contents v;
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        const auto name = e.path().lexically_relative(dir).generic_string();
        v[name] = e.is_directory() ? "directory" : std::to_string(static_cast<long long>(e.last_write_time().time_since_epoch().count())) + " " + textHash(readFile(e.path()));
    }
    return v;
}

TEST_P(OneGenerator, ChangesNothingButItsOutput) {
    cmakeLists("file(GLOB files CONFIGURE_DEPENDS *.cpp)\nadd_executable(t ${files})\ntarget_link_libraries(t GTest::gtest_main)\ngtest_discover_tests(t)\nadd_test(NAME again COMMAND t WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    std::vector<std::string> options;
#if !defined(_WIN32) && !defined(__APPLE__)
    options = {"-DCMAKE_CXX_FLAGS=--coverage"};  // such a program leaves files behind when it ends
#endif
    ASSERT_TRUE(configure("b", options) && make());
    const Contents before = contents(dir.path());
    ASSERT_EQ(record(), 0);
    ASSERT_EQ(report(), 0) << text;
    Contents after = contents(dir.path());
    EXPECT_EQ(after.erase("b.json") + after.erase("out.json"), 2u);
    EXPECT_EQ(after, before);
}

// Both files have a test in the same line. The one in third_party/ is not in the report.
TEST_P(OneGenerator, AFileOfThirdPartiesDoesNotStandForItsNamesake) {
    cmakeLists("add_executable(theirs third_party/x_test.cpp y_test.cpp)\ntarget_link_libraries(theirs GTest::gtest_main)\nadd_test(NAME theirs COMMAND theirs)\n"
               "add_executable(ours x_test.cpp)\ntarget_link_libraries(ours GTest::gtest_main)\nadd_test(NAME ours COMMAND ours)\n");
    write("third_party/x_test.cpp", gtest("\nTEST(Their, One) {}\n"));
    write("y_test.cpp", gtest("TEST(Our, Three) {}\n"));
    write("x_test.cpp", gtest("#if X\nTEST(Our, One) {}\n#endif\nTEST(Our, Two) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0) << text;
    EXPECT_EQ(causes, (Causes{{"Our.One", "compiled-out"}})) << text;
}

TEST_P(Project, TestsThatSkipThemselvesAreListed) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\ngtest_discover_tests(t)\nadd_executable(u u.cpp)\ntarget_link_libraries(u GTest::gtest_main)\nadd_test(NAME u COMMAND u)\n");
    write("t.cpp", gtest("#include <cstdlib>\nTEST(A, Runs) {}\nTEST(A, Skips) { GTEST_SKIP() << \"no GPU\"; }\nTEST(A, OnRequest) { if (!std::getenv(\"RSNR_PLEASE\")) GTEST_SKIP(); }\n"
                         "struct P : testing::TestWithParam<int> {};\nTEST_P(P, Some) { if (GetParam() == 1) GTEST_SKIP(); }\nTEST_P(P, None) { GTEST_SKIP() << \"never\"; }\nINSTANTIATE_TEST_SUITE_P(I, P, testing::Values(1, 2));\n"));
    write("u.cpp", gtest("struct F : testing::Test { void SetUp() override { GTEST_SKIP() << \"no network\"; } };\nTEST_F(F, One) {}\nTEST(Before, It) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("CTest has not run here yet"), said.npos) << said;
    EXPECT_EQ(report(), 0) << text;
    EXPECT_EQ(causes, Causes{});

    const std::string ctest = (fs::path(RSNR_CMAKE).parent_path() / "ctest").string();
    ASSERT_EQ(run({ctest, "-C", "Debug", "-j2"}, dir.path() / "b").code, 0) << "the suite must be green";
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("recorded 7 tests, 3 of them in this build. 4 more skipped themselves"), said.npos) << said;
    EXPECT_EQ(report(), 0) << text;
    const Causes all{{"A.Skips", "skipped"}, {"A.OnRequest", "skipped"}, {"P.None", "skipped"}, {"F.One", "skipped"}};
    EXPECT_EQ(causes, all) << text;
    EXPECT_EQ(report({"--strict", "b.json"}), 1);
    EXPECT_NE(text.find("it skipped itself: no GPU"), text.npos) << text;
    EXPECT_NE(text.find("it skipped itself: no network"), text.npos) << text;

    // Another run does what this one did not. CTest keeps only the last log, so the first one is copied.
    fs::copy_file(dir.path() / "b/Testing/Temporary/LastTest.log", dir.path() / "first.log");
    ASSERT_EQ(run({ctest, "-C", "Debug", "-R", "OnRequest"}, dir.path() / "b", std::chrono::seconds(60), {{"RSNR_PLEASE", "1"}}).code, 0);
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 0);
    EXPECT_EQ(causes, Causes{}) << "this log knows one test";
    ASSERT_EQ(record("b", {"--log", "first.log"}), 0);
    EXPECT_EQ(report(), 0);
    EXPECT_EQ(causes, (Causes{{"A.Skips", "skipped"}, {"P.None", "skipped"}, {"F.One", "skipped"}})) << text;
    EXPECT_EQ(record("b", {"--log", "src/t.cpp"}), 2);
    EXPECT_NE(said.find("has no test run of CTest in it"), said.npos) << said;

    // The program is newer than what it wrote.
    fs::last_write_time(dir.path() / "first.log", fs::file_time_type::clock::now() - std::chrono::hours(1));
    ASSERT_EQ(record("b", {"--log", "first.log"}), 0);
    EXPECT_NE(said.find("first.log is older than"), said.npos) << said;
    EXPECT_EQ(report(), 0);
    EXPECT_EQ(causes, Causes{});
}

#ifndef _WIN32
TEST_P(Project, ChecksThatNoRunReachesAreListed) {
    cmakeLists("add_library(o STATIC u.cpp)\ntarget_link_libraries(o GTest::gtest)\nadd_executable(t t.cpp u.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t --gtest_filter=-*.NotInCTest)\n");
    write("t.cpp", gtest("#include <cstdlib>\n#include <vector>\nstatic std::vector<int> none() { return {}; }\n"
                         "TEST(A, Loop) {\n  EXPECT_TRUE(true);\n  for (int x : none()) {\n    EXPECT_EQ(x, 1);\n  }\n}\n"
                         "TEST(A, Early) {\n  if (!std::getenv(\"RSNR_PLEASE\")) return;\n  EXPECT_TRUE(true);\n}\n"
                         "TEST(A, Skips) {\n  if (none().empty()) GTEST_SKIP();\n  EXPECT_TRUE(true);\n}\n"
                         "TEST(A, NotInCTest) {\n  EXPECT_TRUE(true);\n}\n"
                         "TEST(A, DISABLED_Off) {\n  EXPECT_TRUE(true);\n}\n"));
    write("u.cpp", gtest("TEST(B, All) {\n  EXPECT_TRUE(true);\n  if (testing::Test::HasFailure()) FAIL();\n}\n"));
    ASSERT_TRUE(configure("b", {"-DCMAKE_CXX_FLAGS=--coverage"}) && make());
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("This build writes coverage, but no test has run yet"), said.npos) << said;

    const std::string ctest = (fs::path(RSNR_CMAKE).parent_path() / "ctest").string();
    ASSERT_EQ(run({ctest, "-C", "Debug"}, dir.path() / "b").code, 0);
    const Contents before = contents(dir.path());
    ASSERT_EQ(record(), 0);
    Contents after = contents(dir.path());
    after.erase("b.json");
    Contents same = before;
    same.erase("b.json");
    EXPECT_EQ(after, same) << "gcov must only read";
    EXPECT_NE(said.find("in the tests that ran, 2 of 4 lines with a check were never reached"), said.npos) << said;
    report({"--all", "b.json"});
    EXPECT_NE(text.find("  t.cpp  A.Loop\n      line 8  EXPECT_EQ(x, 1)\n  t.cpp  A.Early\n      line 13  EXPECT_TRUE(true)\n\n"), text.npos) << text;

    // The data add up over several runs.
    ASSERT_EQ(run({ctest, "-C", "Debug"}, dir.path() / "b", std::chrono::seconds(60), {{"RSNR_PLEASE", "1"}}).code, 0);
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("1 of 4 lines"), said.npos) << said;

    EXPECT_EQ(record("b", {"--gcov", "no-such-gcov"}), 0);
    EXPECT_NE(said.find("The coverage could not be read"), said.npos) << said;
    EXPECT_NE(said.find("no-such-gcov could not be started"), said.npos) << said;

    // Built again, and not run since.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    write("t.cpp", gtest("TEST(A, New) {\n  EXPECT_TRUE(true);\n}\n"));
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("The coverage of 1 object is older than the object"), said.npos) << said;
    EXPECT_NE(said.find("0 of 1 lines"), said.npos) << said;
}

// The program whose data cannot be read may be the one that reached the line.
TEST_P(OneGenerator, ACheckIsNotLostIfSomeOfTheDataAreUnreadable) {
    cmakeLists("foreach(n 1 2)\n  add_executable(p${n} t.cpp)\n  target_compile_definitions(p${n} PRIVATE WHICH=${n})\n  target_link_libraries(p${n} GTest::gtest_main)\n  add_test(NAME t${n} COMMAND p${n})\nendforeach()\n");
    write("t.cpp", gtest("TEST(A, One) {\n  volatile int n = WHICH;\n  if (n == 2) {\n    EXPECT_EQ(n, 2);\n  }\n}\n"));
    ASSERT_TRUE(configure("b", {"-DCMAKE_CXX_FLAGS=--coverage"}) && make());
    ASSERT_EQ(run({(fs::path(RSNR_CMAKE).parent_path() / "ctest").string(), "-C", "Debug"}, dir.path() / "b").code, 0);
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("0 of 1 lines"), said.npos) << said;

    fs::path data;
    for (const auto& e : fs::recursive_directory_iterator(dir.path() / "b"))
        if (e.path().extension() == ".gcda" && e.path().generic_string().find("/p2.dir/") != std::string::npos) data = e.path();
    ASSERT_FALSE(data.empty());
    const auto written = fs::last_write_time(data);
    fs::last_write_time(data, written - std::chrono::hours(1));
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("is older than the object"), said.npos) << said;
    EXPECT_NE(said.find("0 of 0 lines"), said.npos) << said;

    fs::last_write_time(data, written);
    std::ofstream(data, std::ios::trunc) << "not what gcov expects";
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("The coverage could not be read"), said.npos) << said;
    EXPECT_NE(said.find("0 of 0 lines"), said.npos) << said;
}
#endif

TEST_P(OneGenerator, DirectoriesOnTheCommandLineAreChecked) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    write("old/x_test.cpp", gtest("TEST(Old, One) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record("b", {"--exclude", (dir.path() / "src/old").string()}), 0);
    EXPECT_NE(said.find("recorded 1 tests"), said.npos) << said;
    EXPECT_EQ(said.find("note:"), said.npos) << said;
    ASSERT_EQ(record("b", {"--exclude", "odl"}), 0);
    EXPECT_NE(said.find("recorded 2 tests"), said.npos) << said;
    EXPECT_NE(said.find("--exclude odl names no directory in "), said.npos) << said;
    ASSERT_EQ(record("b", {"--source", "src/old"}), 0);
    EXPECT_NE(said.find("--source is below "), said.npos) << said;
}

// "ctest -C Release" also starts what add_test() has for that configuration only, whatever the generator.
TEST_P(OneGenerator, AConfigurationIsPassedToCTest) {
    if (several()) GTEST_SKIP() << "it has no other configuration here";
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t CONFIGURATIONS Nightly COMMAND t)\nadd_test(NAME other COMMAND ${CMAKE_COMMAND} -E true)\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    ASSERT_EQ(record("b", {"--config", "Nightly"}), 0);
    EXPECT_EQ(report(), 0) << text;
}

#ifdef RSNR_HAVE_CATCH2
// The program may be named in another word, or in the beginning of another name.
TEST_P(OneGenerator, FindsTheProgramInACommandThatNamesItTwice) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t Catch2::Catch2WithMain)\nadd_test(NAME t COMMAND t)\n", "Catch2 3 REQUIRED");
    write("t.cpp", "#include <catch2/catch_test_macros.hpp>\nTEST_CASE(\"one\") {}\n");
    if (!fs::exists("/usr/bin/env")) GTEST_SKIP();
    ASSERT_TRUE(configure() && make());
    for (const std::string& command : {"\"/usr/bin/env\" \"LOG=" + built("t") + ".log\" \"" + built("t") + "\"", "\"/bin/sh\" \"-c\" \"" + built("t") + "_before; " + built("t") + "\""}) {
        dir.write("b/CTestTestfile.cmake", "add_test(x " + command + ")\n");
        ASSERT_EQ(record(), 0);
        EXPECT_EQ(report(), 0) << command << text;
    }
}

#ifndef _WIN32
// Wrappers and shells hand on a filter too.
TEST_P(OneGenerator, FiltersBehindAWrapperAreRead) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <cstdio>\nTEST(A, One) { std::puts(\"RAN A.One\"); }\nTEST(A, Two) { std::puts(\"RAN A.Two\"); }\nTEST(B, One) { std::puts(\"RAN B.One\"); }\n"));
    ASSERT_TRUE(configure() && make());
    const std::string t = built("t"), cmake = RSNR_CMAKE, f = " --gtest_filter=";
    dir.write("b/s/.keep", "");
    for (const std::vector<std::string>& command : std::vector<std::vector<std::string>>{
             {cmake, "-E", "env", "GTEST_FILTER=A.One", t}, {cmake, "-E", "env", "GTEST_FILTER=A.One", "--unset=GTEST_FILTER", t}, {cmake, "-E", "env", "GTEST_FILTER=A.One", t, "--gtest_filter=B.*"},
             {cmake, "-E", "env", "X=1", cmake, "-E", "env", "GTEST_FILTER=A.Two", t}, {"env", "-u", "GTEST_FILTER", "GTEST_FILTER=B.*", t}, {"env", "GTEST_FILTER=B.*", "env", "-u", "GTEST_FILTER", t},
#ifdef __linux__
             {"env", "-C", "s", "GTEST_FILTER=B.*", t}, {"env", "timeout", "9", t, "--gtest_filter=B.*"}, {"env", "-C", "s", "../t", "--gtest_filter=B.*"}, {"sh", "-c", "GTEST_FILTER=B.* env --chdir=s ../t"},
#endif
             {cmake, "-E", "chdir", "s", t, "--gtest_filter=B.*"},
             {"sh", "-c", t + f + "A.One"}, {"sh", "-c", "cd s && '" + t + "'" + f + "\"A.*\" > log 2>&1; cat log"}, {"sh", "-c", t + f + "A.One && " + t + f + "B.One"}, {"sh", "-c", "GTEST_FILTER=A.Two " + t},
             {"sh", "-c", "GTEST_FILTER=A.Two env GTEST_FILTER=A.One " + t + " | cat"}, {"sh", "-c", "(" + t + f + "A.Two)\ntrue"}, {"sh", "-c", t + "\\\n " + f + "A.\\One"}, {"sh", "-c", "\"$0\" \"$@\"", t, "--gtest_filter=A.One"},
             {"sh", "-c", t + " 2>/dev/null </dev/null" + f + "A.One"}, {"sh", "-c", "echo x=1 '" + t + "x'; " + t}, {"sh", "-c", "exec " + t + f + "'B.O'\"ne\""},
             {"env", "X=1", "./t", "--gtest_filter=A.One"}, {"sh", "-c", "./t --gtest_filter=A.One"}, {"sh", "-c", "cd s; cd .. && s/../t --gtest_filter=A.One"}, {cmake, "-E", "chdir", "s", "../t", "--gtest_filter=B.*"},
             {"sh", "-c", "if ! GTEST_FILTER=A.One " + t + "; then false; fi"}, {"sh", "-c", ": " + std::string(5000, 'x') + "; " + t + f + "A.One"}}) {
        std::string text = "add_test(x";
        for (const auto& a : command) text += " [==[" + a + "]==]";
        dir.write("b/CTestTestfile.cmake", text + ")\n");
        EXPECT_EQ(record(), 0);
        EXPECT_EQ(recordedAsRunning(), ranByCTest()) << ::testing::PrintToString(command);
    }
    // What is in a variable is not known.
    dir.write("b/CTestTestfile.cmake", "add_test(x sh -c [==[F=A.One; " + t + f + "$F]==])\n");
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(recordedAsRunning().size(), 3u);
}
#endif

TEST_P(OneGenerator, AResetVariableHasItsFirstValue) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <cstdio>\nTEST(A, One) { std::puts(\"RAN A.One\"); }\nTEST(A, Two) { std::puts(\"RAN A.Two\"); }\n"));
    ASSERT_TRUE(configure() && make());
    for (const std::string start : {"", "ENVIRONMENT GTEST_FILTER=A.Two "}) {
        recorded("t", {}, start + "ENVIRONMENT_MODIFICATION \"GTEST_FILTER=set:A.One;GTEST_FILTER=reset:\"");
        EXPECT_EQ(recordedAsRunning(), ranByCTest()) << start;
    }
}

// Its own main() does not pass the arguments on.
TEST_P(OneGenerator, AProgramThatCannotListIsStartedOnce) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t Catch2::Catch2)\nadd_test(NAME t COMMAND t)\n", "Catch2 3 REQUIRED");
    write("t.cpp", "#include <catch2/catch_session.hpp>\n#include <catch2/catch_test_macros.hpp>\n#include <fstream>\nTEST_CASE(\"one\") { std::ofstream(\"ran\", std::ios::app) << \"x\"; }\nint main() { return Catch::Session().run(); }\n");
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(readFile(dir.path() / "b/ran"), "x");
    EXPECT_NE(said.find("it ran its tests instead of listing them"), said.npos) << said;
    EXPECT_EQ(report(), 2);
}
#endif

// ctest empties it even when it only lists.
TEST_P(OneGenerator, LeavesTheLogOfTheLastTestRunAlone) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    EXPECT_FALSE(fs::exists(dir.path() / "b/Testing"));
    dir.write("b/Testing/Temporary/LastTest.log", "what failed\n");
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(readFile(dir.path() / "b/Testing/Temporary/LastTest.log"), "what failed\n");
    // A call that was killed left it under the other name, with or without the log of a list in its place.
    const fs::path log = dir.path() / "b/Testing/Temporary/LastTest.log", aside = log.string() + ".rsneverran";
    for (const std::string& now : {"", "Start testing: now\nEnd testing: now\n"}) {
        fs::rename(log, aside);
        if (!now.empty()) writeFile(log, now);
        ASSERT_EQ(record(), 0);
        EXPECT_EQ(readFile(log), "what failed\n");
        EXPECT_FALSE(fs::exists(aside));
    }
    // Since then the tests ran again.
    writeFile(aside, "old\n");
    writeFile(log, "1/1 Testing: t\n");
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(readFile(log), "1/1 Testing: t\n");
}

TEST_P(OneGenerator, ATimeoutIsANumberOfSeconds) {
    for (const std::string t : {"5m", "", "0", "-1", "9999999999", " 5"}) {
        const auto r = run({RSNR_PROGRAM, "record", "--build", "no", "-o", "r.json", "--timeout", t}, dir.path(), std::chrono::seconds(60), {}, true);
        EXPECT_NE(r.out.find("--timeout needs"), r.out.npos) << t << ": " << r.out;
    }
    EXPECT_NE(run({RSNR_PROGRAM, "record", "--build", "no", "-o", "r.json", "--timeout", "5"}, dir.path(), std::chrono::seconds(60), {}, true).out.find("no build directory"), std::string::npos);
}

#ifndef _WIN32
// While a test program runs, and while ctest does.
TEST_P(OneGenerator, AnInterruptLeavesNothingBehind) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <fstream>\n#include <unistd.h>\nTEST(A, One) {}\nint main() { std::ofstream(\"pid\") << getpid() << std::endl; sleep(60); }\n"));
    ASSERT_TRUE(configure() && make());
    const std::string pid = (dir.path() / "b/pid").string(), log = "1/1 Testing: t\n";
    fs::create_directory(dir.path() / "tmp");
    dir.write("b/Testing/Temporary/LastTest.log", log);
    const std::string list = readFile(dir.path() / "b/CTestTestfile.cmake");
    for (const std::string signal : {"TERM", "HUP", "in ctest"}) {
        const bool inCTest = signal == "in ctest";
        if (inCTest) dir.write("b/CTestTestfile.cmake", "file(WRITE \"" + pid + "\" 0)\nexecute_process(COMMAND sleep 60)\n" + list);
        fs::remove(pid);
        const auto r = run({"sh", "-c", "TMPDIR=$PWD/tmp \"$0\" record --build b -o r.json & while [ ! -s \"$1\" ]; do sleep 0.1; done; kill -$2 $!; wait $!; echo code $?; sleep 0.5; p=$(cat \"$1\"); "
                                        "[ $p = 0 ] || ps -o stat= -p $p | grep -v Z; [ $p = 0 ] || kill -9 $p 2> /dev/null; ls tmp", RSNR_PROGRAM, pid, inCTest ? "TERM" : signal},
                           dir.path(), std::chrono::seconds(30));
        EXPECT_FALSE(r.timedOut) << signal;
        EXPECT_EQ(r.out, signal == "HUP" ? "code 129\n" : "code 143\n") << signal;
        EXPECT_FALSE(fs::exists(dir.path() / "r.json"));
        EXPECT_EQ(readFile(dir.path() / "b/Testing/Temporary/LastTest.log"), log) << signal;
        EXPECT_FALSE(fs::exists(dir.path() / "b/Testing/Temporary/LastTest.log.rsneverran")) << signal;
        EXPECT_FALSE(fs::exists(dir.path() / "b/Testing/Temporary/LastTest.log.tmp")) << signal;
    }
}

TEST_P(OneGenerator, WhatATestProgramStartsEndsWithIt) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    for (const std::string output : {"close(1); close(2); ", ""}) {
        write("t.cpp", gtest("#include <fstream>\n#include <unistd.h>\nTEST(A, One) {}\nstruct S { S() { if (const auto p = fork()) { std::ofstream(\"pid\") << p << std::endl; } else { " + output + "sleep(60); _exit(0); } } } s;\n"));
        ASSERT_TRUE(configure() && make());
        const auto before = std::chrono::steady_clock::now();
        ASSERT_EQ(record(), 0);
        EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(30));
        const auto r = run({"sh", "-c", "sleep 0.2; ps -o stat= -p $(cat b/pid) | grep -v Z; true"}, dir.path());
        EXPECT_EQ(r.out, "");
        EXPECT_EQ(report(), 0) << text;
    }
}

TEST_P(OneGenerator, AClosedStandardOutputDoesNotEndUpInTheRecord) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, One) {}\n"));
    ASSERT_TRUE(configure() && make());
    run({"sh", "-c", "exec \"$0\" record --build b -o b.json <&- >&- 2>&-", RSNR_PROGRAM}, dir.path());
    EXPECT_EQ(report(), 0) << text;
}
#else
TEST_P(OneGenerator, AnInterruptLeavesNothingBehind) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <chrono>\n#include <fstream>\n#include <thread>\nTEST(A, One) {}\nint main() { { std::ofstream(\"started\") << 1; } std::this_thread::sleep_for(std::chrono::seconds(60)); }\n"));
    ASSERT_TRUE(configure() && make());
    const fs::path tmp = dir.path() / "tmp", started = dir.path() / "b/started";
    fs::create_directory(tmp);
    const std::string before = std::getenv("TMP") ? std::getenv("TMP") : "";
    _putenv_s("TMP", tmp.string().c_str());
    // run() gives a program a console of its own, which no event from here reaches.
    std::string line = "\"" RSNR_PROGRAM "\" record --build b -o r.json";
    STARTUPINFOA si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, dir.path().string().c_str(), &si, &pi);
    _putenv_s("TMP", before.c_str());
    ASSERT_TRUE(ok);
    for (int i = 0; i < 300 && !fs::exists(started); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(fs::exists(started));
    EXPECT_FALSE(fs::is_empty(tmp));
    const BOOL sent = GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pi.dwProcessId);
    const DWORD waited = WaitForSingleObject(pi.hProcess, sent ? 20000 : 0);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    if (waited != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!sent) GTEST_SKIP() << "there is no console here";
    EXPECT_EQ(waited, WAIT_OBJECT_0);
    EXPECT_EQ(code, 0xC000013A);
    EXPECT_TRUE(fs::is_empty(tmp));
    EXPECT_FALSE(fs::exists(dir.path() / "r.json"));
}
#endif

// A list of Boost.Test in which a suite is inside itself, and one with many ways through the dependencies.
TEST_P(OneGenerator, OddListsOfBoostTestEnd) {
    cmakeLists("add_executable(t t.cpp)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", R"(#include <cstdio>
#include <cstdlib>
#define BOOST_AUTO_TEST_CASE(n) void n()
BOOST_AUTO_TEST_CASE(one) {}
int main() {
  std::puts("digraph G {");
  auto unit = [](int i) { std::printf("tu%d[shape=box,color=green,label=\"%s%d|t.cpp(4)\"];\n", i, i == 3 ? "one" : "u", i); };
  if (std::getenv("LOOP")) {
    for (int i = 1; i < 4; ++i) unit(i);
    std::puts("tu1 -> tu2;\ntu2 -> tu1;\ntu2 -> tu3;");
  } else {
    unit(1);
    for (int i = 2; i < 80; ++i) { unit(i); std::printf("tu1 -> tu%d;\n", i); }
    for (int i = 2; i < 78; ++i) for (int k = 1; k < 3; ++k) std::printf("tu%d -> tu%d[color=red,style=dotted,constraint=false];\n", i, i + k);
  }
  std::puts("}");
})");
    ASSERT_TRUE(configure() && make());
    for (const std::string& env : {std::string("LOOP=1"), std::string("A=1")}) {
        dir.write("b/CTestTestfile.cmake", "add_test(x \"" + built("t") + "\")\nset_tests_properties(x PROPERTIES ENVIRONMENT \"" + env + "\")\n");
#ifdef _WIN32
        const auto r = run({RSNR_PROGRAM, "record", "--build", "b", "-o", "r.json"}, dir.path(), std::chrono::seconds(20), {}, true);
#else
        const auto r = run({"sh", "-c", "ulimit -v 4000000; exec \"$0\" record --build b -o r.json", RSNR_PROGRAM}, dir.path(), std::chrono::seconds(20), {}, true);
#endif
        EXPECT_FALSE(r.timedOut) << env;
        EXPECT_EQ(r.code, 0) << env << r.out;
    }
}

// Programs that answer like Catch2 2.9.2, which does not understand a backslash, and like doctest.
TEST_P(OneGenerator, AFilterWithoutAnAnswerChangesNothingElse) {
    cmakeLists("include_directories(.)\nforeach(n doctest catch)\n  add_library(${n}_lib STATIC ${n}_lost.cpp)\n  add_executable(${n} ${n}.cpp)\n  target_link_libraries(${n} ${n}_lib)\n"
               "  add_test(NAME ${n} COMMAND ${n})\nendforeach()\n");
    const std::string fake = "namespace doctest { struct skip {}; inline const char* operator*(const char* n, skip) { return n; } }\n"
                             "#define TEST_CASE(n, ...) static const char* name() { return n; } static const char* kept = name(); const char** use = &kept; static void f()\n";
    write("doctest.h", fake);
    write("catch2/catch_test_macros.hpp", fake);
    const std::string begin = "#include <cstdio>\n#include <cstdlib>\n#include <string>\nint main(int n, char** arg) {\n  std::string all;\n  for (int i = 1; i < n; ++i) all += arg[i];\n"
                              "  const bool star = all.find('*') != all.npos;\n  if (star && std::getenv(\"SILENT\")) return 0;\n";
    write("doctest_lost.cpp", "#include \"doctest.h\"\nTEST_CASE(\"doctest lost\") {}\n");
    write("catch_lost.cpp", "#include <catch2/catch_test_macros.hpp>\nTEST_CASE(\"catch lost\") {}\n");
    write("doctest.cpp", "#include \"doctest.h\"\nTEST_CASE(\"one\") {}\nnamespace a { TEST_CASE(\"doctest off\" * doctest::skip()) {} }\n" + begin +
                         "  std::puts(\"<doctest binary=\\\"list-test-cases\\\">\\n<TestCase name=\\\"one\\\" filename=\\\"doctest.cpp\\\" line=\\\"2\\\"/>\");\n"
                         "  if (all.find(\"no-skip\") != all.npos) std::puts(\"<TestCase name=\\\"doctest off\\\" filename=\\\"doctest.cpp\\\" line=\\\"3\\\"/>\");\n  std::puts(\"</doctest>\");\n}\n");
    write("catch.cpp", "#include <catch2/catch_test_macros.hpp>\nTEST_CASE(\"one\") {}\nnamespace a { TEST_CASE(\"v one\") {} }\nnamespace b { TEST_CASE(\"catch off\", \"[.]\") {} }\n" + begin +
                       "  auto test = [](const char* name, int line) { std::printf(\"<TestCase><Name>%s</Name><File>catch.cpp</File><Line>%d</Line></TestCase>\\n\", name, line); };\n"
                       "  std::puts(\"<MatchingTests>\");\n  if (all.find(\"[.]\") != all.npos) test(\"catch off\", 4);\n  else if (all.find('\\\\') == all.npos) {\n    test(\"one\", 2);\n    if (!star) test(\"v one\", 3);\n  }\n"
                       "  std::puts(\"</MatchingTests>\");\n}\n");
    ASSERT_TRUE(configure() && make());
    for (const std::string f : {"doctest", "catch"}) {
        const Names on = f == "doctest" ? Names{"one"} : Names{"one", "v one"};
        EXPECT_EQ(recorded(f, {}), on);
        EXPECT_EQ(recorded(f, {f == "doctest" ? "-tc=o*" : "o*"}, "ENVIRONMENT SILENT=1"), on);
        EXPECT_NE(said.find("could not be resolved; all its tests are counted as started"), said.npos) << said;
        EXPECT_EQ(said.find("selects no test"), said.npos) << said;
        EXPECT_EQ(report(), 1);
        EXPECT_EQ(causes[f + " off"], "switched-off") << text;
        EXPECT_EQ(causes[f + " lost"], "not-linked") << text;
    }
    // One answer to "o*" does not mean that it understands a backslash.
    EXPECT_EQ(recordedAll("catch", {{"o*"}, {"v\\ one"}}), Names{"one"});
    EXPECT_NE(said.find("CTest starts it with v\\ one, which selects no test"), said.npos) << said;
}

TEST_P(OneGenerator, GoogleTestFiltersMeanWhatItDoesWithThem) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <cstdio>\nTEST(A, One) { std::puts(\"RAN A.One\"); }\nTEST(A, Two) { std::puts(\"RAN A.Two\"); }\nTEST(B, One) { std::puts(\"RAN B.One\"); }\n"
                         "TEST(B, DISABLED_Off) { std::puts(\"RAN B.DISABLED_Off\"); }\n"));
    ASSERT_TRUE(configure() && make());
    for (const auto& args : std::vector<std::vector<std::string>>{
             {}, {"--gtest_filter=A.One"}, {"--gtest_filter=*.One-B.*"}, {"--gtest_filter=A.*:B.One"}, {"--gtest_filter=-A.?wo"}, {"--gtest_filter=A.One", "--gtest_filter=A.Two"},
             {"--gtest_also_run_disabled_tests"}, {"--gtest_filter=B.*", "--gtest_also_run_disabled_tests"}, {"--gtest_filter=B.DISABLED_Off"},
             {"--gtest_list_tests"}, {"--gtest_list_tests", "--gtest_filter=A.*"}, {"--help"}, {"--gtest_filter="}, {"--gtest_filter=No.Such"}, {"--gtest_filter=A.One", "--gtest_filter="}, {"--gtest_filter=:"}, {"--gtest_filter=A.One-"},
             {"--gtest_filter=A.*-A.One-A.Two"}, {"--gtest_filter=B.*", "--gtest_also_run_disabled_tests=1"}, {"--gtest_also_run_disabled_tests=0"}, {"--gtest_also_run_disabled_tests=false"}, {"--gtest_also_run_disabled_tests=no"},
             {"--gtest_list_tests=0"}, {"--gtest_list_tests=1"}, {"-h"}, {"-?"}, {"/?"}, {"--gtest_help"}, {"--gtest_brief=1"}, {"--gtest_shuffle"}, {"--no-such-option"}, {"A.One"},
             {"--gtest_filter", "A.One"}, {"--gtest_fitler=A.One"}, {"-gtest_filter=A.One"}, {"--gtest_color=no"}, {"--gtest_color", "no"}, {"--gtest_print_time=0"}, {"--gtest_output"}, {"/gtest_filter=A.One"}, {"--gtest-filter=A.One"}, {"-gtest-filter=A.One"}, {"/gtest-color=no"}, {"--gtest_filter=A.\\One"}, {"--gtest_repeat=0"}, {"--gtest_repeat=2"}})
        compare(args);
    for (const Environment& env : std::vector<Environment>{
             {{"GTEST_FILTER", "A.One"}}, {{"GTEST_ALSO_RUN_DISABLED_TESTS", "1"}}, {{"GTEST_ALSO_RUN_DISABLED_TESTS", "0"}}, {{"GTEST_TOTAL_SHARDS", "2"}, {"GTEST_SHARD_INDEX", "0"}},
             {{"GTEST_TOTAL_SHARDS", "2"}, {"GTEST_SHARD_INDEX", "1"}}, {{"GTEST_TOTAL_SHARDS", "1"}, {"GTEST_SHARD_INDEX", "0"}}, {{"GTEST_TOTAL_SHARDS", "9"}, {"GTEST_SHARD_INDEX", "8"}}, {{"GTEST_SHARD_INDEX", "1"}, {"GTEST_TOTAL_SHARDS", "2"}}, {{"GTEST_TOTAL_SHARDS", "2"}}, {{"GTEST_SHARD_INDEX", "0"}}, {{"GTEST_TOTAL_SHARDS", "2"}, {"GTEST_SHARD_INDEX", "2"}}, {{"GTEST_TOTAL_SHARDS", "1"}, {"GTEST_SHARD_INDEX", "1"}},
             {{"GTEST_LIST_TESTS", "1"}}, {{"GTEST_REPEAT", "0"}}, {{"TESTBRIDGE_TEST_ONLY", "A.One"}}, {{"GTEST_FILTER", "A.Two"}, {"TESTBRIDGE_TEST_ONLY", "A.One"}}}) {
        for (const auto& args : std::vector<std::vector<std::string>>{{}, {"--gtest_filter=*.One"}, {"--gtest_filter=A.Two"}, {"--gtest_also_run_disabled_tests"}, {"--gtest_also_run_disabled_tests=0"}})
            compare(args, env);
    }
    // A file with options. What GoogleTest does not know in there makes it show its help.
    const std::string file = (dir.path() / "flags").string();
    for (const std::string text : {"--gtest_filter=A.One\n", "--gtest_filter=A.One", "\n--gtest_filter=*.One\n\n--gtest_also_run_disabled_tests\n", "A.One\n", "--gtest_fitler=A.One\n", "--gtest_list_tests\n", ""}) {
        writeFile(file, text);
        compare({"--gtest_flagfile=" + file});
        compare({"--gtest_flagfile=" + file, "--gtest_filter=B.*"});
        compare({"--gtest_filter=B.*", "--gtest_flagfile=" + file});
    }
#ifndef _WIN32  // it aborts, and Visual C++ asks somebody about that
    compare({"--gtest_flagfile=" + file + ".none"});
    compare({"--gtest_flagfile="});
#endif
    // Notes, with at most five filters.
    const std::string note = "note: " + inNotes("t") + ": CTest starts it with ", none = "--gtest_filter=No.";
    auto notes = [&](const std::vector<std::vector<std::string>>& entries, const std::string& properties = "") {
        recordedAll("t", entries, properties);
        const auto at = said.find("note:");
        return at == said.npos ? "" : said.substr(at);
    };
    const std::string why = ", which selects no test, and GoogleTest calls that a pass";
    EXPECT_EQ(notes({{none + "1:No.2"}}), note + none + "1:No.2" + why + "\n");  // nothing about a ":" in a name
    EXPECT_EQ(notes({{none + "1"}}), note + none + "1" + why + "\n");
    EXPECT_EQ(notes({{none + "1"}, {none + "2"}}), note + none + "1" + why + ". The same goes for " + none + "2\n");
    EXPECT_EQ(notes({{none + "1"}, {none + "2"}, {none + "3"}}), note + none + "1" + why + ". The same goes for " + none + "2 and " + none + "3\n");
    EXPECT_EQ(notes({{none + "1"}, {none + "2"}, {none + "3"}, {none + "4"}, {none + "5"}}), note + none + "1" + why + ". The same goes for " + none + "2, " + none + "3, " + none + "4 and " + none + "5\n");
    EXPECT_EQ(notes({{none + "1"}, {none + "2"}, {none + "3"}, {none + "4"}, {none + "5"}, {none + "6"}, {none + "7"}}),
              note + none + "1" + why + ". The same goes for " + none + "2, " + none + "3, " + none + "4, " + none + "5 and 2 more\n");
    EXPECT_EQ(notes({{none + std::string(82, 'x')}}), note + none + std::string(82, 'x') + why + "\n");
    EXPECT_EQ(notes({{none + std::string(83, 'x')}}), note + none + std::string(82, 'x') + "..." + why + "\n");
    EXPECT_EQ(notes({{none + std::string(81, 'x') + "\xC3\xA9"}}), note + none + std::string(81, 'x') + "..." + why + "\n");  // not half a letter
    EXPECT_EQ(notes({{none + "1", "--gtest_fail_if_no_test_selected"}}).find("selects no test"), std::string::npos) << said;
    EXPECT_EQ(notes({{none + "1"}, {"--gtest_fitler=x"}}, "DISABLED TRUE"), "");
    recorded("t", {"--gtest_color=no", "--gtest_filter", "A.One"});
    EXPECT_EQ(report(), 1);
    EXPECT_NE(text.find("CTest starts it with --gtest_filter, which its GoogleTest does not understand. It shows its help, runs no test and calls that a pass"), text.npos) << text;
    for (const std::string empty : {"ENVIRONMENT GTEST_FILTER=", "ENVIRONMENT_MODIFICATION GTEST_FILTER=set:"}) {
        const Names v = recorded("t", {}, empty);
        EXPECT_EQ(v, ranByCTest()) << empty;
    }
    EXPECT_EQ(recorded("t", {}, "ENVIRONMENT GTEST_FILTER=A.One"), Names{"A.One"});
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"A.Two", "not-in-ctest"}, {"B.One", "not-in-ctest"}, {"B.DISABLED_Off", "switched-off"}})) << text;
    EXPECT_EQ(recorded("t", {}, "DISABLED TRUE"), Names{});
}

TEST_P(OneGenerator, WhatCTestCannotReadIsNamed) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    ASSERT_TRUE(configure() && make());
    dir.write("b/CTestTestfile.cmake", "add_test([==[a]==]b]==] t)\n");  // catch_discover_tests() writes this for the name a]==]b
    const auto r = run({RSNR_PROGRAM, "record", "--build", "b", "--job", "b", "-o", "b.json"}, dir.path(), std::chrono::seconds(60), {}, true);
    EXPECT_EQ(r.code, 2);
    EXPECT_NE(r.out.find("CTestTestfile.cmake:1"), r.out.npos) << r.out;
    EXPECT_NE(r.out.find("not separated"), r.out.npos) << r.out;
}

// The name of a type in a suite may be any text, and GoogleTest takes ":" and "-" in it for a filter.
TEST_P(OneGenerator, DiscoveredGoogleTestsWithOddNamesAreCompared) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\ngtest_discover_tests(t)\n");
    const std::vector<std::pair<std::string, std::string>> suites{
        {"Plain", "int"}, {"Space", "unsigned int"}, {"Colon", "std::string"}, {"Minus", "big-endian"}, {"Semicolon", "a; b"}, {"Comma", "a, b"}, {"Bracket", "int[2]"}, {"Both", "[a;b]"},
        {"Quote", "a \\\"b\\\""}, {"Star", "int*"}, {"Dollar", "${x}"}, {"Hash", "a#b"}, {"Backslash", "a\\\\b"}};
    std::string code = "#include <cstdio>\n";
    // One type of this suite runs, so the test counts as started. The other one is in the note.
    code += "struct SomeNames { template <class T> static std::string GetName(int i) { return i ? \"a::b\" : \"b\"; } };\ntemplate <class T> class Some : public testing::Test {};\n"
            "using Two = testing::Types<int, char>;\nTYPED_TEST_SUITE(Some, Two, SomeNames);\nTYPED_TEST(Some, X) { std::puts(\"RAN Some.X\"); }\n";
    for (const auto& [suite, name] : suites)
        code += "struct " + suite + "Name { template <class T> static std::string GetName(int) { return \"" + name + "\"; } };\ntemplate <class T> class " + suite + " : public testing::Test {};\n"
                "TYPED_TEST_SUITE(" + suite + ", testing::Types<int>, " + suite + "Name);\nTYPED_TEST(" + suite + ", X) { std::puts(\"RAN " + suite + ".X\"); }\n";
    write("t.cpp", gtest(code));
    ASSERT_TRUE(configure() && make());
    const Names ran = ranByCTest();
    EXPECT_EQ(ran.count("Plain.X"), 1u);
    EXPECT_EQ(ran.count("Colon.X"), 0u);
    EXPECT_EQ(recordedAsRunning(), ran);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes["Colon.X"], "not-in-ctest");
    EXPECT_NE(text.find("--gtest_filter=Some/a::b.X, which selects no test, and GoogleTest calls that a pass. It reads"), text.npos) << text;
    EXPECT_NE(text.find("The same goes for --gtest_filter=Colon/std::string.X"), text.npos) << text;
    EXPECT_NE(text.find("--gtest_filter=Minus/big-endian.X"), text.npos) << text;
}

TEST_P(OneGenerator, TestsOnOneLineAreToldApart) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("#include <cstdio>\nTEST(A, One) { std::puts(\"RAN A.One\"); } TEST(A, Two) { std::puts(\"RAN A.Two\"); }\n"
                         "class P : public testing::TestWithParam<int> {}; TEST_P(P, One) { std::puts(\"RAN P.One\"); } TEST_P(P, Two) { std::puts(\"RAN P.Two\"); }\n"
                         "INSTANTIATE_TEST_SUITE_P(I, P, testing::Values(1, 2));\n"));
    ASSERT_TRUE(configure() && make());
    for (const std::string filter : {"A.One", "A.Two", "*/P.One/*", "I/P.Two/0", "*"}) EXPECT_EQ(recorded("t", {"--gtest_filter=" + filter}), ran("t", {"--gtest_filter=" + filter})) << filter;
    recorded("t", {"--gtest_filter=A.Two"});
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"A.One", "not-in-ctest"}, {"P.One", "not-in-ctest"}, {"P.Two", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 1);
}

// gtest_add_tests() searches the sources for tests with a regular expression and misses some.
TEST_P(OneGenerator, GoogleTestsAddedFromTheSourcesAreCompared) {
    cmakeLists("add_executable(t t.cpp last.cpp in_header.h)\ntarget_link_libraries(t GTest::gtest_main)\ngtest_add_tests(TARGET t SOURCES t.cpp last.cpp)\n");
    write("in_header.h", gtest("TEST(Header, One) { std::puts(\"RAN Header.One\"); }\n"));
    write("last.cpp", gtest("#include <cstdio>\n#include \"in_header.h\"\nTEST(Last, Line) { std::puts(\"RAN Last.Line\"); }"));  // no line end
    write("t.cpp", gtest(R"~(#include <cstdio>
class F : public testing::Test {};
class P : public testing::TestWithParam<int> {};
class NoPrefix : public testing::TestWithParam<int> {};
class DISABLED_P : public testing::TestWithParam<int> {};
template <class T> class Typed : public testing::Test {};
template <class T> class Later : public testing::Test {};
template <class T> class DISABLED_Typed : public testing::Test {};
using Types = testing::Types<int, char>;
TYPED_TEST_SUITE(Typed, Types);
TYPED_TEST_SUITE(DISABLED_Typed, Types);
TYPED_TEST_SUITE_P(Later);

TEST(Plain, One) { std::puts("RAN Plain.One"); }
TEST  ( Spaced , One ) { std::puts("RAN Spaced.One"); }
TEST(Lines,
     One) { std::puts("RAN Lines.One"); }
TEST(
    Lines, Two
) { std::puts("RAN Lines.Two"); }
TEST
(Lines, Three) { std::puts("RAN Lines.Three"); }
TEST(	Tab,	One) { std::puts("RAN Tab.One"); }
TEST(Same, One) { std::puts("RAN Same.One"); } TEST(Same, Two) { std::puts("RAN Same.Two"); }
TEST(Commented, /* why */ One) { std::puts("RAN Commented.One"); }
// TEST(Commented, Out) {}
TEST(Plain, DISABLED_Off) { std::puts("RAN Plain.DISABLED_Off"); }
TEST(DISABLED_Suite, Off) { std::puts("RAN DISABLED_Suite.Off"); }
TEST_F(F, One) { std::puts("RAN F.One"); }
GTEST_TEST(G, One) { std::puts("RAN G.One"); }
TEST_P(P, One) { std::puts("RAN P.One"); }
TEST_P(P, DISABLED_Off) { std::puts("RAN P.DISABLED_Off"); }
INSTANTIATE_TEST_SUITE_P(With, P, testing::Values(1, 2));
TEST_P(NoPrefix, One) { std::puts("RAN NoPrefix.One"); }
INSTANTIATE_TEST_SUITE_P(, NoPrefix, testing::Values(1, 2));
TEST_P(DISABLED_P, Off) { std::puts("RAN DISABLED_P.Off"); }
INSTANTIATE_TEST_SUITE_P(With, DISABLED_P, testing::Values(1));
TYPED_TEST(Typed, One) { std::puts("RAN Typed.One"); }
TYPED_TEST(DISABLED_Typed, Off) { std::puts("RAN DISABLED_Typed.Off"); }
TYPED_TEST_P(Later, One) { std::puts("RAN Later.One"); }
REGISTER_TYPED_TEST_SUITE_P(Later, One);
INSTANTIATE_TYPED_TEST_SUITE_P(With, Later, Types);
#define MAKE(name) TEST(Macro, name) { std::puts("RAN Macro." #name); }
MAKE(One)
const char* text = "TEST(Text, One)";
)~"));
    ASSERT_TRUE(configure() && make());
    const Names ran = ranByCTest();
    EXPECT_EQ(ran.count("Plain.One"), 1u);
    EXPECT_EQ(recordedAsRunning(), ran);
    EXPECT_EQ(report(), 1);
    for (const std::string lost : {"Commented.One", "NoPrefix.One", "Header.One"}) EXPECT_EQ(causes[lost], "not-in-ctest") << lost << text;
    EXPECT_NE(text.find(inNotes("t") + " has tests that CTest does not start and that are not counted here, probably because a macro or RegisterTest() makes them: Macro.One at t.cpp:45\n"), text.npos) << text;
}

TEST_P(OneGenerator, TestsFromMacrosAreNamedIfNothingStartsThem) {
    cmakeLists("foreach(t few full twice again)\n  add_executable(${t} ${t}.cpp)\n  target_link_libraries(${t} GTest::gtest_main)\nendforeach()\ntarget_sources(again PRIVATE twice.cpp)\n"
               "add_test(NAME few COMMAND few --gtest_filter=Few.A)\nadd_test(NAME full COMMAND full)\nadd_test(NAME twice COMMAND twice --gtest_filter=None.*)\nadd_test(NAME again COMMAND again)\n");
    write("make.h", gtest("#define MAKE(suite, name) TEST(suite, name) {}\n#define MAKE_P(suite, name) TEST_P(suite, name) {}\n"));
    write("few.cpp", "#include \"make.h\"\nMAKE(Few, A)\nMAKE(Few, B)\nMAKE(Few, C)\nMAKE(Few, DISABLED_D)\nclass P : public testing::TestWithParam<int> {};\nMAKE_P(P, E)\n"
                     "INSTANTIATE_TEST_SUITE_P(I, P, testing::Values(1, 2));\nclass Never : public testing::TestWithParam<int> {};\nMAKE_P(Never, F)\nTEST(Few, Plain) {}\n");
    write("full.cpp", "#include \"make.h\"\nMAKE(Full, A)\nTEST(Full, Plain) {}\n");
    write("twice.cpp", "#include \"make.h\"\nMAKE(Twice, A)\nTEST(Twice, Plain) {}\n");
    write("again.cpp", "#include \"make.h\"\nMAKE(Again, A)\nTEST(Again, Plain) {}\n");
    ASSERT_TRUE(configure() && make());
    ASSERT_EQ(record(), 0);
    const std::string about = " has tests that CTest does not start and that are not counted here, probably because a macro or RegisterTest() makes them: ";
    EXPECT_NE(said.find(inNotes("few") + about + "Few.B at few.cpp:3, Few.C at few.cpp:4, P.E at few.cpp:7\n"), said.npos) << said;
    for (const std::string t : {"full", "twice", "again"}) EXPECT_EQ(said.find(inNotes(t) + about), said.npos) << said;
    write("few.cpp", "#include \"make.h\"\nMAKE(Few, A)\nMAKE(Few, B)\nMAKE(Few, C)\nMAKE(Few, D)\nMAKE(Few, E)\nMAKE(Few, F)\nMAKE(Few, G)\nTEST(Few, Plain) {}\n");
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_NE(said.find("Few.E at few.cpp:6, Few.F at few.cpp:7 and 1 more\n"), said.npos) << said;
    dir.write("b/CTestTestfile.cmake", "");  // that CTest has no tests at all is said once
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(said.find(about), said.npos) << said;
}

#ifdef RSNR_HAVE_CATCH2
TEST_P(OneGenerator, Catch2TestsOnOneLineAreToldApart) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t Catch2::Catch2WithMain)\nadd_test(NAME t COMMAND t)\n", "Catch2 3 REQUIRED");
    write("t.cpp", "#include <catch2/catch_template_test_macros.hpp>\n#include <catch2/catch_test_macros.hpp>\n#include <cstdio>\nTEST_CASE(\"one\") { std::puts(\"RAN one\"); } TEST_CASE(\"two\") { std::puts(\"RAN two\"); } "
                   "TEMPLATE_TEST_CASE(\"three\", \"\", int, char) { std::puts(\"RAN three\"); }\n");
    ASSERT_TRUE(configure() && make());
    for (const std::string spec : {"one", "two", "three - int", "t*", "*"}) EXPECT_EQ(recorded("t", {spec}), ran("t", {spec})) << spec;
    // One of the names is made by a macro.
    write("t.cpp", "#include <catch2/catch_test_macros.hpp>\n#define N \"x\"\nTEST_CASE(\"one\") {} TEST_CASE(\"two \" N) {}\n");
    ASSERT_TRUE(make());
    EXPECT_EQ(recorded("t", {"one"}), Names{"one"});
    EXPECT_EQ(recorded("t", {"two x"}).count("one"), 0u);
    EXPECT_EQ(recorded("t", {"two x"}).size(), 1u);
}

TEST_P(OneGenerator, DiscoveredCatch2TestsWithOddNamesAreCompared) {
    cmakeLists("include(Catch)\nadd_executable(t t.cpp)\ntarget_link_libraries(t Catch2::Catch2WithMain)\ncatch_discover_tests(t)\n", "Catch2 3 REQUIRED");
    write("t.cpp", "#include <catch2/catch_test_macros.hpp>\n" + printing({"plain", "a, b", "a; b", "v[0]", "v[0;1]", "[x] first", "say \\\"x\\\"", "\\\"quoted\\\"", "back\\\\slash", "a\\\\, b",
                                                                            "star*", "a#b", "$x", "${HOME}", "it's", "p(q)", "x < y & z", "in [0, 1)", "after it"}));
    ASSERT_TRUE(configure() && make());
    const Names ran = ranByCTest();
    EXPECT_EQ(ran.count("plain"), 1u);
    EXPECT_EQ(recordedAsRunning(), ran);
    // Catch2 3.4 to 3.7 lose the names after an unpaired bracket too, and give them all to one CTest entry.
    if (!ran.count("after it")) {
        EXPECT_EQ(report(), 1);
        EXPECT_NE(text.find("CMake took several names for one"), text.npos) << text;
    }
}

TEST_P(OneGenerator, Catch2SpecsMeanWhatItDoesWithThem) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t Catch2::Catch2WithMain)\nadd_test(NAME t COMMAND t)\n", "Catch2 3 REQUIRED");
    write("t.cpp", "#include <catch2/catch_test_macros.hpp>\n#include <cstdio>\nTEST_CASE(\"a one\", \"[x]\") { std::puts(\"RAN a one\"); }\nTEST_CASE(\"a two\", \"[y]\") { std::puts(\"RAN a two\"); }\n"
                   "TEST_CASE(\"b, c\", \"[x]\") { std::puts(\"RAN b, c\"); }\nTEST_CASE(\"hidden\", \"[.][x]\") { std::puts(\"RAN hidden\"); }\n"
                   "TEST_CASE(\"v[0]\") { std::puts(\"RAN v[0]\"); }\nTEST_CASE(\"\\\"q\\\"\") { std::puts(\"RAN \\\"q\\\"\"); }\nTEST_CASE(\"~n\") { std::puts(\"RAN ~n\"); }\n"
                   "TEST_CASE(\"a*\") { std::puts(\"RAN a*\"); }\nTEST_CASE(\"b\\\\s\") { std::puts(\"RAN b\\\\s\"); }\n"
                   "TEST_CASE(\"exclude:a one\") { std::puts(\"RAN exclude:a one\"); }\n");
    ASSERT_TRUE(configure() && make());
    for (const auto& args : std::vector<std::vector<std::string>>{
             {}, {"a one"}, {"a*"}, {"[x]"}, {"~[x]"}, {"[x],[y]"}, {"b\\, c"}, {"b, c"}, {"v\\[0\\]"}, {"v[0]"}, {"\"q\""}, {"~n"}, {"exclude:a one"}, {"b\\\\s"}, {"b\\s"}, {"A ONE"}, {"hidden"}, {"[.]"}, {"a one", "--durations", "yes"}, {"-r", "compact", "a two"}, {"-s", "[y]"}, {"-c", "a one"},
             {"--order", "decl", "--shard-count", "2", "--shard-index", "0"}, {"--order=lex", "--shard-count", "2", "--shard-index", "1", "[x]"}, {"--shard-count=2", "--order=decl", "a one"},
             {"--shard-count", "2", "--shard-index", "1", "a one", "--order", "decl"}, {"--order", "rand", "--rng-seed", "7", "--shard-count", "2"},
             {"--list-tests"}, {"--list-tags", "[x]"}, {"--help"}, {"-h"}, {"-?"}, {"no such test"}, {"-#", "[#t]"}, {"--filenames-as-tags", "[#t]"}, {"--filenames-as-tags", "[#u]"},
             {"a one", "a two"}, {"a one", "[y]"}, {"a one\\"}, {"a\\ one"},
             {"-sr", "compact"}, {"-sr", "compact", "a one"}, {"-bax", "3"}, {"-r:compact", "[y]"}, {"--order:lex", "a two"}, {"--shard-count:2", "--order:lex"}, {"-sh", "a one"}})
        compare(args);
    // Options with a value, which is no test spec. Not every version has all of them.
    int known = 0;
    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
             {"-o", "o.txt"}, {"--out", "o.txt"}, {"--reporter", "compact"}, {"-n", "a two"}, {"--name", "a two"}, {"-x", "3"}, {"--abortx", "3"}, {"-w", "NoAssertions"}, {"--warn", "NoAssertions"},
             {"-d", "yes"}, {"-D", "1"}, {"--min-duration", "1"}, {"--section", "a two"}, {"-v", "high"}, {"--verbosity", "high"}, {"--colour-mode", "none"}, {"--use-colour", "no"},
             {"--wait-for-keypress", "never"}, {"--benchmark-samples", "2"}, {"--benchmark-resamples", "2"}, {"--benchmark-confidence-interval", "0.5"}, {"--benchmark-warmup-time", "1"},
             {"-g", "0"}, {"--generator-index", "0"}, {"-p", "c:x"}, {"--path-filter", "c:x"}, {"--premature-exit-guard-file", "guard"}})
        if (!ran("t", {option, value, "a one"}).empty()) {
            compare({option, value, "a one"});
            ++known;
        }
    EXPECT_GE(known, 18);
    dir.write("names.txt", "a one\nb\\, c\n");
    const std::string names = (dir.path() / "names.txt").generic_string();
    compare({"-f", names});
    compare({"--input-file", names});
    compare({"--input-file=" + names});
    compare({"-f", names, "a two"});
    compare({"~a two", "-f", names, "~[.]"});  // the order decides
    compare({"~a*", "-f", names});
    for (const auto& order : std::vector<std::vector<std::string>>{{}, {"--order", "rand"}, {"--order=rand"}, {"--order", "random"}}) {
        std::vector<std::string> args{"--shard-count", "2"};
        args.insert(args.end(), order.begin(), order.end());
        EXPECT_EQ(recorded("t", args).size(), 9u) << "which half is a matter of chance";
    }
    recorded("t", {"--shard-count", "20", "--shard-index", "19", "--order", "decl"});
    EXPECT_EQ(said.find("note:"), said.npos) << said;
    recorded("t", {"no such test"});
    EXPECT_NE(said.find("note: " + inNotes("t") + ": CTest starts it with no such test, which selects no test\n"), said.npos) << said;
}
#endif

#ifdef RSNR_HAVE_DOCTEST
TEST_P(OneGenerator, DoctestsOnOneLineAreToldApart) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t doctest::doctest)\nadd_test(NAME t COMMAND t)\n", "doctest REQUIRED");
    write("t.cpp", "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n#include <cstdio>\nTEST_CASE(\"one\") { std::puts(\"RAN one\"); } TEST_CASE(\"two\") { std::puts(\"RAN two\"); } "
                   "TEST_CASE_TEMPLATE(\"three\", T, int, char) { std::puts(\"RAN three\"); }\n");
    ASSERT_TRUE(configure() && make());
    for (const std::string name : {"one", "two", "three*", "t*", "*"}) EXPECT_EQ(recorded("t", {"-tc=" + name}), ran("t", {"-tc=" + name})) << name;
}

TEST_P(OneGenerator, DoctestFiltersMeanWhatItDoesWithThem) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t doctest::doctest)\nadd_test(NAME t COMMAND t)\n", "doctest REQUIRED");
    write("t.cpp", "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n#include <cstdio>\nTEST_CASE(\"a one\") { std::puts(\"RAN a one\"); }\n"
                   "TEST_CASE(\"a two\") { std::puts(\"RAN a two\"); }\nTEST_CASE(\"b, c\") { std::puts(\"RAN b, c\"); }\nTEST_CASE(\"off\" * doctest::skip()) { std::puts(\"RAN off\"); }\n"
                   "SCENARIO(\"story\") { std::puts(\"RAN Scenario: story\"); }\nTEST_SUITE(\"s\") {\nTEST_CASE(\"in s\") { std::puts(\"RAN in s\"); }\n}\n");
    ASSERT_TRUE(configure() && make());
    for (const auto& args : std::vector<std::vector<std::string>>{
             {}, {"-tc=a one"}, {"--test-case=A ONE"}, {"--dt-test-case=a one", "--success"}, {"-dt-tc=a one"}, {"--test-case=a*"}, {"-tc=a ?ne"}, {"-tc=a one,a two"}, {"-tc=a one,off"},
             {"-tc=b\\, c"}, {"-tc=b, c"}, {"-tc=  Scenario: story"}, {"-tc=Scenario: story"}, {"-tc=off"}, {"-tc=off", "-ns"}, {"-ns"}, {"-ns=false"}, {"-tc="}, {"-tc"}, {"tc=a one"}, {"a one"},
             {"-tce=a*"}, {"-tc=a*", "-tce=*two"}, {"-tc=a one", "-tc=a two"}, {"-ts=s"}, {"-tse=s"}, {"-sf=*none*"}, {"-tc=A ONE", "-cs"}, {"-tc=no such test"},
             {"-f=2"}, {"--first=2", "--last=3"}, {"-l=1"}, {"-f=3", "-l=2"}, {"-l=0"}, {"-tc=a*", "-f=2"}, {"-ob=name", "-l=2"}, {"-f=9"},
             {"-c"}, {"--count"}, {"-nr"}, {"--no-run=0", "-nr"}, {"-nr=0", "--no-run"}, {"-nr=0", "--no-run=1"}, {"-nr=1", "--no-run=0"}, {"-nr=x"}, {"--no-run=true"}, {"-nr=false"}, {"-v"}, {"--dt-version"}, {"-h"}, {"--help"}, {"-?"}, {"-ltc"}, {"--dt-list-test-suites"}, {"-lr"}, {"-e"}, {"-s", "-d"},
             {"--test-case-exclude=a*"}, {"-sf=*t.cpp"}, {"--source-file=*none*"}, {"-sfe=*t.cpp"}, {"--source-file-exclude=*t.cpp"}, {"--test-suite=s"}, {"--test-suite-exclude=s"}, {"-tc=A ONE", "--case-sensitive"},
             {"--no-skip"}, {"--order-by=name", "-l=2"}, {"-ob=rand", "-rs=3", "-l=2"}, {"--order-by=rand", "--rand-seed=5", "-f=4"}, {"--list-test-cases"}, {"-lts"}, {"--list-reporters"},
             {"-nr=0"}, {"-nr=off"}, {"-nr=no"}, {"-nr=1"}, {"-nr=yes"}, {"-tc=a one\\"}, {"-tc=a\\ one"}, {"-tc=b\\, c,a one"}, {"-tc=,"}, {"-tc=b\\, d"},
             {"-ts=s", "-tc=a one"}, {"-tce=a*", "-tc=a one"}, {"-ns", "-tc=off"}, {"--dt-list-reporters"}, {"-list-reporters"}, {"-list-test-cases"}, {"--dt-list-test-cases"},
             {"-ltc=1"}, {"--list-test-cases=0", "-tc=a one"}, {"-lts=1"}, {"--list-tests"}})
        compare(args);
    recorded("t", {"-tc=no such test"});
    EXPECT_EQ(report(), 1);
    EXPECT_NE(text.find("-tc=no such test, which selects no test"), text.npos) << text;
    EXPECT_EQ(said.find("CMake"), said.npos) << said;
    recorded("t", {"-tc=x;y"});
    EXPECT_EQ(said.find("CMake"), said.npos) << said;
    recordedAll("t", {{"-tc=in [0, 1);x"}, {"-tc=no such test"}});
    EXPECT_NE(said.find("CMake took several names for one"), said.npos) << said;
    EXPECT_EQ(recorded("t", {"-tc=no such test"}, "DISABLED TRUE"), Names{});
    EXPECT_EQ(said.find("note:"), said.npos) << said;
    EXPECT_EQ(recorded("t", {"-tc=a one"}, "DISABLED TRUE"), Names{});
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes["a one"], "switched-off");
    EXPECT_EQ(causes["a two"], "not-in-ctest");
}

TEST_P(OneGenerator, DoctestOptionsMayMeanSomethingElse) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t doctest::doctest)\nadd_test(NAME t COMMAND t)\n", "doctest REQUIRED");
    write("t.cpp", "#define DOCTEST_CONFIG_IMPLEMENT\n#include <doctest/doctest.h>\n#include <cstdio>\n#include <cstring>\nTEST_CASE(\"one\") { std::puts(\"RAN one\"); }\n"
                   "int main(int n, char** arg) {\n  int left = 1;\n  for (int i = 1; i < n; ++i) if (std::strcmp(arg[i], \"-v\")) arg[left++] = arg[i];  // -v is its own\n"
                   "  return doctest::Context(left, arg).run();\n}\n");
    ASSERT_TRUE(configure() && make());
    for (const std::string option : {"-v", "-h", "--version"}) compare({option});
}

TEST_P(OneGenerator, TwoFrameworksInOneProgramHaveTheirOwnFilters) {
    cmakeLists("find_package(doctest REQUIRED)\nadd_executable(t t.cpp d.cpp)\ntarget_link_libraries(t GTest::gtest doctest::doctest)\nadd_test(NAME t COMMAND t)\n");
    write("d.cpp", "#define DOCTEST_CONFIG_IMPLEMENT\n#include <doctest/doctest.h>\n#include <cstdio>\nTEST_CASE(\"one\") { std::puts(\"RAN one\"); }\nTEST_CASE(\"two\") { std::puts(\"RAN two\"); }\n"
                   "int doctests(int n, char** arg) { return doctest::Context(n, arg).run(); }\n");
    write("t.cpp", gtest("#include <cstdio>\nTEST(A, One) { std::puts(\"RAN A.One\"); }\nTEST(A, Two) { std::puts(\"RAN A.Two\"); }\nint doctests(int, char**);\n"
                         "int main(int n, char** arg) {\n  testing::InitGoogleTest(&n, arg);\n  const int bad = RUN_ALL_TESTS();\n  return doctests(n, arg) + bad;\n}\n"));
    ASSERT_TRUE(configure() && make());
    for (const auto& args : std::vector<std::vector<std::string>>{{}, {"--gtest_filter=A.One"}, {"-tc=one"}, {"--gtest_filter=A.One", "-tc=two"}, {"--gtest_filter=No.Such"}, {"-tc=none"}}) {
        const Names really = ran("t", args);
        EXPECT_EQ(recorded("t", args), really) << ::testing::PrintToString(args);
    }
}

TEST_P(OneGenerator, DiscoveredDoctestsWithOddNamesAreCompared) {
    cmakeLists("include(doctest)\nadd_executable(t t.cpp)\ntarget_link_libraries(t doctest::doctest)\ndoctest_discover_tests(t)\n", "doctest REQUIRED");
    write("t.cpp", "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n" + printing({"plain", "a, b", "a; b", "v[0]", "v[0;1]", "[x] first", "say \\\"x\\\"", "\\\"quoted\\\"",
                                                                                                       "back\\\\slash", "a\\\\, b", "star*", "a#b", "$x", "${HOME}", "it's", "p(q)", "x < y & z"}));
    ASSERT_TRUE(configure() && make());
    const Names ran = ranByCTest();
    EXPECT_EQ(ran.count("plain"), 1u);
    EXPECT_EQ(ran.count("a; b"), 0u);
    EXPECT_EQ(recordedAsRunning(), ran);
    EXPECT_NE(said.find("CMake cut the name of a test at a semicolon"), said.npos) << said;
    EXPECT_EQ(said.find("CMake took several names"), said.npos) << said;
}

TEST_P(Project, Doctest) {
    cmakeLists(R"(
include(doctest)
add_library(lib STATIC lost.cpp)
target_link_libraries(lib doctest::doctest)
add_executable(t t.cpp)
target_link_libraries(t lib doctest::doctest)
doctest_discover_tests(t)
add_executable(some some.cpp)
target_link_libraries(some doctest::doctest)
add_test(NAME some COMMAND some --test-case=quick*,both "-tce=quick but not*")
add_library(product STATIC product.cpp)
target_link_libraries(product doctest::doctest)
target_compile_definitions(product PRIVATE DOCTEST_CONFIG_DISABLE)
add_executable(app app.cpp)
target_link_libraries(app product)
)", "doctest REQUIRED");
    const std::string inc = "#include <doctest/doctest.h>\n", main = "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n" + inc;
    write("t.cpp", main + "TEST_CASE(\"plain, with a comma\") {}\nTEST_CASE(\"later\" * doctest::description(\"a, b\") * doctest::skip()) {}\nSCENARIO(\"story\") {}\n"
                          "TEST_CASE_TEMPLATE(\"typed\", T, int, char) {}\nTEST_SUITE(\"s\") {\nTEST_CASE(\"in a suite\" * doctest::timeout(9)) {}\n}\n"
                          "TEST_CASE_TEMPLATE_DEFINE(\"defined\", T, defined_id) {}\nTEST_CASE_TEMPLATE_INVOKE(defined_id, int);\n"
                          "TEST_CASE_TEMPLATE_DEFINE(\"never\", T, never_id) {}\nTEST_CASE(\"cut; here\") {}\n#if 0\nTEST_CASE(\"guarded\") {}\n#endif\n");
    write("lost.cpp", inc + "TEST_CASE(\"lost by the linker\") {}\nSCENARIO(\"lost story\") {}\nTEST_CASE_TEMPLATE(\"lost type\", T, int) {}\n");
    write("some.cpp", main + "TEST_CASE(\"quick\") {}\nTEST_CASE(\"quick but not started\") {}\nTEST_CASE(\"both\") {}\nTEST_CASE(\"slow\") {}\n");
    write("product.cpp", inc + "int product() { return 1; }\nTEST_CASE(\"inside the product\") {}\n");
    write("app.cpp", "#include <cstdio>\nint product();\nint main() { std::fclose(std::fopen(\"started\", \"w\")); return product(); }\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"later", "switched-off"}, {"guarded", "compiled-out"}, {"lost by the linker", "not-linked"}, {"Scenario: lost story", "not-linked"},
                              {"lost type", "not-linked"}, {"quick but not started", "not-in-ctest"}, {"slow", "not-in-ctest"}, {"inside the product", "compiled-out"},
                              {"never", "compiled-out"}, {"cut; here", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 7);
    EXPECT_NE(text.find("CMake cut the name of a test at a semicolon"), text.npos) << text;
    EXPECT_FALSE(fs::exists(dir.path() / "b" / program("started"))) << "a program without test cases was run";
}
#endif

TEST_P(Project, NamesOutsideAsciiAreRead) {
#ifdef _MSC_VER
    if (!visualStudio()) GTEST_SKIP() << "nmake cannot link such a program, and Ninja wants to compile the files again every time";
#endif
    const std::string sub = "gr\xC3\xB6\xC3\x9F" "e";  // größe
    cmakeLists("add_subdirectory(" + sub + ")\n");
    write(sub + "/CMakeLists.txt", "if(MSVC)\n  add_compile_options(/utf-8)\nendif()\nadd_executable(t \xC3\xA7" "ay.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write(sub + "/\xC3\xA7" "ay.cpp", gtest("#include \"\xC3\xA9.h\"\nTEST(Name, Turkish) {}\n"));
    write(sub + "/\xC3\xA9.h", "TEST(Name, French) {}\n");
    write(sub + "/\xE6\xB8\xAC.cpp", gtest("TEST(Name, Nowhere) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"Name.Nowhere", "no-build-file"}})) << text;
    EXPECT_EQ(seen, 2) << text;
}

TEST_P(Project, ABuildThatNeverChecksCMakeCanBeRecorded) {
    cmakeLists("set(CMAKE_SUPPRESS_REGENERATION ON)\nset_property(GLOBAL PROPERTY USE_FOLDERS ON)\nadd_executable(t t.cpp)\ntarget_link_libraries(t GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    write("n.cpp", gtest("TEST(A, Nowhere) {}\n"));
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"A.Nowhere", "no-build-file"}})) << text;
    write("t.cpp", gtest("TEST(A, C) {}\n"));
    EXPECT_EQ(record(), 2) << "the source changed";
}

TEST_P(Project, TheTargetThatStartsTheTestsIsNamed) {
    cmakeLists(R"(
add_executable(t t.cpp)
target_link_libraries(t GTest::gtest_main)
add_custom_target(check COMMAND ${CMAKE_COMMAND} -E env "A=b c" $<TARGET_FILE:t> --gtest_brief=1)
add_subdirectory(sub)
)");
    write("t.cpp", gtest("TEST(A, B) {}\n"));
    write("sub/CMakeLists.txt", R"(
add_executable(after after.cpp)
target_link_libraries(after GTest::gtest_main)
add_custom_command(TARGET after POST_BUILD COMMAND after)
add_executable(never never.cpp)
target_link_libraries(never GTest::gtest_main)
add_custom_command(TARGET never POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:never> copy)
)");
    write("sub/after.cpp", gtest("TEST(After, B) {}\n"));
    write("sub/never.cpp", gtest("TEST(Never, B) {}\n"));
    const std::string exe = visualStudio() || std::string(RSNR_PROGRAM).find(".exe") != std::string::npos ? ".exe" : "";
    auto says = [&](const std::string& s) { return text.find(s) != text.npos; };
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 2) << "CTest lists nothing";
    EXPECT_TRUE(says("the build step \"check\" starts " + program("t") + exe + "; if CI runs that, record with --direct t" + exe)) << text;
    EXPECT_TRUE(says("the build step \"after\" starts sub/" + program("after") + exe)) << text;
    EXPECT_TRUE(says("if CI starts sub/" + program("never") + exe + " itself, record with --direct never" + exe)) << text;
    ASSERT_EQ(record("b", {"--direct", "t", "--direct", "after", "--direct", "never"}), 0);
    EXPECT_EQ(report(), 0) << text;

    write("CMakeLists.txt", readFile(dir.path() / "src/CMakeLists.txt") + "add_test(NAME never COMMAND never)\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"A.B", "not-in-ctest"}, {"After.B", "not-in-ctest"}}));
    EXPECT_TRUE(says("does not start for this test; the build step \"check\" starts")) << text;
}

#ifdef RSNR_VISUAL_STUDIO
// What only this generator does.
class OnlyVisualStudio : public Project {
protected:
    void SetUp() override {
        write("t.cpp", gtest("#include \"h.h\"\nTEST(A, Runs) {}\n#if 0\nTEST(A, Never) {}\n#endif\n"));
        write("h.h", "TEST(A, InTheHeader) {}\n");
        write("lost.cpp", gtest("TEST(A, Lost) {}\n"));
        cmakeLists("add_library(lib STATIC lost.cpp)\ntarget_link_libraries(lib GTest::gtest)\nadd_executable(t t.cpp)\ntarget_link_libraries(t lib GTest::gtest_main)\nadd_test(NAME t COMMAND t)\n");
    }
    void check(const std::vector<std::string>& options) {
        ASSERT_TRUE(configure("b", options));
        ASSERT_TRUE(make());
        ASSERT_EQ(record(), 0);
        EXPECT_EQ(report(), 1);
        EXPECT_EQ(causes, (Causes{{"A.Never", "compiled-out"}, {"A.Lost", "not-linked"}})) << text;
        EXPECT_EQ(seen, 2) << text;
        write("h.h", "TEST(A, Another) {}\n");
        EXPECT_EQ(record(), 2) << "the header changed";
    }
};
INSTANTIATE_TEST_SUITE_P(With, OnlyVisualStudio, ::testing::Values(RSNR_VISUAL_STUDIO));

TEST_P(OnlyVisualStudio, ClangIsAnotherToolset) { check({"-T", "ClangCL"}); }
TEST_P(OnlyVisualStudio, OneConfigurationWithAnotherName) { check({"-DCMAKE_CONFIGURATION_TYPES=Debug;Check Release", "-DCMAKE_CXX_FLAGS_CHECK RELEASE=/O2", "-DCMAKE_EXE_LINKER_FLAGS_CHECK RELEASE="}); }
TEST_P(OnlyVisualStudio, ModulesAreObjectsToo) {
    cmakeLists(R"(
set(CMAKE_CXX_STANDARD 20)
add_library(lib STATIC lost.cpp)
target_link_libraries(lib GTest::gtest)
target_sources(lib PUBLIC FILE_SET CXX_MODULES FILES one.ixx two.cppm)
add_executable(t t.cpp)
target_link_libraries(t lib GTest::gtest_main)
add_test(NAME t COMMAND t)
)");
    write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.28)\n" + readFile(dir.path() / "src/CMakeLists.txt").substr(37));
    write("one.ixx", "export module one;\nexport int one() { return 1; }\n");
    write("two.cppm", "export module two;\nimport one;\nexport int two() { return one() + 1; }\n");
    write("t.cpp", gtest("#include \"h.h\"\nimport two;\nTEST(A, Runs) { EXPECT_EQ(two(), 2); }\n#if 0\nTEST(A, Never) {}\n#endif\n"));
    check({});
}
#endif

#ifdef RSNR_HAVE_BOOST
TEST_P(OneGenerator, BoostFiltersMeanWhatItDoesWithThem) {
    cmakeLists("add_executable(t t.cpp)\ntarget_link_libraries(t Boost::headers)\nadd_test(NAME t COMMAND t)\n", "Boost REQUIRED");
    write("t.cpp", R"(#define BOOST_TEST_MODULE t
#include <boost/test/included/unit_test.hpp>
#include <cstdio>
namespace ut = boost::unit_test;
#define RAN(n) std::puts("RAN " n)
BOOST_AUTO_TEST_CASE(top) { RAN("top"); } BOOST_AUTO_TEST_CASE(top2) { RAN("top2"); }
BOOST_AUTO_TEST_CASE(off, *ut::disabled()) { RAN("off"); }
BOOST_AUTO_TEST_SUITE(s)
BOOST_AUTO_TEST_CASE(one) { RAN("s/one"); }
BOOST_AUTO_TEST_CASE(two) { RAN("s/two"); }
BOOST_AUTO_TEST_CASE(off, *ut::disabled()) { RAN("s/off"); }
BOOST_AUTO_TEST_SUITE(in)
BOOST_AUTO_TEST_CASE(one) { RAN("s/in/one"); }
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE(d, *ut::disabled())
BOOST_AUTO_TEST_CASE(one) { RAN("d/one"); }
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE(after, *ut::depends_on("top"))
BOOST_AUTO_TEST_CASE(one) { RAN("after/one"); }
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE(never, *ut::depends_on("off"))
BOOST_AUTO_TEST_CASE(one) { RAN("never/one"); }
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_CASE(waits, *ut::depends_on("off")) { RAN("waits"); }
BOOST_AUTO_TEST_CASE(waits_too, *ut::depends_on("waits")) { RAN("waits_too"); }
BOOST_AUTO_TEST_CASE(last, *ut::depends_on("after")) { RAN("last"); }
BOOST_AUTO_TEST_SUITE(z)
BOOST_AUTO_TEST_CASE(one, *ut::depends_on("s/one")) { RAN("z/one"); }
BOOST_AUTO_TEST_SUITE_END()
)");
    ASSERT_TRUE(configure() && make());
    for (const auto& args : std::vector<std::vector<std::string>>{
             {}, {"-t", "top"}, {"--run_test=top"}, {"--run_t=top"}, {"--ru=s"}, {"-t", "s"}, {"-t", "s/one"}, {"-t", "/top"}, {"-t", "s//one"}, {"-t", "s/"}, {"-t", "s/in"}, {"-t", "in"},
             {"-t", "s/one/x"}, {"-t", "top*"}, {"-t", "*op"}, {"-t", "*o*"}, {"-t", "t*p"}, {"-t", "*/one"}, {"-t", "s/*"}, {"-t", "top,top2"}, {"-t", "s/one,in"}, {"-t", "top,s/one"},
             {"-t", "top:s/one"}, {"-t", "top:"}, {"-t", "top", "-t", "t*p"}, {"-t", "top", "--run_test=s"}, {"-t", "off"}, {"-t", "d"}, {"-t", "s/off"}, {"-t", "waits"}, {"-t", "waits_too"},
             {"-t", "after"}, {"-t", "after/one"}, {"-t", "last"}, {"-t", "*"}, {"-t", "s*"}, {"-t", "s,z"}, {"-t", "z", "-t", "s"}, {"-t", "s", "-t", "z"}, {"-t", "z"}, {"-t", "/"}, {"-t", "//"}, {"-t", "*/*"}, {"-t", "*,"}, {"-t", "**"}, {"-t", "**/*"}, {"--", "-t", "top"}, {"-t", "top", "--", "s"}, {"--log_level=error", "-t", "top"},
             {"--list_content"}, {"--list_content=DOT", "-t", "top"}, {"--list_labels"}, {"--help"}, {"--help=run_test"}, {"--version"}, {"-?"}, {"--build_info"},
             {"--he"}, {"--v"}, {"--ver", "-t", "top"}, {"--list_l"}, {"--list_c=HRF"}, {"--list_labels=no"}, {"--list_l=0", "-t", "top"}, {"--", "--help"}})
        compare(args);
    const Environment env{{"BOOST_TEST_RUN_FILTERS", "top"}};
    EXPECT_EQ(recorded("t", {}, "ENVIRONMENT BOOST_TEST_RUN_FILTERS=top"), ran("t", {}, env));
    EXPECT_EQ(recorded("t", {"-t", "s/one"}, "ENVIRONMENT BOOST_TEST_RUN_FILTERS=top"), ran("t", {"-t", "s/one"}, env));
    for (const std::string f : {"!top", "+top", "@none"}) {
        EXPECT_EQ(recorded("t", {"-t", f}), recorded("t", {})) << f;
        recorded("t", {"-t", f});
        report();
        EXPECT_NE(text.find("could not be resolved"), text.npos) << text;
    }
    EXPECT_EQ(recorded("t", {"-t", "top"}, "DISABLED TRUE"), Names{});
}

TEST_P(OneGenerator, BoostTest) {
    cmakeLists(R"(
add_library(lib STATIC lost.cpp)
target_link_libraries(lib Boost::headers)
add_executable(t t.cpp)
target_link_libraries(t lib)
add_test(NAME t COMMAND t --log_level=all)
add_executable(some some.cpp)
target_link_libraries(some Boost::headers)
add_test(NAME a COMMAND some --run_test=a/quick*)
add_test(NAME b COMMAND some -t b)
)", "Boost REQUIRED");
    const std::string main = "#include <boost/test/included/unit_test.hpp>\n#include <boost/test/data/test_case.hpp>\n#include <boost/mpl/list.hpp>\n";
    write("t.cpp", "#define BOOST_TEST_MODULE all\n" + main + R"(namespace ut = boost::unit_test;
BOOST_AUTO_TEST_CASE(top) {}
BOOST_AUTO_TEST_SUITE(outer)
BOOST_AUTO_TEST_SUITE(inner, *ut::label("x"))
BOOST_AUTO_TEST_CASE(one, *ut::label("fast")) {}
BOOST_AUTO_TEST_CASE(off, *ut::disabled()) {}
#if 0
BOOST_AUTO_TEST_CASE(guarded) {}
#endif
struct F {};
BOOST_FIXTURE_TEST_CASE(fixed, F) {}
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()
typedef boost::mpl::list<int, char> Types;
BOOST_AUTO_TEST_CASE_TEMPLATE(typed, T, Types) {}
BOOST_DATA_TEST_CASE(data, ut::data::xrange(2)) { (void)sample; }
)");
    write("lost.cpp", "#include <boost/test/unit_test.hpp>\n#include <boost/test/data/test_case.hpp>\nBOOST_AUTO_TEST_SUITE(s)\nBOOST_AUTO_TEST_CASE(lost) {}\nBOOST_AUTO_TEST_SUITE_END()\n"
                      "BOOST_DATA_TEST_CASE(lost_data, boost::unit_test::data::xrange(2)) { (void)sample; }\n");
    write("some.cpp", "#define BOOST_TEST_MODULE some\n" + main + "BOOST_AUTO_TEST_SUITE(a)\nBOOST_AUTO_TEST_CASE(quick_one) {}\nBOOST_AUTO_TEST_CASE(slow) {}\nBOOST_AUTO_TEST_SUITE_END()\n"
                      "BOOST_AUTO_TEST_SUITE(b)\nBOOST_AUTO_TEST_CASE(slow) {}\nBOOST_AUTO_TEST_SUITE_END()\n");
    ASSERT_TRUE(configure());
    ASSERT_TRUE(make());
    ASSERT_EQ(record(), 0);
    EXPECT_EQ(report(), 1);
    EXPECT_EQ(causes, (Causes{{"outer/inner/off", "switched-off"}, {"outer/inner/guarded", "compiled-out"}, {"s/lost", "not-linked"}, {"lost_data", "not-linked"}, {"a/slow", "not-in-ctest"}})) << text;
    EXPECT_EQ(seen, 7);
}
#endif

// The project files and logs as CMake 4.5 and Visual Studio 2026 write them, cut down. This runs on every system.
class VisualStudioFiles : public ::testing::Test {
protected:
    void SetUp() override {
        root = fs::canonical(dir.path()).generic_string();
        dir.write("b/CMakeFiles/TargetDirectories.txt", root + "/b/CMakeFiles/ALL_BUILD.dir\n" + root + "/b/CMakeFiles/t.dir\n" + root + "/b/CMakeFiles/sh.dir\n" + root + "/b/CMakeFiles/ob.dir\n" +
                                                            root + "/b/sub/CMakeFiles/st.dir\n" + root + "/b/CMakeFiles/off.dir\n" + root + "/b/CMakeFiles/RUN_TESTS.dir\n");
        for (const std::string source : {"CMakeLists.txt", "t.cpp", "x/t.cpp", "h.h", "sh.cpp", "ob.cpp", "in & out.cpp", "c.c", "u.cpp", "off.cpp", "release.cpp"}) dir.write("s/" + source, "");
        dir.write("b/unity_0_cxx.cxx", "");
        dir.write("b/ZERO_CHECK.vcxproj", "");
        const std::string s = root + "/s/";
        project("ALL_BUILD", "Utility", "", "", "<ProjectReference Include=\"" + root + "/b/t.vcxproj\">\n</ProjectReference>\n");
        project("t", "Application", ".exe", "Debug\\sh.lib;/WHOLEARCHIVE:$(Configuration)\\st.lib;kernel32.lib;%(AdditionalDependencies)",
                "<ClCompile Include=\"" + s + "t.cpp\" />\n<ClCompile Include=\"" + s + "x/t.cpp\">\n<ObjectFileName>$(IntDir)x/t.cpp.obj</ObjectFileName>\n</ClCompile>\n"
                "<Object Include=\"" + root + "/b/ob.dir/$(Configuration)/ob.obj\" />\n"
                "<ClCompile Include=\"" + s + "release.cpp\">\n<ExcludedFromBuild Condition=\"'$(Configuration)|$(Platform)'=='Debug|x64'\">true</ExcludedFromBuild>\n</ClCompile>\n"
                "<ProjectReference Include=\"" + root + "/b/sh.vcxproj\" />\n<ProjectReference Include=\"" + root + "/b/ob.vcxproj\" />\n<ProjectReference Include=\"" + root + "/b/sub/st.vcxproj\" />\n");
        project("sh", "DynamicLibrary", ".dll", "kernel32.lib", "<ClCompile Include=\"" + s + "sh.cpp\" />\n");
        project("ob", "StaticLibrary", ".lib", "", "<ClCompile Include=\"" + s + "ob.cpp\" />\n", "ob.dir\\Debug\\");
        project("sub/st", "StaticLibrary", ".lib", "", "<ClCompile Include=\"" + s + "in &amp; %6Fut.cpp\" />\n<ClCompile Include=\"" + s + "c.c\" />\n"
                "<ClCompile Include=\"" + root + "/b/unity_0_cxx.cxx\" IncludeInUnityFile=\"false\" CustomUnityFile=\"true\">\n</ClCompile>\n"
                "<ClCompile Include=\"" + s + "u.cpp\" IncludeInUnityFile=\"true\" CustomUnityFile=\"true\">\n</ClCompile>\n");
        project("off", "Application", ".exe", "", "<ClCompile Include=\"" + s + "off.cpp\" />\n");
        dir.write("b/CMakeFiles/generate.stamp.list", root + "/b/CMakeFiles/generate.stamp\n");
        dir.write("b/CMakeFiles/generate.stamp.depend", "# CMake generation dependency list for this directory.\n" + s + "CMakeLists.txt\n");
        dir.write("b/CMakeFiles/generate.stamp", "# CMake generation timestamp file for this directory.\n");
        log("t.dir/Debug/t.tlog", "^" + s + "t.cpp|" + s + "x/t.cpp\n" + s + "h.h\n^" + s + "t.cpp\n//?/" + s + "own.h\n");
        dir.write("s/own.h", "");
        log("sh.dir/Debug/sh.tlog", "^" + s + "sh.cpp\n");
        log("ob.dir/Debug/ob.tlog", "^" + s + "ob.cpp\n");
        log("sub/st.dir/Debug/a_target.7C953F87.tlog", "^" + root + "/b/unity_0_cxx.cxx\n" + s + "u.cpp\n");
        for (const std::string o : {"t.dir/Debug/t.obj", "t.dir/Debug/x/t.cpp.obj", "sh.dir/Debug/sh.obj", "ob.dir/Debug/ob.obj", "sub/st.dir/Debug/in & out.obj", "sub/st.dir/Debug/c.obj", "sub/st.dir/Debug/unity_0_cxx.obj"}) dir.write("b/" + o, "");
        for (const std::string l : {"Debug/sh.lib", "Debug/sh.dll", "Debug/st.lib", "Debug/t.exe"}) dir.write("b/" + l, "");
    }

    // Everything twice, once per configuration.
    void project(const std::string& name, const std::string& type, const std::string& ext, const std::string& needs, const std::string& items, std::string out = "") {
        const std::string own = name.substr(name.rfind('/') + 1);
        std::string text = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Project>\n<ItemGroup Label=\"ProjectConfigurations\">\n";
        for (const std::string c : {"Debug", "Release"}) text += "<ProjectConfiguration Include=\"" + c + "|x64\">\n<Configuration>" + c + "</Configuration>\n</ProjectConfiguration>\n";
        text += "</ItemGroup>\n";
        for (const std::string c : {"Debug", "Release"}) {
            const std::string when = " Condition=\"'$(Configuration)|$(Platform)'=='" + c + "|x64'\"";
            text += "<PropertyGroup" + when + " Label=\"Configuration\">\n<ConfigurationType>" + type + "</ConfigurationType>\n</PropertyGroup>\n<PropertyGroup>\n<OutDir" + when + ">" +
                    (out.empty() ? root + "/b/" + c + "\\" : out) + "</OutDir>\n<IntDir" + when + ">" + own + ".dir\\" + c + "\\</IntDir>\n<TargetName" + when + ">" + own + "</TargetName>\n<TargetExt" + when +
                    ">" + ext + "</TargetExt>\n</PropertyGroup>\n<ItemDefinitionGroup" + when + ">\n<ClCompile>\n<ObjectFileName>$(IntDir)</ObjectFileName>\n</ClCompile>\n<Link>\n<AdditionalDependencies>" + needs +
                    "</AdditionalDependencies>\n<ImportLibrary>" + root + "/b/" + c + "/" + own + ".lib</ImportLibrary>\n</Link>\n</ItemDefinitionGroup>\n";
        }
        dir.write("b/" + name + ".vcxproj", text + "<ItemGroup>\n" + items + "</ItemGroup>\n<ItemGroup />\n</Project>\n");
    }
    void log(const std::string& where, const std::string& text) {
        std::string wide = "\xff\xfe";
        for (char c : text) { wide += c; wide += '\0'; }
        dir.write("b/" + where + (where == "ob.dir/Debug/ob.tlog" ? "/Microsoft.Build.CPPTasks.CL.read.1.tlog" : "/CL.read.1.tlog"), wide);
    }
    std::unique_ptr<BuildSystem> open(const std::string& configuration = "") {
        return openVisualStudio({fs::canonical(dir.path() / "b"), root + "/b", "Visual Studio 18 2026", "", "cmake", configuration});
    }
    void age(const std::string& file, int seconds) { fs::last_write_time(dir.path() / file, fs::last_write_time(dir.path() / file) - std::chrono::seconds(seconds)); }

    TempDir dir;
    std::string root;
};

TEST_F(VisualStudioFiles, GiveTheSameGraphAsTheOthers) {
    using V = std::vector<std::string>;
    const auto build = open();
    EXPECT_EQ(build->configuration(), "Debug");
    const BuildGraph g = build->graph();
    V objects, linked;
    for (const auto& [o, how] : g.objects) if (how.built) objects.push_back(o);
    for (const auto& [l, _] : g.linked) linked.push_back(l);
    EXPECT_EQ(objects, (V{"ob.dir/Debug/ob.obj", "sh.dir/Debug/sh.obj", "sub/st.dir/Debug/in & out.obj", "sub/st.dir/Debug/unity_0_cxx.obj", "t.dir/Debug/t.obj", "t.dir/Debug/x/t.cpp.obj"}));
    EXPECT_FALSE(g.objects.at("off.dir/Debug/off.obj").built);
    EXPECT_EQ(g.objects.size(), objects.size() + 1);
    EXPECT_EQ(linked, (V{"Debug/off.exe", "Debug/sh.dll", "Debug/sh.lib", "Debug/st.lib", "Debug/t.exe"}));
    EXPECT_EQ(g.linked.at("Debug/t.exe").inputs, (V{"t.dir/Debug/t.obj", "t.dir/Debug/x/t.cpp.obj", "ob.dir/Debug/ob.obj", "Debug/sh.lib", "Debug/st.lib", "kernel32.lib"}));
    EXPECT_EQ(g.linked.at("Debug/st.lib").kind, BuildGraph::Kind::StaticLibrary);
    EXPECT_EQ(g.linked.at("Debug/sh.lib").kind, BuildGraph::Kind::SharedLibrary);
    auto names = [](V files) { for (auto& f : files) f = f.substr(f.rfind('/') + 1); return files; };
    EXPECT_EQ(names(g.objects.at("t.dir/Debug/t.obj").reads), (V{"h.h", "own.h"}));
    EXPECT_EQ(names(g.objects.at("t.dir/Debug/x/t.cpp.obj").reads), V{"h.h"});
    EXPECT_EQ(names(g.objects.at("sub/st.dir/Debug/unity_0_cxx.obj").reads), V{"u.cpp"});
    EXPECT_EQ(names(g.cmakeFiles), V{"CMakeLists.txt"});
}

TEST_F(VisualStudioFiles, TellWhetherTheBuildIsFinished) {
    EXPECT_NO_THROW(open()->requireFinished({}));
    EXPECT_THROW(open("Release")->requireFinished({}), CannotCheck);
    EXPECT_THROW(open("Fast"), CannotCheck);
    EXPECT_NO_THROW(open()->requireFinished({"Debug/t.exe"}));
    EXPECT_THROW(open()->requireFinished({"Debug/off.exe"}), CannotCheck) << "not part of ALL_BUILD";
    for (const std::string file : {"b/sub/st.dir/Debug/c.obj", "b/Debug/t.exe", "b/sh.dir/Debug/sh.obj", "b/CMakeFiles/generate.stamp"}) {
        age(file, 100);
        EXPECT_THROW(open()->requireFinished({}), CannotCheck) << file;
        age(file, -100);
        EXPECT_NO_THROW(open()->requireFinished({})) << file;
    }
    fs::remove(dir.path() / "s/own.h");
    EXPECT_THROW(open()->requireFinished({}), CannotCheck) << "a header is gone";
    fs::remove(dir.path() / "b/sh.dir/Debug/sh.tlog/CL.read.1.tlog");
    EXPECT_THROW(open(), CannotCheck) << "nothing says what was read";
}

TEST_F(VisualStudioFiles, WithoutZeroCheckTheInstallScriptsNameTheDirectories) {
    for (const std::string f : {"ZERO_CHECK.vcxproj", "CMakeFiles/generate.stamp.list"}) fs::remove(dir.path() / "b" / f);
    dir.write("b/cmake_install.cmake", "# Install script for directory: " + root + "/s\n");
    dir.write("b/CMakeFiles/cmake.check_cache", "");
    const auto build = open();
    EXPECT_NO_THROW(build->requireFinished({}));
    EXPECT_EQ(build->graph().cmakeFiles, std::vector<std::string>{root + "/s/CMakeLists.txt"});
    age("b/CMakeFiles/cmake.check_cache", 100);
    EXPECT_THROW(open()->requireFinished({}), CannotCheck);
}

#ifdef _WIN32
TEST_F(VisualStudioFiles, AreRefusedWhereNothingIsRecorded) {
    const std::string before = std::getenv("LOCALAPPDATA") ? std::getenv("LOCALAPPDATA") : "";
    _putenv_s("LOCALAPPDATA", root.c_str());
    EXPECT_THROW(open(), CannotCheck);
    _putenv_s("LOCALAPPDATA", before.c_str());
}
#endif

// The same for Makefiles, as CMake 3.16 to 4.5 write them.
class MakefileFiles : public ::testing::Test {
protected:
    void SetUp() override {
        root = fs::canonical(dir.path()).generic_string();
        const std::string s = root + "/s/", b = root + "/b/";
        for (const std::string& f : std::vector<std::string>{"CMakeLists.txt", "t.cpp", odd, "gone.cpp", "c.c", "st.cpp", "q.cpp", "off.cpp", "h.h", "old.h"}) dir.write("s/" + f, "");
        dir.write("b/CMakeFiles/TargetDirectories.txt", b + "CMakeFiles/test.dir\n" + b + "CMakeFiles/t.dir\n" + b + "sub/CMakeFiles/st.dir\n" + b + "CMakeFiles/q.dir\n" + b + "CMakeFiles/off.dir\n\n");
        dir.write("b/CMakeFiles/Makefile2", "# all\n.PHONY : all\n\nall: CMakeFiles/t.dir/all\nall: sub/all\n\t@echo done\nsub/all: sub/CMakeFiles/st.dir/all\n"
                                            "CMakeFiles/t.dir/all: CMakeFiles/q.dir/all\nCMakeFiles/t.dir/all: sub/CMakeFiles/st.dir/all\n");
        dir.write("b/CMakeFiles/Makefile.cmake", "set(CMAKE_DEPENDS_GENERATOR \"Unix Makefiles\")\nset(CMAKE_MAKEFILE_DEPENDS\n  \"CMakeCache.txt\"\n  \"" + s + "CMakeLists.txt\"\n  )\n"
                                                 "set(CMAKE_MAKEFILE_OUTPUTS\n  \"Makefile\"\n  \"CMakeFiles/cmake.check_cache\"\n  )\nset(OTHER\n  \"none\"\n  )\n");
        for (const std::string f : {"CMakeCache.txt", "Makefile", "CMakeFiles/cmake.check_cache"}) dir.write("b/" + f, "");

        target("CMakeFiles/t.dir", files("t.cpp", "t") + files(oddInCMake, "quote") + files("gone.cpp", "gone") + files("c.c", "c") + files("t.cpp", "t") +
                                       "  \"\" \"t\" \"gcc\" \"CMakeFiles/t.dir/link.d\"\n",
               "CMakeFiles/t.dir/t.o: CMakeFiles/t.dir/flags.make\nCMakeFiles/t.dir/t.o: CMakeFiles/t.dir/cmake_pch.hxx.gch\n\t$(CXX) -c t.cpp\n\n"
               "t: CMakeFiles/t.dir/t.o\nt: CMakeFiles/t.dir/build.make\nt: CMakeFiles/t.dir/compiler_depend.ts\nt: sub/lib\\ st.a\nt: libq.so\nt: CMakeFiles/t.dir/link.txt\n"
               "\t@$(CMAKE_COMMAND) -E cmake_echo_color \"Linking CXX executable t\"\n\t$(CMAKE_COMMAND) -E cmake_link_script CMakeFiles/t.dir/link.txt\n\t./t --quick\n"
               "CMakeFiles/CMakeRelink.dir/t: CMakeFiles/t.dir/build.make\n\t@echo \"Linking CXX executable CMakeFiles/CMakeRelink.dir/t\"\n"
               "note: CMakeFiles/t.dir/build.make\n\techo done\n"
               "dev: CMakeFiles/t.dir/build.make\n\t@echo \"Linking CUDA device code dev\"\n\t@echo \" shared executable \"\n");
        dir.write("b/CMakeFiles/t.dir/t.o.d", "CMakeFiles/t.dir/t.o: " + s + "t.cpp \\\n ../s/h.h\n");
        dir.write("b/CMakeFiles/t.dir/quote.o.d", "CMakeFiles/t.dir/quote.o: \\\n " + s + "with\\ " + odd.substr(5) + "\n");
        dir.write("b/CMakeFiles/t.dir/c.o.d", "CMakeFiles/t.dir/c.o: " + s + "c.c\n");
        dir.write("b/CMakeFiles/t.dir/compiler_depend.internal", "# CMAKE generated file\n\nCMakeFiles/t.dir/other.o\n " + s + "none.h\n\n" + b + "CMakeFiles/t.dir/gone.o\n " + s + "gone.cpp\n " + s + "old.h\n");
        dir.write("b/CMakeFiles/t.dir/link.txt", "c++ t.o -o t\n");

        // CMake looked for these headers itself.
        dir.write("b/sub/CMakeFiles/st.dir/DependInfo.cmake", "set(CMAKE_DEPENDS_LANGUAGES\n  \"CXX\"\n  )\nset(CMAKE_DEPENDS_CHECK_CXX\n  \"" + s + "st.cpp\" \"" + b + "sub/CMakeFiles/st.dir/st.o\"\n  )\n");
        dir.write("b/sub/CMakeFiles/st.dir/depend.internal", "# Generated\n\nsub/CMakeFiles/st.dir/st.o\n " + s + "h.h\n " + s + "st.cpp\n");
        dir.write("b/sub/CMakeFiles/st.dir/build.make", "sub/lib\\ st.a: sub/CMakeFiles/st.dir/st.o\nsub/lib\\ st.a: sub/CMakeFiles/st.dir/build.make\n"
                                                         "\t$(CMAKE_COMMAND) -P CMakeFiles/st.dir/cmake_clean_target.cmake\n\t$(CMAKE_COMMAND) -E cmake_link_script CMakeFiles/st.dir/link.txt\n");
        dir.write("b/sub/CMakeFiles/st.dir/flags.make", "");

        target("CMakeFiles/q.dir", files("q.cpp", "q"), "libq.so: CMakeFiles/q.dir/q.o\nlibq.so: CMakeFiles/q.dir/build.make\n\t$(CMAKE_COMMAND) -E cmake_link_script CMakeFiles/q.dir/link.txt\n");
        dir.write("b/CMakeFiles/q.dir/q.o.d", "q.o: " + s + "q.cpp\n");
        dir.write("b/CMakeFiles/q.dir/link.txt", "c++ -fPIC -shared -o libq.so q.o\n");
        target("CMakeFiles/off.dir", files("off.cpp", "off"), "off: CMakeFiles/off.dir/off.o\noff: CMakeFiles/off.dir/build.make\n\t@echo \"Linking CXX executable off\"\n");
        for (const std::string f : {"CMakeFiles/t.dir/cmake_pch.hxx.gch", "CMakeFiles/t.dir/t.o", "CMakeFiles/t.dir/quote.o", "CMakeFiles/t.dir/gone.o", "CMakeFiles/t.dir/c.o", "sub/CMakeFiles/st.dir/st.o",
                                    "CMakeFiles/q.dir/q.o", "libq.so", "sub/lib st.a", "t"}) dir.write("b/" + f, "");
    }

    std::string files(const std::string& source, const std::string& object) {
        const std::string o = "CMakeFiles/" + std::string(source == "q.cpp" ? "q" : source == "off.cpp" ? "off" : "t") + ".dir/" + object + ".o";
        return "  \"" + root + "/s/" + source + "\" \"" + o + "\" \"gcc\" \"" + o + ".d\"\n";
    }
    void target(const std::string& name, const std::string& sources, const std::string& rules) {
        dir.write("b/" + name + "/DependInfo.cmake", "set(CMAKE_DEPENDS_LANGUAGES\n  )\nset(CMAKE_DEPENDS_DEPENDENCY_FILES\n" + sources + "  )\n");
        dir.write("b/" + name + "/build.make", "# CMAKE generated file\n.SUFFIXES:\n" + rules);
        dir.write("b/" + name + "/flags.make", "");
    }
    std::unique_ptr<BuildSystem> open(const std::string& generator = "Unix Makefiles") { return openBuildSystem({fs::canonical(dir.path() / "b"), root + "/b", generator, "", RSNR_CMAKE, ""}); }
    void age(const std::string& file, int seconds) { fs::last_write_time(dir.path() / file, fs::last_write_time(dir.path() / file) - std::chrono::seconds(seconds)); }

#ifdef _WIN32  // no quote in a file name there
    const std::string odd = "with 'quote'.cpp", oddInCMake = odd;
#else
    const std::string odd = "with \"quote\".cpp", oddInCMake = "with \\\"quote\\\".cpp";
#endif
    TempDir dir;
    std::string root;
};

TEST_F(MakefileFiles, GiveTheSameGraphAsTheOthers) {
    using V = std::vector<std::string>;
    const BuildGraph g = open()->graph();
    V objects, linked;
    for (const auto& [o, how] : g.objects) if (how.built) objects.push_back(o);
    for (const auto& [l, _] : g.linked) linked.push_back(l);
    EXPECT_EQ(objects, (V{"CMakeFiles/q.dir/q.o", "CMakeFiles/t.dir/gone.o", "CMakeFiles/t.dir/quote.o", "CMakeFiles/t.dir/t.o", "sub/CMakeFiles/st.dir/st.o"})) << "c.o is in C";
    EXPECT_EQ(g.objects.size(), objects.size() + 1);
    EXPECT_FALSE(g.objects.at("CMakeFiles/off.dir/off.o").built);
    EXPECT_EQ(linked, (V{"libq.so", "off", "sub/lib st.a", "t"}));
    EXPECT_EQ(g.linked.at("t").kind, BuildGraph::Kind::Program);
    EXPECT_EQ(g.linked.at("libq.so").kind, BuildGraph::Kind::SharedLibrary);
    EXPECT_EQ(g.linked.at("sub/lib st.a").kind, BuildGraph::Kind::StaticLibrary);
    EXPECT_EQ(g.linked.at("t").inputs, (V{"CMakeFiles/t.dir/t.o", "CMakeFiles/t.dir/build.make", "sub/lib st.a", "libq.so", "CMakeFiles/t.dir/link.txt"}));
    const std::string s = root + "/s/";
    EXPECT_EQ(g.objects.at("CMakeFiles/t.dir/t.o").inputs, (V{s + "t.cpp", "CMakeFiles/t.dir/flags.make", s + "t.cpp", "CMakeFiles/t.dir/cmake_pch.hxx.gch"}));
    EXPECT_EQ(g.objects.at("CMakeFiles/t.dir/t.o").reads, (V{s + "t.cpp", "../s/h.h", s + "t.cpp", "../s/h.h"})) << "two lines name it";
    EXPECT_EQ(g.objects.at("CMakeFiles/t.dir/quote.o").inputs[0], s + odd);
    EXPECT_EQ(g.objects.at("CMakeFiles/t.dir/quote.o").reads, V{s + odd});
    EXPECT_EQ(g.objects.at("CMakeFiles/t.dir/gone.o").reads, (V{s + "gone.cpp", s + "old.h"})) << "CMake moved the .d file into its own list";
    EXPECT_EQ(g.objects.at("sub/CMakeFiles/st.dir/st.o").reads, (V{s + "h.h", s + "st.cpp"}));
    EXPECT_EQ(g.cmakeFiles, (V{"CMakeCache.txt", s + "CMakeLists.txt"}));
}

TEST_F(MakefileFiles, TellWhetherTheBuildIsFinished) {
    EXPECT_NO_THROW(open()->requireFinished({}));
    EXPECT_NO_THROW(open()->requireFinished({"t", "libq.so"}));
    EXPECT_THROW(open()->requireFinished({"off"}), CannotCheck) << "not part of all";
    // An output older than its inputs, and an input newer than its output.
    for (const std::string f : {"b/CMakeFiles/t.dir/t.o", "b/CMakeFiles/t.dir/gone.o", "b/CMakeFiles/t.dir/c.o", "b/t", "b/sub/lib st.a", "b/sub/CMakeFiles/st.dir/st.o", "b/libq.so", "b/Makefile", "b/CMakeFiles/cmake.check_cache"}) {
        age(f, 100);
        EXPECT_THROW(open()->requireFinished({}), CannotCheck) << f;
        age(f, -100);
        EXPECT_NO_THROW(open()->requireFinished({})) << f;
    }
    for (const std::string f : {"s/h.h", "s/old.h", "b/CMakeFiles/t.dir/flags.make", "b/CMakeFiles/t.dir/cmake_pch.hxx.gch", "b/CMakeFiles/t.dir/link.txt", "s/CMakeLists.txt", "b/CMakeCache.txt"}) {
        age(f, -100);
        EXPECT_THROW(open()->requireFinished({}), CannotCheck) << f;
        age(f, 100);
        EXPECT_NO_THROW(open()->requireFinished({})) << f;
    }
    // A target is looked at with everything it needs.
    age("b/sub/CMakeFiles/st.dir/st.o", 100);
    EXPECT_NO_THROW(open()->requireFinished({"libq.so"}));
    EXPECT_THROW(open()->requireFinished({"t"}), CannotCheck);
    age("b/sub/CMakeFiles/st.dir/st.o", -100);
    for (const std::string f : {"s/h.h", "b/libq.so", "b/CMakeFiles/q.dir/q.o", "s/CMakeLists.txt", "b/Makefile"}) {
        fs::rename(dir.path() / f, dir.path() / "away");
        EXPECT_THROW(open()->requireFinished({}), CannotCheck) << f;
        fs::rename(dir.path() / "away", dir.path() / f);
    }
    EXPECT_NO_THROW(open()->requireFinished({}));
    fs::remove(dir.path() / "b/CMakeFiles/t.dir/compiler_depend.internal");
    EXPECT_THROW(open(), CannotCheck) << "nothing says what went into gone.o";
}

TEST_F(MakefileFiles, HaveTheCommandsOfTheirSteps) {
    auto of = [&](const std::string& generator, const std::string& name) {
        std::vector<std::string> v;
        for (const auto& [step, command] : open(generator)->customSteps()) if (step == name) v.push_back(command);
        return v;
    };
    const auto lines = of("Unix Makefiles", "t");
    ASSERT_EQ(lines.size(), 8u);
    EXPECT_EQ(lines[0], "$(CXX) -c t.cpp\n");
    EXPECT_EQ(lines[3], "./t --quick\n");
    const auto nmake = of("NMake Makefiles", "t");
    ASSERT_EQ(nmake.size(), 1u) << "one shell for all lines";
    EXPECT_NE(nmake[0].find("link.txt\n./t --quick\n"), std::string::npos);
    EXPECT_EQ(of("Unix Makefiles", "test"), std::vector<std::string>{});
    target("CMakeFiles/t.dir", "", "x:\n\t\n\t@\n\t./t\n");  // a line with nothing but a tab
    EXPECT_EQ(of("Unix Makefiles", "t"), (std::vector<std::string>{"\n", "\n", "./t\n"}));
}

TEST_F(MakefileFiles, WithoutARuleForCMakeTheInstallScriptsNameTheDirectories) {
    fs::remove(dir.path() / "b/CMakeFiles/Makefile.cmake");
    dir.write("b/cmake_install.cmake", "# Install script for directory: " + root + "/s\n");
    dir.write("b/sub/cmake_install.cmake", "# Install script for directory: " + root + "/s/sub\n");
    dir.write("b/sub/CMakeFiles/cmake_install.cmake", "# Install script for directory: " + root + "/s/none\n");
    dir.write("b/other_dir/cmake_install.cmake", "\n");
    dir.write("b/other_dir/empty/cmake_install.cmake", "");
    dir.write("s/sub/CMakeLists.txt", "");
    dir.write("b/CMakeFiles/cmake.check_cache", "");
    auto files = open()->graph().cmakeFiles;
    std::sort(files.begin(), files.end());
    EXPECT_EQ(files, (std::vector<std::string>{root + "/s/CMakeLists.txt", root + "/s/sub/CMakeLists.txt"}));
    EXPECT_NO_THROW(open()->requireFinished({}));
    age("s/sub/CMakeLists.txt", -100);
    EXPECT_THROW(open()->requireFinished({}), CannotCheck);
}

TEST(Commands, NameTheProgramsTheyStart) {
    using V = std::vector<std::string>;
    EXPECT_EQ(programsStarted("cd /b/sub && ./t --x"), V{"/b/sub/t"});
    EXPECT_EQ(programsStarted("A=1 bin/t; /usr/bin/cmake -E env --unset=X \"B=1 2\" /b/my\\ t"), (V{"bin/t", "/b/my t"}));
    EXPECT_EQ(programsStarted("/usr/bin/cmake -E copy /b/t /b/u"), V{"/usr/bin/cmake"}) << "a copy is no start";
    EXPECT_EQ(programsStarted("strip t"), V{"strip"});
    EXPECT_EQ(programsStarted("cd sub && cd deep && ./t; \"a b/u\" 'c d'"), (V{"sub/deep/t", "sub/deep/a b/u"}));
    EXPECT_EQ(programsStarted("/opt/a=b/t | tee x && \\t"), (V{"/opt/a=b/t", "tee", "t"})) << "an equals sign in a path is no setting";
    EXPECT_EQ(programsStarted("$(CMAKE_COMMAND) -E env A=1 -- ./t"), V{"t"});
    EXPECT_EQ(programsStarted("cmake -E env"), V{"cmake"});
    EXPECT_EQ(programsStarted("A=1"), V{});
#ifdef _WIN32
    EXPECT_EQ(programsStarted("C:/Windows/system32/cmd.exe /C \"cd /D C:/b && \"C:/b/a b/t.exe\" -x\""), V{"C:/b/a b/t.exe"});
    EXPECT_EQ(programsStarted("setlocal\r\ncd C:/b\r\nif %errorlevel% neq 0 goto :cmEnd\r\nC:/b/Debug/t.exe\r\n").back(), "C:/b/Debug/t.exe");
#endif
}

TEST(Depfiles, ListWhatTheCompilerRead) {
    using V = std::vector<std::string>;
    EXPECT_EQ(readDepfile("a.o: /s/a.cpp \\\n /s/with\\ space.h /s/x\\#y.h \\\n  /s/$$z.h\n\n/s/z.h:\n"), (V{"/s/a.cpp", "/s/with space.h", "/s/x#y.h", "/s/$z.h"}));
    EXPECT_EQ(readDepfile("d/a.obj: C:/s/a.cpp \\\r\n C:/s/a.h\r\n"), (V{"C:/s/a.cpp", "C:/s/a.h"}));
    EXPECT_EQ(readDepfile("a.o : a.cpp"), V{"a.cpp"});
    EXPECT_EQ(readDepfile("a.o:\\\n\ta.cpp\\\r\n\ta.h"), (V{"a.cpp", "a.h"})) << "tabs, and nothing after the last name";
    EXPECT_EQ(readDepfile(""), V{});
    EXPECT_EQ(readDepfile("\n\n  a.o:  a.cpp \t \\\n\\\n  a.h  \n\n"), (V{"a.cpp", "a.h"})) << "no empty names";
}

TEST(Depfiles, NamesInMakefilesAreUnescaped) {
    EXPECT_EQ(makeWord("a\\ b\\#c\\:d$$e"), "a b#c:d$e");
    EXPECT_EQ(makeWord("\"C:/a b/t.obj\""), "C:/a b/t.obj") << "NMake";
    EXPECT_EQ(makeWord("\""), "\"");
    EXPECT_EQ(makeWord("a$b$"), "a$b$");
}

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
