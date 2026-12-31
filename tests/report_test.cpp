// SPDX-License-Identifier: GPL-3.0-or-later
#include "report.h"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>

#include "buildfiles.h"
#include "temp_dir.h"
#include "version.h"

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

TEST_F(Merge, ACheckIsLostIfNoRunReachesIt) {
    source = "#include <gtest/gtest.h>\nTEST(A, B) {\n  EXPECT_TRUE(a);\n  if (x)\n    EXPECT_EQ(b, \"::error::|\");\n}\n";
    dir.write("t.cpp", source);
    auto covered = [&](const std::string& job, std::set<int> reached, std::set<int> missed) {
        const auto p = record(job, State::Runs);
        Record r = Record::fromJson(Json::parse(readFile(p)), job);
        r.hasCoverage = true;
        r.checks["t.cpp"] = {std::move(reached), std::move(missed)};
        writeFile(p, r.toJson().dump());
        return p;
    };
    const auto linux = covered("one", {3}, {5}), mac = covered("two", {3, 5}, {});
    auto r = report({linux});
    EXPECT_EQ(r.checked, 2u);
    ASSERT_EQ(r.lostChecks.size(), 1u);
    EXPECT_EQ(r.lostChecks[0].line, 5);
    EXPECT_EQ(r.lostChecks[0].test, "A.B");
    EXPECT_EQ(r.exitCode(), 0);
    EXPECT_NE(asText(r, false).find("1 check that no run reached; --all lists it."), std::string::npos) << asText(r, false);
    EXPECT_NE(asText(r, true).find("line 5  EXPECT_EQ(b, \"::error::|\")"), std::string::npos) << asText(r, true);
    EXPECT_NE(asMarkdown(r).find("| A.B | t.cpp:5 EXPECT\\_EQ(b, \"::error::\\|\") |"), std::string::npos) << asMarkdown(r);
    EXPECT_EQ(asAnnotations(r), "");
    EXPECT_EQ(asJson(r)["checks"]["not_reached"].items().size(), 1u);

    r = report({linux}, true);
    EXPECT_EQ(r.exitCode(), 1);
    EXPECT_NE(asText(r, false).find("\n1 check never reached.\n"), std::string::npos) << asText(r, false);
    EXPECT_EQ(asAnnotations(r), "::error file=t.cpp,line=5,title=1 check never reached::A.B: EXPECT_EQ(b, \"::error::|\")\n");

    // One run is enough, and a job without coverage says nothing.
    EXPECT_TRUE(report({linux, mac}, true).lostChecks.empty());
    EXPECT_EQ(report({linux, record("three", State::Runs)}).lostChecks.size(), 1u);
    EXPECT_FALSE(asJson(report({record("three", State::Runs)}))["checks"].isObject());

    dir.write("allow", "t.cpp A.B  # only with x\n");
    r = report({linux}, true, dir.path() / "allow");
    EXPECT_EQ(r.exitCode(), 0);
    EXPECT_EQ(r.checksAllowed, 1u);
    EXPECT_TRUE(r.notes.empty());
}

// Nobody has compared the hash of such a file.
TEST_F(Merge, ChecksInAFileThatTheRecordDoesNotNameAreRefused) {
    const auto p = record("one", State::Runs);
    Record r = Record::fromJson(Json::parse(readFile(p)), "one");
    r.hasCoverage = true;
    r.checks["other.cpp"].missed = {5};
    writeFile(p, r.toJson().dump());
    EXPECT_THROW(report({p}), CannotCheck);
}

TEST_F(Merge, TheOrderOfTheRecordsDoesNotMatter) {
    const auto known = record("known", State::NotBuilt);
    Json j = Json::parse(readFile(known));
    Json test = j["tests"].items()[0], tests = Json::array();
    test.set("framework", "unknown framework");
    test.set("state", "unclear");
    tests.push(test);
    j.set("tests", tests);
    dir.write("unknown.json", j.dump());
    for (const auto& records : {std::vector<fs::path>{known, dir.path() / "unknown.json"}, {dir.path() / "unknown.json", known}}) {
        const auto r = report(records);
        ASSERT_EQ(r.entries.size(), 1u);
        EXPECT_EQ(r.entries[0].cause, Cause::NotBuilt);
        EXPECT_EQ(r.entries[0].why, "why (known)");
    }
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

TEST_F(Merge, EveryLineThatFitsATestIsInUse) {
    const auto rec = record("linux", State::NotCompiled);
    dir.write("allow", "*.cpp  # all\nt.cpp A.B  # this one\nt.cpp\t# with a tab\nt.cpp\tA.B\t# with two\n");
    const auto r = report({rec}, false, dir.path() / "allow");
    EXPECT_EQ(r.allowed, 1u);
    EXPECT_EQ(r.notes, std::vector<std::string>{});
}

TEST_F(Merge, AnAllowFileMayStartWithAByteOrderMark) {
    dir.write("allow", "\xEF\xBB\xBFt.cpp  # runs by hand\n");
    EXPECT_EQ(report({record("linux", State::NotCompiled)}, false, dir.path() / "allow").allowed, 1u);
}

TEST_F(Merge, ARecordNamesOnlyFilesBelowTheSource) {
    for (const std::string name : {"/dev/zero", "../t.cpp", "x/../../t.cpp", "x/../t.cpp", "", "."}) {
        Record r;
        r.hashes = {{"t.cpp", textHash(source)}, {name, "0"}};
        writeFile(dir.path() / "r.json", r.toJson().dump());
        try {
            report({dir.path() / "r.json"});
            ADD_FAILURE() << name;
        } catch (const CannotCheck& e) {
            EXPECT_NE(std::string(e.what()).find("outside the source"), std::string::npos) << name << ": " << e.what();
        }
    }
}

// GitHub reads commands from the log of a step, and a terminal reads control characters.
TEST_F(Merge, TextFromARecordCannotGiveOrders) {
    const std::string evil = "::add-mask::x\n::error::y\r##[error]z\x1B[31m\xC2\x9B" "1m\x7F";
    Record r;
    r.job = evil;
    r.hashes["t.cpp"] = textHash(source);
    r.notes = r.skippedDirs = {evil};
    r.tests.push_back({"t.cpp", 2, evil, Framework::GoogleTest, State::NotLinked, evil});
    writeFile(dir.path() / "r.json", r.toJson().dump());
    const auto rep = report({dir.path() / "r.json"});
    const std::string all = asText(rep, true) + asMarkdown(rep);
    for (const auto& line : splitLines(all)) EXPECT_NE(trim(line).substr(0, 2), "::") << line;
    for (const std::string bad : {"##[", "\x1B", "\xC2\x9B", "\x7F", "\r"}) EXPECT_EQ(all.find(bad), std::string::npos) << all;
}

// GitHub skips every kind of space before a command, not only those of ASCII.
TEST_F(Merge, SpacesOutsideAsciiDoNotHideACommand) {
    for (const std::string space : {"\xC2\xA0", "\xE2\x80\x83", " \xE3\x80\x80 ", "\xEF\xBB\xBF"}) EXPECT_NE(printable(space + "::error::x").find("\\"), std::string::npos) << space;
    EXPECT_EQ(printable("a::b \xC3\xA4::c"), "a::b \xC3\xA4::c");
}

TEST_F(Merge, RecordsOfDifferentDirectoriesNameTheFile) {
    const auto one = record("one", State::Runs);
    Json j = Json::parse(readFile(one)), files = j["files"];
    dir.write("u.cpp", source);
    files.set("u.cpp", textHash(source));
    j.set("files", files);
    dir.write("two.json", j.dump());
    for (const bool swap : {false, true}) {
        const fs::path two = dir.path() / "two.json";
        try {
            report(swap ? std::vector{two, one} : std::vector{one, two});
            ADD_FAILURE();
        } catch (const CannotCheck& e) {
            EXPECT_NE(std::string(e.what()).find("has u.cpp. Record both with the same --include and --exclude"), std::string::npos) << e.what();
        }
    }
}

TEST_F(Merge, AnnotationsEscapeWorkflowCommands) {
    const auto r = report({record("linux", State::NotLinked, "50%\n::error::x")});
    EXPECT_EQ(asAnnotations(r), "::error file=t.cpp,line=2,title=1 test not in any recorded build::Compiled, but missing from the test binary: 50%25%0A::error::x\n");
}

TEST_F(Merge, AnnotationsHaveNoControlCharacters) {
    const auto all = asAnnotations(report({record("linux", State::NotLinked, "a\x1B[31mb\xC2\x9B" "1mc\x7F")}));
    for (const std::string bad : {"\x1B", "\xC2\x9B", "\x7F"}) EXPECT_EQ(all.find(bad), std::string::npos) << all;
    EXPECT_NE(all.find("a?[31mb?1mc?"), std::string::npos) << all;
}

TEST_F(Merge, TheJsonIsValidUtf8) {
    const auto all = asJson(report({record("linux", State::NotLinked, "f\xFCr \xE2\x82 \xE2\x82\xAC \xC0\xAF \xED\xA0\x80 \xF0\x9F\x98\x80")})).dump();
    EXPECT_NE(all.find("f\xEF\xBF\xBDr "), std::string::npos) << all;
    for (const std::string bad : {"\xFC", "\xE2\x82 ", "\xC0", "\xED"}) EXPECT_EQ(all.find(bad), std::string::npos) << all;
    for (const std::string good : {" \xE2\x82\xAC ", " \xF0\x9F\x98\x80"}) EXPECT_NE(all.find(good), std::string::npos) << all;
}

// Four times as many may take four times as long, and not sixteen times. A limit in seconds depends on the machine.
TEST_F(Merge, ManyFilesTakeNoLongTime) {
    auto needs = [&](int files) {
        Record r;
        r.hashes["t.cpp"] = textHash(source);
        for (int i = 0; i < files; ++i) r.tests.push_back({"a/long/directory/for/every/one/of/them/t" + std::to_string(i) + ".cpp", 2, "A.B", Framework::GoogleTest, State::NotLinked, "why"});
        writeFile(dir.path() / "r.json", r.toJson().dump());
        const auto rep = report({dir.path() / "r.json"});
        const auto before = std::chrono::steady_clock::now();
        EXPECT_GT(asText(rep, false).size() + asAnnotations(rep).size(), 100'000u);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
    };
    const double few = needs(10'000), many = needs(40'000);
    EXPECT_LT(many, 9 * few + 0.5) << few;
}

#ifndef _WIN32
// Every word of a build file is kept, but not the whole line and condition with each of them.
TEST_F(Merge, OddBuildFilesFitIntoMemory) {
    std::string words, elses;
    for (int i = 0; i < 400'000; ++i) words += "abcd ef/ ";
    for (int i = 0; i < 60'000; ++i) elses += "else()\n";
    dir.write("CMakeLists.txt", "# " + words + "\nif(" + std::string(450, 'A') + ")\nset(X " + words + ")\nendif()\n");
    dir.write("a/CMakeLists.txt", "if(A)\n" + elses);
    record("linux", State::NotCompiled);
    const auto r = run({"sh", "-c", "ulimit -v 2500000; exec \"$0\" report --source . linux.json", RSNR_PROGRAM}, dir.path(), std::chrono::seconds(60), {}, true);
    EXPECT_EQ(r.code, 2) << r.out.substr(0, 500);
    EXPECT_NE(r.out.find("tests in the source"), r.out.npos) << r.out.substr(0, 500);
}
#endif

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

class Output : public ::testing::Test {
protected:
    void SetUp() override {
        r.jobs = {"linux", "mac"};
        r.inSource = 1234567;
        r.seen = 1234550;
        r.allowed = 2;
        r.skippedDirs = {"third_party", "out"};
        r.notes = {"a | b"};
        r.outOfScope = {{"Unity", 1}, {"home-made", 3}};
        for (int i = 1; i <= 7; ++i) add("a,b.cpp", i, "A.T" + std::to_string(i), Cause::NoBuildFile, "nothing names it");
        add("b.cpp", 3, "B.One", Cause::NoBuildFile, "nothing\nnames `<it>`");
        add("c.cpp", 4, "C.One", Cause::NotLinked, "50% lost:\r\nyes");
        add("d.cpp", 5, "D.One", Cause::CompiledOut, "#if X");
        add("e.cpp", 6, "E.One", Cause::Unclear, "it did not answer");
    }
    void add(const std::string& file, int line, const std::string& name, Cause cause, const std::string& why) {
        r.entries.push_back({{file, line, name, Framework::Catch2, State::NotCompiled, "evidence"}, cause, why});
    }
    Report r;
};

TEST_F(Output, TextHasTheNumbersFirstAndFiveTestsPerFile) {
    const std::string head = std::string("rsNeverRan ") + kVersion + ", 2 recorded builds: linux mac\n\n"
        " 1234567  tests in the source\n 1234550  in at least one recorded build\n       2  in the allow file\n"
        "       8  File is named in no build file\n       1  Compiled, but missing from the test binary\n";
    const std::string tail = "Not checked: 1 test macro, Unity.\nNot checked: 3 test macros, home-made.\nSkipped as third-party code or ignored by Git: third_party out\nNote: a | b\n";
    const std::string files = "File is named in no build file\n  a,b.cpp  7 tests\n    nothing names it\n      line 1  A.T1\n      line 2  A.T2\n      line 3  A.T3\n      line 4  A.T4\n      line 5  A.T5\n";
    const std::string rest = "  b.cpp  1 test\n    nothing names `<it>`\n      line 3  B.One\nCompiled, but missing from the test binary\n  c.cpp  1 test\n    50% lost:  yes\n      line 4  C.One\n";
    const std::string guarded = "Removed by #if in every recorded build\n  d.cpp  1 test\n    #if X\n      line 5  D.One\n", unclear = "Could not be checked\n  e.cpp  1 test\n    it did not answer\n      line 6  E.One\n";
    auto body = [&](const std::string& text) { return text.substr(0, text.rfind('\n', text.size() - 2) + 1); };  // without the verdict
    EXPECT_EQ(body(asText(r, false)), head + "       1  Removed by #if in every recorded build (not a failure)\n       1  Could not be checked\n\n" + files + "      and 2 more\n" + rest + unclear +
                                          "\n1 test in the groups marked \"not a failure\"; --all lists them.\n" + tail);
    EXPECT_EQ(body(asText(r, true)), head + "       1  Removed by #if in every recorded build (not a failure)\n       1  Could not be checked\n\n" + files + "      line 6  A.T6\n      line 7  A.T7\n" + rest + guarded + unclear + "\n" + tail);
    r.strict = true;
    EXPECT_NE(asText(r, false).find("       1  Removed by #if in every recorded build\n"), std::string::npos);
    r.entries.erase(r.entries.begin(), r.entries.begin() + 9);
    r.entries.pop_back();
    r.strict = false;
    r.allowed = 0;
    EXPECT_NE(asText(r, false).find("(not a failure)\n\n1 test in the groups"), std::string::npos) << "no second empty line";
    EXPECT_EQ(asText(r, false).find("allow file"), std::string::npos);
    const Report none;
    EXPECT_EQ(asText(none, false), std::string("rsNeverRan ") + kVersion + ", 0 recorded builds:\n\n       0  tests in the source\n       0  in at least one recorded build\n\nNo test found in the source.\n");
}

TEST_F(Output, VerdictSaysWhatWasFound) {
    auto last = [&] { const auto t = asText(r, false); return t.substr(t.rfind('\n', t.size() - 2) + 1); };
    EXPECT_EQ(last(), "9 tests not in any recorded build; 1 more test could not be checked. Not checked: 4 test macros of other frameworks.\n");
    r.anyCompiled = true;
    r.outOfScope.clear();
    r.entries.erase(r.entries.begin(), r.entries.begin() + 9);
    EXPECT_NE(last().find("1 test could not be checked"), std::string::npos) << last();
    EXPECT_EQ(r.exitCode(), 2);
    r.entries.pop_back();
    EXPECT_EQ(last(), "No failure; 1 test not in any recorded build for the reasons above.\n");
    r.entries.clear();
    EXPECT_EQ(last(), "Every test is in a recorded build or in the allow file.\n");
    r.allowed = 0;
    EXPECT_EQ(last(), "Every test is in a recorded build.\n");
    EXPECT_EQ(r.exitCode(), 0);
}

TEST_F(Output, MarkdownIsATable) {
    EXPECT_EQ(asMarkdown(r), "### rsNeverRan: 9 tests not in any recorded build; 1 more test could not be checked. Not checked: 4 test macros of other frameworks\n\n1234550 of 1234567 tests in the source are in at least one of 2 recorded builds.\n\n"
                             "| Tests | File | Cause | Evidence |\n|---:|---|---|---|\n| 7 | a,b.cpp | **File is named in no build file** | nothing names it |\n"
                             "| 1 | b.cpp | **File is named in no build file** | nothing names \\`\\<it>\\` |\n| 1 | c.cpp | **Compiled, but missing from the test binary** | 50% lost:  yes |\n"
                             "| 1 | d.cpp | Removed by #if in every recorded build | #if X |\n| 1 | e.cpp | Could not be checked | it did not answer |\n"
                             "\nNot checked: 1 test macro, Unity.\n\nNot checked: 3 test macros, home-made.\n\nNote: a \\| b\n");
    EXPECT_EQ(asMarkdown(Report{}), "### rsNeverRan: no test found\n\n0 of 0 tests in the source are in at least one of 0 recorded builds.\n\n");
    r.entries.clear();
    for (int i = 0; i < 101; ++i) add("f" + std::to_string(i), 1, "X", Cause::NoBuildFile, "");
    const auto many = asMarkdown(r);
    EXPECT_NE(many.find("| f99 |"), std::string::npos);
    EXPECT_EQ(many.find("| f100 |"), std::string::npos);
    EXPECT_NE(many.find("\nOnly the first 100 of 101 rows are shown.\n"), std::string::npos);
}

TEST_F(Output, AnnotationsNameOneLinePerFile) {
    EXPECT_EQ(asAnnotations(r), "::error file=a%2Cb.cpp,line=1,title=7 tests not in any recorded build::File is named in no build file: nothing names it\n"
                                "::error file=b.cpp,line=3,title=1 test not in any recorded build::File is named in no build file: nothing%0Anames `<it>`\n"
                                "::error file=c.cpp,line=4,title=1 test not in any recorded build::Compiled, but missing from the test binary: 50%25 lost:%0D%0Ayes\n"
                                "::warning file=e.cpp,line=6,title=1 test could not be checked::Could not be checked: it did not answer\n");
}

TEST_F(Output, JsonHasEverything) {
    r.entries.erase(r.entries.begin() + 1, r.entries.begin() + 9);
    const Json j = Json::parse(asJson(r).dump());
    EXPECT_EQ(j["jobs"].items().at(1).string(), "mac");
    EXPECT_EQ(j["notes"].items().at(0).string(), "a | b");
    EXPECT_EQ(j["in_source"].integer(), 1234567);
    EXPECT_EQ(j["seen"].integer(), 1234550);
    EXPECT_EQ(j["allowed"].integer(), 2);
    EXPECT_EQ(j["findings"].integer(), 1);
    ASSERT_EQ(j["not_seen"].items().size(), 3u);
    const Json& e = j["not_seen"].items()[0];
    EXPECT_EQ(e["file"].string() + e["name"].string() + e["framework"].string() + e["cause"].string() + e["evidence"].string(), "a,b.cppA.T1Catch2no-build-filenothing names it");
    EXPECT_EQ(e["line"].integer(), 1);
    EXPECT_TRUE(e["finding"].boolean());
    EXPECT_FALSE(j["not_seen"].items()[1]["finding"].boolean());
}

TEST(Records, KeepEverythingInTheirFile) {
    Record r;
    r.job = "linux";
    r.system = "Linux x86_64";
    r.usesCTest = true;
    r.notes = {"n"};
    r.skippedDirs = {"third_party"};
    r.cmakeFiles = {"CMakeLists.txt", "a/CMakeLists.txt"};
    r.addedOutside = {"te*"};
    r.targets = {"t", "u"};
    r.hashes = {{"t.cpp", "abc"}};
    r.tests = {{"t.cpp", 7, "A.B", Framework::Doctest, State::NotLinked, "lost"}};
    const std::string text = r.toJson().dump();
    EXPECT_EQ(Json::parse(text)["tool"].string(), std::string("rsNeverRan ") + kVersion);
    const Record b = Record::fromJson(Json::parse(text), "x");
    EXPECT_EQ(std::tie(b.job, b.system, b.usesCTest, b.notes, b.skippedDirs, b.cmakeFiles, b.addedOutside, b.targets, b.hashes),
              std::tie(r.job, r.system, r.usesCTest, r.notes, r.skippedDirs, r.cmakeFiles, r.addedOutside, r.targets, r.hashes));
    ASSERT_EQ(b.tests.size(), 1u);
    const auto& t = b.tests[0];
    EXPECT_EQ(std::tie(t.file, t.line, t.name, t.framework, t.state, t.evidence), std::tie(r.tests[0].file, r.tests[0].line, r.tests[0].name, r.tests[0].framework, r.tests[0].state, r.tests[0].evidence));
    for (const char* bad : {"[]", "{\"format\": 2, \"tests\": [], \"files\": {}}", "{\"format\": 1, \"files\": {}}", "{\"format\": 1, \"tests\": []}"}) EXPECT_THROW(Record::fromJson(Json::parse(bad), "x"), CannotCheck) << bad;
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

TEST(BuildFiles, ReadsCommentsInBrackets) {
    TempDir d;
    d.write("CMakeLists.txt", "add_executable(t a_test.cpp #[[ b_test.cpp ]] c_test.cpp)\n#[==[\nadd_executable(o old_test.cpp)\nadd_subdirectory(old) ]]\n]==]\nadd_executable(u d_test.cpp) #[ e_test.cpp\n"
                              "message([[ # f_test.cpp ]])\nset(X a[[) # h_test.cpp\nadd_executable(v g_test.cpp)\n");
    d.write("old/CMakeLists.txt", "add_executable(n net_test.cpp)\n");
    const BuildFiles b(d.path(), {});
    for (const auto* f : {"a_test.cpp", "c_test.cpp", "d_test.cpp", "f_test.cpp", "g_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Conditional) << f;
    for (const auto* f : {"b_test.cpp", "old_test.cpp", "e_test.cpp", "h_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Commented) << f;
    EXPECT_EQ(b.find("old/net_test.cpp").line, "no CMake file adds the directory old, and CMakeLists.txt:4 has it commented out");
}

// doctest_discover_tests(tests) is about a target and not about the directory.
TEST(BuildFiles, CommandsForTargetsAddNoDirectory) {
    for (const std::string command : {"doctest_discover_tests(tests)", "gtest_add_tests(TARGET tests)", "add_custom_command(TARGET tests POST_BUILD COMMAND tests)"}) {
        TempDir d;
        d.write("CMakeLists.txt", "string(REPLACE \"\\\"\" \"\" X \"${X}\")\nadd_executable(tests main.cpp)\n" + command + "\n");
        d.write("tests/CMakeLists.txt", "add_executable(t db_test.cpp)\n");
        EXPECT_EQ(BuildFiles(d.path(), {}).find("tests/db_test.cpp").kind, Mention::Kind::NotAdded) << command;
    }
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

TEST(BuildFiles, ReadsOnlyTheProjectsOwnFiles) {
    TempDir d;
    for (const std::string dir : {".git/", "vendored/", "build/", "own/"}) d.write(dir + "CMakeLists.txt", "add_executable(t " + dir.substr(0, dir.size() - 1) + "_test.cpp)\n");
    d.write("build/CMakeCache.txt", "");
    d.write("big.txt", "big_test.cpp\n" + std::string(2'000'000, ' '));
    d.write("prose.txt", "see own/told_test.cpp for this\n");
    std::error_code ec;  // Windows may not allow links
    fs::create_directory_symlink(d.path() / "own", d.path() / "link", ec);
    fs::create_symlink(d.path() / "own/CMakeLists.txt", d.path() / "own/x.cmake", ec);
    const BuildFiles b(d.path(), {"vendored"});
    for (const auto* f : {"x/.git_test.cpp", "x/vendored_test.cpp", "x/build_test.cpp", "x/big_test.cpp", "own/told_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
    EXPECT_EQ(b.find("own/own_test.cpp").where, "own/CMakeLists.txt:1");
}

TEST(BuildFiles, KnowsTheConditionAroundAFile) {
    TempDir d;
    d.write("CMakeLists.txt", "if(A)\n  t(a_test.cpp)\nELSEIF (B)\n  t(b_test.cpp)\n  if(C)\n    t(c_test.cpp)\n  endif()\n  t(d_test.cpp)\nelse()\n  t(e_test.cpp)\nendif()\nt(f_test.cpp)\nendif()\nt(g_test.cpp)\n");
    const BuildFiles b(d.path(), {});
    const std::map<std::string, std::string> conditions{{"a", "if(A)"}, {"b", "ELSEIF (B)"}, {"c", "if(C)"}, {"d", "ELSEIF (B)"}, {"e", "else of ELSEIF (B)"}, {"f", ""}, {"g", ""}};
    for (const auto& [name, condition] : conditions) EXPECT_EQ(b.find(name + "_test.cpp").condition, condition) << name;
}

TEST(BuildFiles, ReadsTheFirstLineAfterAByteOrderMark) {
    TempDir d;
    d.write("CMakeLists.txt", "project(p)\n");
    d.write("examples/CMakeLists.txt", "\xEF\xBB\xBFproject(examples)\nadd_executable(a a_test.cpp)\n");
    d.write("more.cmake", "\xEF\xBB\xBFif(NET)\nadd_executable(b b_test.cpp)\nendif()\n");
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt"});
    EXPECT_EQ(b.find("examples/a_test.cpp").kind, Mention::Kind::Conditional) << "a project of its own";
    EXPECT_EQ(b.find("b_test.cpp").condition, "if(NET)");
}

TEST(BuildFiles, AConditionIsACommand) {
    TempDir d;
    d.write("CMakeLists.txt", "project(p)\nset(help \"\nif (you read this)\n\")\nset(more [[\nif (b)\n]])\nfile(GLOB all t/*.cpp)\nadd_executable(t ${all})\n");
    d.write("more.cmake", "if\t(NET)\nadd_executable(b b_test.cpp)\nendif\t()\nadd_executable(c c_test.cpp)\n");
    const BuildFiles b(d.path(), {}, {"CMakeLists.txt"});
    EXPECT_EQ(b.find("t/new.cpp").kind, Mention::Kind::Nowhere) << "this glob had its chance";
    EXPECT_EQ(b.find("b_test.cpp").condition, "if\t(NET)");
    EXPECT_EQ(b.find("c_test.cpp").condition, "");
}

TEST(BuildFiles, KnowsWhereAGlobLooks) {
    TempDir d;
    d.write("CMakeLists.txt", "add_subdirectory(a)\n");
    d.write("a/CMakeLists.txt", "if(X)\nfile(GLOB A ${CMAKE_SOURCE_DIR}/top/*.cpp ${CMAKE_CURRENT_LIST_DIR}/here/*.cpp ./dot/*.cpp plain/*.cpp ${WHERE}/var_*.cpp one.cpp)\nendif()\n"
                                "file(GLOB_RECURSE B\n  CONFIGURE_DEPENDS\n  down/*.cc)\naux_source_directory(aux C)\n");
    const BuildFiles b(d.path(), {});
    for (const auto* f : {"top/x.cpp", "a/here/x.cpp", "a/dot/x.cpp", "a/plain/x.cpp", "z/var_x.cpp"}) EXPECT_EQ(b.find(f).condition, "if(X)") << f;
    for (const auto* f : {"a/top/x.cpp", "here/x.cpp", "plain/x.cpp", "a/plain/deep/x.cpp", "C/x.cpp", "a/C/x.cpp", "a/x.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
    EXPECT_EQ(b.find("a/down/1/2/x.cc").where, "a/CMakeLists.txt:4");
    EXPECT_EQ(b.find("a/aux/x.cpp").where, "a/CMakeLists.txt:7");
}

TEST(BuildFiles, AGlobForToolsIsFollowedThroughVariables) {
    const std::string glob = "file(GLOB_RECURSE ALL t/*.cpp)\n";
    const std::vector<std::pair<std::string, Mention::Kind>> uses{
        {"add_custom_target(format COMMAND clang-format ${ALL})\n", Mention::Kind::Nowhere},
        {"set(MORE ${ALL})\nlist(APPEND EVEN_MORE\n  ${MORE})\nmessage(\"${ALL}\")\nexecute_process(COMMAND cppcheck ${EVEN_MORE})\n", Mention::Kind::Nowhere},
        {"set(MORE ${ALL})\nadd_custom_target(format COMMAND clang-format ${ALL})\nadd_executable(t ${MORE})\n", Mention::Kind::Conditional},
        {"list(APPEND MORE ${ALL})\nadd_custom_target(format COMMAND clang-format ${ALL})\nadd_executable(t ${MORE})\n", Mention::Kind::Conditional},
        {"add_custom_target(format COMMAND clang-format ${ALL})\nset(OUT ${ALL} PARENT_SCOPE)\n", Mention::Kind::Conditional},
        {"message(\"${ALL}\")\n", Mention::Kind::Conditional},
        {"set(ALL ${ALL} ${ALL})\nadd_executable(t ${ALL})\n", Mention::Kind::Conditional},
    };
    for (const auto& [text, kind] : uses) {
        TempDir d;
        d.write("CMakeLists.txt", glob + text);
        EXPECT_EQ(BuildFiles(d.path(), {}).find("t/a.cpp").kind, kind) << text;
    }
}

TEST(BuildFiles, AShortNameSaysNothingAboutAFile) {
    TempDir d;
    d.write("CMakeLists.txt", "my_test(main)\nmy_test(parser)\nmy_test(tokenizer)\nmy_test(io-file)\nmy_test(${X}/abs_test)\n# parsing tokens with recovery\n# lost_test\n");
    d.write("list.txt", "tokenized\n");
    const BuildFiles b(d.path(), {});
    for (const auto* f : {"t/main.cpp", "t/parser.cpp", "t/tokenized.cpp", "t/recovery.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
    for (const auto* f : {"t/tokenizer.cpp", "t/io-file.cpp", "t/abs_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Conditional) << f;
    EXPECT_EQ(b.find("t/lost_test.cpp").where, "CMakeLists.txt:7");
}

TEST(BuildFiles, PutsFileNamesTogether) {
    TempDir d;
    d.write("CMakeLists.txt", "set(NAMES db net)\nadd_executable(t test_${n}.cc x)\nadd_library(ui other.cpp)\n");
    d.write("sub/CMakeLists.txt", "set(M ${n}_check.cpp io)\n");
    d.write("sub/io_check.cpp", "");
    d.write("io_check.cpp", "");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("test_db.cc").where, "CMakeLists.txt:1");
    for (const auto* f : {"test_ui.cc", "test_.cc", "test_web.cc", "test_db.cpp", "io_check.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
    EXPECT_EQ(b.find("sub/io_check.cpp").where, "sub/CMakeLists.txt:1");
}

// my_test(unit/DayTest) compiles unit/DayTest.cpp. The name is short, but the file is there.
TEST(BuildFiles, AShortNameWithItsFileIsAMention) {
    TempDir d;
    d.write("tests/CMakeLists.txt", "my_test(unit/DayTest)\nMy_Test(Clock)\nset(NAMES Plain)\nmessage(Told)\nadd_executable(Target other.cpp)\n# Remark\nmy_test(unit/Away)\nfunction(my_test NAME)\nendfunction()\n");
    for (const auto* f : {"unit/DayTest.cpp", "Clock.cc", "Plain.cpp", "Told.cpp", "Target.cpp", "Remark.cpp", "deep/unit/Away.cpp"}) d.write(std::string("tests/") + f, "");
    d.write("Clock.cc", "");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("tests/unit/DayTest.cpp").where, "tests/CMakeLists.txt:1");
    EXPECT_EQ(b.find("tests/Clock.cc").where, "tests/CMakeLists.txt:2");
    for (const auto* f : {"Clock.cc", "tests/Plain.cpp", "tests/Told.cpp", "tests/Target.cpp", "tests/Remark.cpp", "tests/deep/unit/Away.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
}

TEST(BuildFiles, APartOfAFileNameMayBePutTogetherToo) {
    TempDir d;
    d.write("CMakeLists.txt", "function(level NAME MODE)\n  set(SUFFIX _level_${NAME}_${MODE})\n  set(ALL ${NAME})\n  add_executable(t${SUFFIX} test/test${SUFFIX}.cpp all_${ALL}.cpp)\nendfunction()\n"
                              "level(\"OFF\" \"ON\")\n");
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("test/test_level_OFF_ON.cpp").where, "CMakeLists.txt:4");
    EXPECT_EQ(b.find("all_OFF.cpp").where, "CMakeLists.txt:6") << "known before";
    for (const auto* f : {"test/test_level_OFF.cpp", "test/test_other.cpp", "all_x_y.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
}

TEST(BuildFiles, OnlyTheFirstArgumentIsTheDirectory) {
    using V = std::vector<std::string>;
    EXPECT_EQ(directoriesAddedBy("add_subdirectory(a/b/ ${OUT}/c)\nsubdirs(d e/f\n  ${G})\n# add_subdirectory(no)\ninclude(${X}/cmakelists.txt)\ninclude(${X}/y.cmake)\nadd_subdirectory(${Y_ROOT})\nadd_subdirectory()\n"), (V{"b", "d", "f", "*", "*"}));
}

TEST(BuildFiles, KnowsNamesWithUnusualCharacters) {
    TempDir dir;
    dir.write("CMakeLists.txt", "if(X)\n  add_executable(t \"a b_test.cpp\" gr\xC3\xBC\xC3\x9F_test.cpp \"q(1).cpp\" c\\$d_test.cpp)\n  add_subdirectory(\"my tests\")\n  add_subdirectory(\"((\")\nendif()\n# old name_test.cpp\n");
    dir.write("my tests/CMakeLists.txt", "add_executable(u x_test.cpp)\n");
    dir.write("((/CMakeLists.txt", "add_executable(v y_test.cpp)\n");
    dir.write("your tests/CMakeLists.txt", "add_executable(w z_test.cpp)\n");
    const BuildFiles b(dir.path(), {}, {"CMakeLists.txt"});
    for (const std::string f : {"a b_test.cpp", "gr\xC3\xBC\xC3\x9F_test.cpp", "q(1).cpp", "c$d_test.cpp", "my tests/x_test.cpp", "((/y_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Conditional) << f;
    EXPECT_EQ(b.find("old name_test.cpp").kind, Mention::Kind::Commented);
    EXPECT_EQ(b.find("c b_test.cpp").kind, Mention::Kind::Nowhere);
    EXPECT_EQ(b.find("q(2).cpp").kind, Mention::Kind::Nowhere);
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

TEST(BuildFiles, AGlobOverAllFilesOfAVariableDirectoryMeansTheFilesBelow) {
    TempDir d;
    const std::string each = "function(each folder)\n  file(GLOB S \"${folder}/**\")\n  foreach(s ${S})\n    if(s MATCHES cpp)\n      add_executable(x ${s})\n    endif()\n  endforeach()\nendfunction()\n";
    d.write("CMakeLists.txt", "if(DOCS)\n  add_subdirectory(docs)\nendif()\n" + each);
    d.write("docs/CMakeLists.txt", each + "each(${CMAKE_CURRENT_SOURCE_DIR})\n");
    d.write("tools.cmake", each);
    d.write("other/CMakeLists.txt", "file(GLOB S ${DATA}/*.*)\nadd_custom_target(copy COMMAND cp ${S} .)\n");
    BuildFiles b(d.path(), {});
    for (const auto* f : {"docs/a_test.cpp", "docs/more/b_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Conditional) << f;
    EXPECT_EQ(b.find("docs/a_test.cpp").where, "docs/CMakeLists.txt:2");
    for (const auto* f : {"a_test.cpp", "tests/a_test.cpp", "other/a_test.cpp"}) EXPECT_EQ(b.find(f).kind, Mention::Kind::Nowhere) << f;
}

TEST(BuildFiles, SurvivesVeryLongLines) {
    TempDir d;
    const std::string many(1'500'000, 'a');
    std::string names, ifs, parens;
    for (int i = 0; i < 100'000; ++i) names += "old/b_test.cpp ", ifs += "if(", parens += "(";
    d.write("CMakeLists.txt", "add_executable(t a_test.cpp) # " + names + "\nset(X " + many + ")\nset(Y " + many + "${Z}.cpp)\nadd_executable(u c_test.cpp)\n");
    d.write("ifs/CMakeLists.txt", ifs + "\n" + names + "\n");
    d.write("parens/CMakeLists.txt", parens + "\n" + names + "\n" + many + "(" + names + ")\n");
    d.write("open/CMakeLists.txt", "file(GLOB X " + std::string(200'000, '\n') + "include(" + std::string(200'000, '\n'));
    const BuildFiles b(d.path(), {});
    EXPECT_EQ(b.find("a_test.cpp").where, "CMakeLists.txt:1");
    EXPECT_EQ(b.find("c_test.cpp").where, "CMakeLists.txt:4");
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
