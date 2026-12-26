// SPDX-License-Identifier: GPL-3.0-or-later
#include "report.h"

#include <gtest/gtest.h>

#include <optional>

#include "buildfiles.h"
#include "temp_dir.h"

using namespace rsnr;

namespace {

// Writes records by hand, so merging can be tested without a compiler.
class Merge : public ::testing::Test {
protected:
    void SetUp() override { dir.write("t.cpp", source); }

    fs::path record(const std::string& job, State state, const std::string& evidence = "why", std::optional<State> second = {}) {
        Record r;
        r.job = job;
        r.hashes["t.cpp"] = textHash(source);
        r.tests.push_back({"t.cpp", 2, "A.B", Framework::GoogleTest, state, evidence});
        if (second) r.tests.push_back({"t.cpp", 3, "A.C", Framework::GoogleTest, *second, evidence});
        writeFile(dir.path() / (job + ".json"), r.toJson().dump());
        return dir.path() / (job + ".json");
    }
    Report report(std::vector<fs::path> records, bool strict = false, fs::path allow = {}) {
        return makeReport({dir.path(), std::move(records), std::move(allow), strict});
    }

    std::string source = "#include <gtest/gtest.h>\nTEST(A, B) {}\n";
    TempDir dir;
};

}  // namespace

TEST_F(Merge, OneBuildThatRunsTheTestIsEnough) {
    const auto r = report({record("linux", State::NotCompiled), record("mac", State::Runs)});
    EXPECT_EQ(r.seen, 1u);
    EXPECT_EQ(r.exitCode(), 0);
}

TEST_F(Merge, KeepsTheBuildThatGotFurthest) {
    const auto r = report({record("linux", State::NotCompiled), record("mac", State::NotLinked, "lost")});
    ASSERT_EQ(r.entries.size(), 1u);
    EXPECT_EQ(r.entries[0].cause, Cause::NotLinked);
    EXPECT_EQ(r.entries[0].why, "lost (mac)");
    EXPECT_EQ(r.exitCode(), 1);
}

TEST_F(Merge, GuardedTestsFailOnlyWhenStrict) {
    source += "TEST(A, C) {}\n";
    dir.write("t.cpp", source);
    const auto rec = record("linux", State::CompiledOut, "why", State::Runs);
    EXPECT_EQ(report({rec}).exitCode(), 0);
    EXPECT_EQ(report({rec}, true).exitCode(), 1);
}

TEST_F(Merge, DisabledTestsNeverFail) {
    source += "TEST(A, C) {}\n";
    dir.write("t.cpp", source);
    EXPECT_EQ(report({record("linux", State::Off, "why", State::Runs)}, true).exitCode(), 0);
}

TEST_F(Merge, ABuildWithoutAnyTestIsNotAPass) {
    dir.write("CMakeLists.txt", "if(BUILD_TESTING)\n  add_executable(t t.cpp)\nendif()\n");
    const auto r = report({record("no-tests", State::NotCompiled)});
    EXPECT_EQ(r.exitCode(), 2);
    EXPECT_NE(asText(r, false).find("check that the tests were built"), std::string::npos);
}

TEST_F(Merge, UnclearIsNotAPass) {
    const auto r = report({record("linux", State::Unclear)});
    EXPECT_EQ(r.exitCode(), 2);
    EXPECT_EQ(asText(r, false).find("Every test is"), std::string::npos);
}

TEST_F(Merge, RefusesRecordsOfOtherSources) {
    const auto rec = record("linux", State::Runs);
    dir.write("t.cpp", source + "// changed\n");
    EXPECT_THROW(report({rec}), CannotCheck);
}

TEST_F(Merge, RefusesFilesThatAreNotRecords) {
    dir.write("x.json", "[]");
    EXPECT_THROW(report({dir.path() / "x.json"}), CannotCheck);
    dir.write("y.json", "{");
    EXPECT_THROW(report({dir.path() / "y.json"}), CannotCheck);
    EXPECT_THROW(report({dir.path() / "none.json"}), CannotCheck);
}

// A module on the build machine may have a macro that adds "test" in every project.
TEST_F(Merge, AModuleOutsideTheSourceMayAddADirectory) {
    dir.write("CMakeLists.txt", "find_package(House)\nhouse_layout()\n");
    dir.write("test/CMakeLists.txt", "add_executable(x ../t.cpp)\n");
    auto rec = record("linux", State::NotCompiled);
    EXPECT_EQ(report({rec}).entries.at(0).cause, Cause::NotAdded);
    auto j = Json::parse(readFile(rec));
    auto adds = Json::array();
    adds.push("te*");
    j.set("adds", std::move(adds));
    dir.write("linux.json", j.dump());
    EXPECT_EQ(report({rec}).entries.at(0).cause, Cause::ConditionFalse);
}

TEST_F(Merge, AllowFileNeedsReasonsAndReportsStaleLines) {
    const auto rec = record("linux", State::NotCompiled);
    dir.write("allow", "# comment\nt.cpp A.*  # runs by hand\ngone.cpp  # old\n");
    const auto r = report({rec}, false, dir.path() / "allow");
    EXPECT_EQ(r.allowed, 1u);
    EXPECT_EQ(r.exitCode(), 0);
    ASSERT_EQ(r.notes.size(), 1u);
    EXPECT_NE(r.notes[0].find("allow:3"), std::string::npos);
    dir.write("allow", "t.cpp\n");
    EXPECT_THROW(report({rec}, false, dir.path() / "allow"), CannotCheck);
}

TEST_F(Merge, AnnotationsEscapeWorkflowCommands) {
    const auto r = report({record("linux", State::NotLinked, "50%\n::error::x")});
    EXPECT_EQ(asAnnotations(r), "::error file=t.cpp,line=2,title=1 test not in any recorded build::Compiled, but missing from the test binary: 50%25%0A::error::x\n");
}

TEST_F(Merge, FileIncludedByAnotherSourceFollowsThatFile) {
    dir.write("all.cpp", "#include \"t.cpp\"\n");
    const auto rec = record("linux", State::NotCompiled);
    EXPECT_EQ(report({rec}).entries.at(0).cause, Cause::NoBuildFile);
    dir.write("CMakeLists.txt", "if(DATA)\n  add_executable(x all.cpp)\nendif()\n");
    const auto r = report({rec});
    EXPECT_EQ(r.entries.at(0).cause, Cause::ConditionFalse);
    EXPECT_EQ(r.entries.at(0).why, "included by all.cpp, see CMakeLists.txt:2 under if(DATA)");
    dir.write("CMakeLists.txt", "# add_executable(x all.cpp)\n");
    EXPECT_EQ(report({rec}).entries.at(0).cause, Cause::CommentedOut);
    dir.write("x/CMakeLists.txt", "add_executable(x ../all.cpp)\n");
    EXPECT_EQ(report({rec}).entries.at(0).cause, Cause::NotAdded);
    EXPECT_EQ(report({rec}).entries.at(0).why, "included by all.cpp, see x/CMakeLists.txt:1, but no CMake file adds the directory x");
}

TEST(BuildFiles, RanksMentions) {
    TempDir d;
    d.write("CMakeLists.txt", "add_executable(t\n  # old_test.cpp\n  a_test.cpp)\nif(WIN32)\n  my_test(win_test)\nelse()\n  x(\"#\" nix_test.cpp)\nendif()\n");
    d.write("BUILD.bazel", "srcs = [\"bazel_test.cpp\", \"old_test.cpp\"]\n");
    d.write("scripts/run.sh", "g++ script_test.cpp\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("t/none_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("t/a_test.cpp").where, "CMakeLists.txt:3");
    EXPECT_EQ(b.find("t/win_test.cpp").condition, "if(WIN32)");
    EXPECT_EQ(b.find("t/nix_test.cpp").condition, "else of if(WIN32)");
    EXPECT_EQ(b.find("t/bazel_test.cpp").kind, Mention::Kind::OtherBuildSystem);
    EXPECT_EQ(b.find("t/old_test.cpp").kind, Mention::Kind::OtherBuildSystem);
    EXPECT_EQ(b.find("t/script_test.cpp").kind, Mention::Kind::OtherBuildSystem);
}

TEST(BuildFiles, GlobsCountOnlyWhereCMakeNeverLooked) {
    TempDir d;
    d.write("CMakeLists.txt", "file(GLOB FMT\n  t/*.cpp)\nif(DATA)\n  add_subdirectory(data)\nendif()\n");
    d.write("data/CMakeLists.txt", "file(GLOB S \"${CMAKE_CURRENT_SOURCE_DIR}/*.cpp\" cases/*.cc)\nfile(GLOB_RECURSE R deep/*.cpp)\naux_source_directory(aux A)\n");
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt"});
    EXPECT_EQ(b.find("t/a.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("data/a.cpp").where, "data/CMakeLists.txt:1");
    EXPECT_EQ(b.find("data/cases/a.cc").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("data/other/a.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("data/deep/x/y/a.cpp").where, "data/CMakeLists.txt:2");
    EXPECT_EQ(b.find("data/aux/a.cpp").where, "data/CMakeLists.txt:3");
}

TEST(BuildFiles, AGlobMayBeAnArgumentOfAFunction) {
    TempDir d;
    const std::string body = "my_tests(all \"*.cpp\")\nif(NET)\n  my_tests(net SOURCES \"net/*.cpp\")\n  message(\"x/*.cpp\")\nendif()\n";
    d.write("CMakeLists.txt", "function(my_tests name)\n  file(GLOB S ${ARGN})\nendfunction()\n" + body);
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt"});
    EXPECT_EQ(b.find("a.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("net/a.cpp").condition, "if(NET)");
    EXPECT_EQ(b.find("net/deep/a.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("x/a.cpp").kind, Mention::Kind::Nowhere);
    d.write("CMakeLists.txt", "function(my_tests name)\n  file(GLOB_RECURSE S ${ARGN})\nendfunction()\n" + body);
    EXPECT_EQ(BuildFiles(d.path(), {}, {"CMakeLists.txt"}).find("net/deep/a.cpp").condition, "if(NET)");
}

TEST(BuildFiles, ADirectoryThatNoCMakeFileAddsBuildsNothing) {
    TempDir d;
    d.write("CMakeLists.txt", "add_executable(tests main.cpp)\nadd_subdirectory(src)\nif(NET)\n  add_subdirectory(${X_SOURCE_DIR}/net/)\nendif()\n# add_subdirectory(old)\n"
                              "add_subdirectory(${gtest_SOURCE_DIR})\n");
    d.write("tests/CMakeLists.txt", "add_executable(t\n  lost_test.cpp)\nfile(GLOB G glob/*.cpp)\nadd_subdirectory(deep)\n");
    d.write("tests/deep/CMakeLists.txt", "add_executable(d deep_test.cpp)\n");
    d.write("old/CMakeLists.txt", "add_executable(o old_test.cpp)\n");
    d.write("net/CMakeLists.txt", "add_executable(n net_test.cpp)\n");
    d.write("own/CMakeLists.txt", "project(own)\nadd_executable(w own_test.cpp)\n");
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt"});
    EXPECT_EQ(b.find("tests/lost_test.cpp").kind, Mention::Kind::NotAdded);
    EXPECT_EQ(b.find("tests/lost_test.cpp").where, "tests/CMakeLists.txt:2");
    EXPECT_EQ(b.find("tests/lost_test.cpp").line, "no CMake file adds the directory tests");
    EXPECT_EQ(b.find("tests/glob/a.cpp").kind, Mention::Kind::NotAdded);
    EXPECT_EQ(b.find("tests/deep/deep_test.cpp").kind, Mention::Kind::NotAdded);
    EXPECT_EQ(b.find("old/old_test.cpp").line, "no CMake file adds the directory old, and CMakeLists.txt:6 has it commented out");
    EXPECT_EQ(b.find("net/net_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("own/own_test.cpp").kind, Mention::Kind::Conditional) << "a project of its own";

    d.write("all.cmake", "file(GLOB DIRS *)\nforeach(dir ${DIRS})\n  add_subdirectory(${dir})\nendforeach()\n");
    EXPECT_EQ(BuildFiles(d.path(), {}, {"CMakeLists.txt"}).find("tests/lost_test.cpp").kind, Mention::Kind::Conditional) << "a loop may add it";
}

TEST(BuildFiles, SeesEveryWayALoopAddsDirectories) {
    // The CMake file that looks for the directories, and its text.
    const std::vector<std::pair<std::string, std::string>> ways{
        {"CMakeLists.txt", "file(GLOB D tests/*)\nsubdirs(src ${D})\n"},
        {"CMakeLists.txt", "foreach(d ${D})\n  include(tests/${d}/CMakeLists.txt)\nendforeach()\n"},
        {"CMakeLists.txt", "foreach(d ${D})\n  add_subdirectory(\n    tests/${d}\n  )\nendforeach()\n"},
        {"CMakeLists.txt", "foreach(PATH ${D})\n  add_subdirectory(${PATH})\nendforeach()\n"},
        {"lib/CMakeLists.txt", "macro(add_all)\n  foreach(d ${ARGN})\n    add_subdirectory(${d})\n  endforeach()\nendmacro()\n"},
    };
    for (const auto& [file, text] : ways) {
        TempDir d;
        d.write("CMakeLists.txt", "add_subdirectory(lib)\n");
        d.write(file, text);
        d.write("tests/db/CMakeLists.txt", "add_executable(t db_test.cpp)\n");
        EXPECT_EQ(BuildFiles(d.path(), {}, {"CMakeLists.txt"}).find("tests/db/db_test.cpp").kind, Mention::Kind::Conditional) << text;
    }
    TempDir d;
    d.write("CMakeLists.txt", "add_subdirectory(lib)\nadd_subdirectory(${GTEST_ROOT})\n");
    d.write("lib/CMakeLists.txt", "foreach(d ${D})\n  add_subdirectory(${d})\nendforeach()\n");
    d.write("tests/db/CMakeLists.txt", "add_executable(t db_test.cpp)\n");
    EXPECT_EQ(BuildFiles(d.path(), {}, {"CMakeLists.txt"}).find("tests/db/db_test.cpp").kind, Mention::Kind::NotAdded);
}

// macOS and Windows open CmakeLists.txt when CMake asks for CMakeLists.txt.
TEST(BuildFiles, TheNameOfACMakeFileMayBeInAnotherCase) {
    TempDir d;
    d.write("CmakeLists.txt", "add_executable(a a_test.cpp)\nadd_subdirectory(tests)\n");
    d.write("tests/CMakeLists.txt", "add_executable(t db_test.cpp)\n");
    d.write("old/CMakelists.txt", "add_executable(o old_test.cpp)\nfile(GLOB G *.cc)\n");
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt", "tests/CMakeLists.txt"});
    EXPECT_EQ(b.find("a_test.cpp").where, "CmakeLists.txt:1");
    EXPECT_EQ(b.find("a_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("tests/db_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("old/old_test.cpp").kind, Mention::Kind::NotAdded);
    EXPECT_EQ(BuildFiles(d.path(), {}, {"CMakeLists.txt", "old/CMakeLists.txt"}).find("old/new.cc").kind, Mention::Kind::Nowhere) << "this glob had its chance";
}

// CMake can only be started there. Without project() it warns and goes on.
TEST(BuildFiles, ACMakeListsWithNoneAboveItIsAProject) {
    TempDir d;
    d.write("lib/CMakeLists.txt", "project(lib)\n# ADD_SUBDIRECTORY(old)\n");
    d.write("lib/old/CMakeLists.txt", "add_executable(o old_test.cpp)\n");
    d.write("checks/unit/CMakeLists.txt", "add_executable(t db_test.cpp)\nadd_subdirectory(net)\n");
    d.write("checks/unit/net/CMakeLists.txt", "add_executable(n net_test.cpp)\n");
    const BuildFiles b(d.path(), {}, {"lib/CMakeLists.txt"});
    EXPECT_EQ(b.find("checks/unit/db_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("checks/unit/net/net_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("lib/old/old_test.cpp").line, "no CMake file adds the directory lib/old, and lib/CMakeLists.txt:2 has it commented out");
}

TEST(BuildFiles, KnowsMoreBuildSystemsThanItReads) {
    for (const auto* f : {"test/Jamfile.v2", "test/jamfile", "test/build.jam", "xmake.lua", "premake5.lua", "src/Makefile.test.include", "a.xcodeproj/project.pbxproj"}) {
        TempDir d;
        d.write(f, "run test_bessel.cpp ;\n");
        EXPECT_EQ(BuildFiles(d.path(), {}).find("test/test_bessel.cpp").kind, Mention::Kind::OtherBuildSystem) << f;
    }
}

TEST(BuildFiles, NoticesCommentedOutFiles) {
    TempDir d;
    d.write("CMakeLists.txt", "set(T\n  # \"db/old_test.cpp\"\n  #other_test\n)\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("db/old_test.cpp").kind, Mention::Kind::Commented);
    EXPECT_EQ(b.find("db/old_test.cpp").where, "CMakeLists.txt:2");
    EXPECT_EQ(b.find("db/old_test.cpp").line, "# \"db/old_test.cpp\"");
    EXPECT_EQ(b.find("db/other_test.cpp").kind, Mention::Kind::Commented);
}

TEST(BuildFiles, ExpectedOutputAndLooseGlobsAreNoMention) {
    TempDir d;
    d.write("CMakeLists.txt", "function(clean dir name)\n  if(name)\n    file(GLOB_RECURSE X \"${dir}/${name}*.*\")\n  endif()\nendfunction()\n");
    d.write("approved/console.txt", "t/log_test.cpp:12: PASSED\n");
    d.write("sources.txt", "# all\nt/listed_test.cpp\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("t/log_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("t/listed_test.cpp").where, "sources.txt:2");
}

TEST(BuildFiles, KnowsWhichOfTwoFilesIsMeant) {
    TempDir d;
    d.write("CMakeLists.txt", "add_test(x ${ROOT}/far_test.cpp)\nadd_subdirectory(a)\n");
    d.write("a/CMakeLists.txt", "add_executable(t util_test.cpp ../c/deep_test.cpp)\nmy_test(stem_test)\n");
    for (const auto* f : {"a/util_test.cpp", "b/util_test.cpp", "c/deep_test.cpp", "a/stem_test.cpp", "b/stem_test.cpp", "far_test.cpp"}) d.write(f, "");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("a/util_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("b/util_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("c/deep_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("a/stem_test.cpp").kind, Mention::Kind::Conditional);
    EXPECT_EQ(b.find("b/stem_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("d/far_test.cpp").kind, Mention::Kind::Conditional) << "a variable can lead anywhere";
}

TEST(BuildFiles, TargetNamesAreNotSourceFiles) {
    TempDir d;
    d.write("CMakeLists.txt", "add_executable(big_test\n  other.cpp)\nif(OLD)\n  target_link_libraries(big_test\n    fs)\nendif()\nmy_test(\n  small_test)\nset(ALL one_test)\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("big_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("small_test.cpp").where, "CMakeLists.txt:8");
    EXPECT_EQ(b.find("one_test.cpp").where, "CMakeLists.txt:9");
    d.write("own.cmake", "function(add_test name)\nendfunction()\nadd_test(any_test)\n");
    EXPECT_EQ(BuildFiles(d.path(), {}).find("any_test.cpp").where, "own.cmake:3");
}

TEST(BuildFiles, GlobsForToolsCompileNothing) {
    TempDir d;
    d.write("CMakeLists.txt", "if(CPPCHECK)\n  file(GLOB_RECURSE TESTS t/*.cpp)\n  set(FILES ${TESTS}\n    a.cpp)\n  add_custom_target(check COMMAND cppcheck ${FILES})\nendif()\n");
    EXPECT_EQ(BuildFiles(d.path(), {}).find("t/a_test.cpp").kind, Mention::Kind::Nowhere);
    d.write("more.cmake", "if(MORE)\n  file(GLOB_RECURSE TESTS t/*.cpp)\n  add_custom_target(fmt COMMAND f ${TESTS})\n  my_tests(${TESTS})\nendif()\n");
    EXPECT_EQ(BuildFiles(d.path(), {}).find("t/a_test.cpp").where, "more.cmake:2");
}

TEST(BuildFiles, FindsNamesPutTogetherFromAList) {
    TempDir d;
    d.write("CMakeLists.txt", "set(ALL db net)\nif(NEW)\n  list(APPEND ALL module)\nendif()\nmessage(old)\nforeach(n ${ALL})\n  add_executable(${n}_t ${n}.test.cpp)\nendforeach()\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("module.test.cpp").condition, "if(NEW)");
    EXPECT_EQ(b.find("db.test.cpp").where, "CMakeLists.txt:1");
    EXPECT_EQ(b.find("old.test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("db.cpp").kind, Mention::Kind::Nowhere);
}
