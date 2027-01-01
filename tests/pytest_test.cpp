// SPDX-License-Identifier: GPL-3.0-or-later
#include "pytest.h"

#include <gtest/gtest.h>

#include <chrono>

#include "report.h"
#include "temp_dir.h"

using namespace rsnr;

namespace {

std::string error(const std::string& xml) {
    try { readPytestResults(xml); } catch (const std::runtime_error& e) { return e.what(); }
    return "";
}

std::string suite(const std::string& cases) { return "<?xml version=\"1.0\" encoding=\"utf-8\"?><testsuites name=\"pytest tests\"><testsuite name=\"pytest\">" + cases + "</testsuite></testsuites>"; }

// Python files and result files written by hand, so no Python is needed.
class Pytest : public ::testing::Test {
protected:
    static std::string ran(const std::string& classname, const std::string& name) { return "<testcase classname=\"" + classname + "\" name=\"" + name + "\" time=\"0.001\" />"; }
    static std::string skipped(const std::string& classname, const std::string& name, const std::string& why) {
        return "<testcase classname=\"" + classname + "\" name=\"" + name + "\"><skipped type=\"pytest.skip\" message=\"" + why + "\">/x.py:1: " + why + "</skipped></testcase>";
    }
    Record record(const std::string& cases, const std::string& rootdir = "") {
        RecordOptions o;
        o.source = dir.path();
        o.pytestRoot = rootdir;
        o.pytest = {results / "results.xml"};
        writeFile(o.pytest[0], suite(cases));
        return makeRecord(o);
    }
    // "test_a.py:3 state evidence" of each test
    static std::string states(const Record& r) {
        std::string s;
        for (const auto& t : r.tests) s += t.file + ":" + std::to_string(t.line) + " " + t.name + " " + stateId(t.state) + "\n";
        return s;
    }
    static std::string evidence(const Record& r, const std::string& name) {
        for (const auto& t : r.tests) if (t.name == name) return std::string(stateId(t.state)) + ": " + t.evidence;
        return "no such test";
    }
    Report report(const std::vector<Record>& records, bool strict = false) {
        std::vector<fs::path> files;
        for (const auto& r : records) {
            files.push_back(results / (std::to_string(files.size()) + ".json"));
            writeFile(files.back(), r.toJson().dump());
        }
        return makeReport({dir.path(), files, {}, strict});
    }

    TempDir dir, other;
    fs::path results = other.path();
};

}  // namespace

TEST(PytestResults, ReadsWhatHappened) {
    const auto r = readPytestResults(suite(
        "<properties><property name=\"a\" value=\"b\"/></properties>"
        "<testcase classname=\"t.test_a.TestB\" name=\"test_c[a&lt;b-&#233;]\" file=\"t/test_a.py\" line=\"3\"><system-out><![CDATA[<skipped/>]]> &lt;x&gt;</system-out></testcase>"
        "<testcase classname=\"t.test_a\" name=\"test_d\"><skipped type=\"pytest.skip\" message=\"no &quot;gpu&quot;\">/t/test_a.py:4: no</skipped></testcase>"
        "<testcase classname=\"t.test_a\" name=\"test_e\"><skipped type=\"pytest.xfail\" message=\"known\" /></testcase>"
        "<testcase classname=\"t.test_a\" name=\"test_f\"><skipped type=\"pytest.xfail\" message=\"[NOTRUN] hangs\" /></testcase>"
        "<testcase classname=\"\" name=\"t.test_g\"><skipped message=\"collection skipped\">('/t/test_g.py', 3, 'Skipped: no numpy (yet)')</skipped></testcase>"
        "<testcase classname=\"\" name=\"t.test_h\"><error message=\"collection failure\">E</error></testcase>"));
    ASSERT_EQ(r.size(), 6u);
    EXPECT_EQ(r[0].classname, "t.test_a.TestB");
    EXPECT_EQ(r[0].name, "test_c[a<b-\xC3\xA9]");
    EXPECT_FALSE(r[0].skipped);
    EXPECT_TRUE(r[1].skipped);
    EXPECT_EQ(r[1].why, "no \"gpu\"");
    EXPECT_FALSE(r[2].skipped);
    EXPECT_TRUE(r[3].skipped);
    EXPECT_EQ(r[4].why, "no numpy (yet)");
    EXPECT_TRUE(r[5].broken);
}

TEST(PytestResults, RefusesWhatIsNotComplete) {
    const std::string good = suite("<testcase classname=\"a\" name=\"b\"></testcase>");
    EXPECT_EQ(error(good), "");
    for (std::size_t n = 0; n < good.size(); ++n) EXPECT_NE(error(good.substr(0, n)), "") << n;
    EXPECT_NE(error("<html></html>"), "");
    EXPECT_NE(error("<!DOCTYPE x [<!ENTITY a \"b\">]>" + good), "");
    EXPECT_NE(error("<testsuite><testcase></testsuite></testcase>"), "");
    EXPECT_NE(error("<testsuite/><testsuite/>"), "");
}

TEST(PytestResults, ManySignsWithoutAnEndTakeNoTime) {
    const auto begin = std::chrono::steady_clock::now();
    EXPECT_EQ(readPytestResults(suite("<testcase classname=\"a\" name=\"&lt;&#x41;&b\">" + std::string(1'000'000, '&') + "</testcase>")).at(0).name, "<A&b");
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(3));
}

TEST(PytestSettings, ReadsEveryFileThatPytestReads) {
    PytestSettings s;
    EXPECT_TRUE(readPytestSettings("pytest.ini", "", s));
    EXPECT_FALSE(readPytestSettings("tox.ini", "[tox]\ntestpaths = a\n", s));
    EXPECT_FALSE(readPytestSettings("pyproject.toml", "[tool.black]\ntestpaths = 'a'\n", s));
    EXPECT_TRUE(s.testpaths.empty());
    EXPECT_TRUE(readPytestSettings("setup.cfg", "[x]\ntestpaths = a\n[tool:pytest]\n# c\ntestpaths =\n  a\n  # c\n  'b c'\naddopts: -m \"not slow\"\n[y]\npython_files = no\n", s));
    EXPECT_EQ(s.testpaths, (std::vector<std::string>{"a", "b c"}));
    EXPECT_EQ(s.options, (std::vector<std::string>{"-m", "not slow"}));
    EXPECT_EQ(s.files, (std::vector<std::string>{"test_*.py", "*_test.py"}));

    const std::vector<std::string> two{"a", "b"};
    for (const std::string text : {"[tool.pytest.ini_options]\ntestpaths = \"a b\"\n", "[ tool . pytest . \"ini_options\" ]\r\ntestpaths = [ # c ]\r\n  'a', \"\"\"b\"\"\",\r\n]\r\n", "[tool]\npytest.ini_options.testpaths = ['a', 'b']", "[tool.pytest]\nx = {y = 1, z = ']'}\ntestpaths = ['a', 'b']"}) {
        PytestSettings t;
        EXPECT_TRUE(readPytestSettings("pyproject.toml", "[project]\ndescription = '''\n[tool.pytest]\ntestpaths = 'no' '''\n" + text, t)) << text;
        EXPECT_EQ(t.testpaths, two) << text;
    }
    PytestSettings t;
    EXPECT_TRUE(readPytestSettings("pytest.toml", "[pytest]\ntestpaths = ['a', 'b']", t));
    EXPECT_EQ(t.testpaths, two);
}

TEST(PytestSettings, AnEmptyTableIsNoneForPytest) {
    PytestSettings s;
    EXPECT_FALSE(readPytestSettings("pyproject.toml", "[tool.pytest]\n[tool.other]\ntestpaths = ['a']\n", s));
    EXPECT_TRUE(readPytestSettings("pyproject.toml", "[tool.pytest.ini_options]\n", s));
    EXPECT_TRUE(readPytestSettings("pyproject.toml", "[tool.pytest]\ntestpaths = ['b']\n", s));
    EXPECT_EQ(s.testpaths, std::vector<std::string>{"b"});
}

TEST(PytestSettings, MatchesNamesLikePython) {
    for (const char* yes : {"test_*.py", "*_a.py", "[s-u]est_?.py", "[!a]*", "*[]a].py", "*"}) EXPECT_TRUE(fileNameMatch(yes, "test_a.py")) << yes;
    for (const char* no : {"test_", "*_b.py", "[!t]*", "test_[b-z].py", "", "test_a.py?"}) EXPECT_FALSE(fileNameMatch(no, "test_a.py")) << no;
    EXPECT_TRUE(fileNameMatch("a[b", "a[b"));
}

TEST_F(Pytest, FindsTestsInNoResult) {
    dir.write("tests/test_a.py", "def test_one(): pass\ndef test_two(): pass\nclass TestC:\n    def test_three(self): pass\ndef helper(): pass\n");
    dir.write("tests/test_b.py", "def test_four(): pass\n");
    const auto r = record(ran("tests.test_a", "test_one[x::y]") + skipped("tests.test_a.TestC", "test_three", "no gpu"));
    EXPECT_EQ(states(r), "tests/test_a.py:1 test_one runs\ntests/test_a.py:2 test_two not-selected\ntests/test_a.py:4 TestC::test_three skipped\ntests/test_b.py:1 test_four not-read\n");
    EXPECT_EQ(evidence(r, "TestC::test_three"), "skipped: pytest skipped it: no gpu");

    const auto out = report({r});
    EXPECT_EQ(out.inSource, 4u);
    EXPECT_EQ(out.seen, 1u);
    EXPECT_EQ(out.findings(), 2u);
    EXPECT_EQ(out.exitCode(), 1);
    EXPECT_NE(asText(out, false).find("2 tests not in any recorded run."), std::string::npos);

    // Another job has the rest.
    const auto both = report({r, record(ran("tests.test_a", "test_two") + ran("tests.test_b", "test_four") + ran("tests.test_a.TestC", "test_three"))});
    EXPECT_EQ(both.exitCode(), 0);
    EXPECT_EQ(both.seen, 4u);
}

TEST_F(Pytest, OnlyTheLastOfTwoTestsWithTheSameNameExists) {
    dir.write("test_a.py", "import sys\ndef test_a(): pass\ndef test_a(): pass\nclass TestB:\n    def test_c(self): pass\n    def test_c(self): pass\nclass TestB:\n    def test_d(self): pass\nif sys.platform == 'win32':\n    def test_e(): pass\nelse:\n    def test_e(): pass\n");
    const auto r = record(ran("test_a", "test_a") + ran("test_a.TestB", "test_d") + ran("test_a", "test_e"));
    EXPECT_EQ(states(r), "test_a.py:2 test_a replaced\ntest_a.py:3 test_a runs\ntest_a.py:5 TestB::test_c replaced\ntest_a.py:6 TestB::test_c replaced\ntest_a.py:8 TestB::test_d runs\ntest_a.py:10 test_e runs\ntest_a.py:12 test_e runs\n");
    EXPECT_EQ(evidence(r, "test_a"), "replaced: line 3 defines test_a again");
}

TEST_F(Pytest, KnowsWhichClassesPytestCollects) {
    dir.write("test_a.py", "import unittest\nclass TestA:\n    def __init__(self): pass\n    def test_a(self): pass\nclass BTests:\n    def test_b(self): pass\nclass C(unittest.TestCase):\n    def test_c(self): pass\nclass D(C):\n    def __init__(self): pass\n    def testd(self): pass\nclass TestE:\n    __test__ = False\n    def test_e(self): pass\ndef test_f(): pass\n");
    const auto r = record(ran("test_a.C", "test_c") + ran("test_a", "test_f") + ran("test_a.D", "test_c"));
    EXPECT_EQ(states(r), "test_a.py:4 TestA::test_a class-not-collected\ntest_a.py:6 BTests::test_b class-not-collected\ntest_a.py:8 C::test_c runs\ntest_a.py:11 D::testd not-selected\ntest_a.py:14 TestE::test_e off\ntest_a.py:15 test_f runs\n");
    EXPECT_EQ(evidence(r, "TestA::test_a"), "class-not-collected: class TestA has __init__(), so pytest does not collect it");
    EXPECT_EQ(evidence(r, "BTests::test_b"), "class-not-collected: pytest collects Test* and children of unittest.TestCase, not a class named BTests");
}

TEST_F(Pytest, FollowsClassesAndFunctionsFromOtherFiles) {
    dir.write("tests/base.py", "class Base:\n    def test_a(self): pass\n    def test_b(self): raise NotImplementedError\ndef test_c(): pass\ndef test_d(): pass\n");
    dir.write("tests/test_x.py", "from .base import Base as B, test_c\nimport tests.base as base\nclass TestX(B):\n    def test_b(self): pass\nclass TestY(base.Base[int], x=1): pass\n");
    dir.write("tests/test_y.py", "from tests.base import *\n");
    // TestX brings a test_b of its own, but TestY does not.
    EXPECT_EQ(states(record(ran("tests.test_x.TestX", "test_a") + ran("tests.test_x.TestX", "test_b") + ran("tests.test_x", "test_c") + ran("tests.test_y", "test_d"))),
              "tests/base.py:2 Base::test_a runs\ntests/base.py:3 Base::test_b not-selected\ntests/base.py:4 test_c runs\ntests/base.py:5 test_d runs\ntests/test_x.py:4 TestX::test_b runs\n");
    const auto r = record(ran("tests.test_x.TestY", "test_b"));
    EXPECT_EQ(states(r).substr(0, 76), "tests/base.py:2 Base::test_a not-selected\ntests/base.py:3 Base::test_b runs\n");
    EXPECT_EQ(evidence(r, "Base::test_a"), "not-selected: a class in tests/test_x.py has it from here, but no result has it");
    // An abstract function that every child replaces is no test.
    dir.write("tests/base.py", "");
    dir.write("tests/test_x.py", "class Base:\n    def test_a(self): raise NotImplementedError\nclass TestX(Base):\n    def test_a(self): pass\n");
    EXPECT_EQ(states(record(ran("tests.test_x.TestX", "test_a"))), "tests/test_x.py:2 Base::test_a other-name\ntests/test_x.py:4 TestX::test_a runs\n");
}

TEST_F(Pytest, ABaseIsTheClassThatHasTheNameAtThatLine) {
    dir.write("test_a.py", "class Base:\n    def test_a(self): pass\nclass TestB(Base): pass\nclass Base:\n    def test_a(self): pass\nclass TestC(Base): pass\ndel Base\n");
    EXPECT_EQ(states(record(ran("test_a.TestB", "test_a"))), "test_a.py:2 Base::test_a runs\ntest_a.py:5 Base::test_a not-selected\n");
    dir.write("test_b.py", "from test_a import *\n");
    EXPECT_THROW(record(ran("test_b.Base", "test_a")), CannotCheck);  // there is no such name any more
}

TEST_F(Pytest, SettingsLeaveFilesOut) {
    dir.write("pyproject.toml", "[tool.pytest.ini_options]\ntestpaths = ['tests']\naddopts = \"-m 'not slow' --ignore=tests/old\"\nnorecursedirs = ['data']\n");
    dir.write("tests/conftest.py", "collect_ignore = ['test_py2.py']\n");
    for (const char* f : {"tests/test_a.py", "tests/test_py2.py", "tests/old/test_b.py", "tests/data/test_c.py", "bench/test_d.py", "tests/test_e.py"}) dir.write(f, "import pytest\ndef test_x(): pass\n@pytest.mark.slow\ndef test_y(): pass\n");
    dir.write("tests/checks.py", "def test_z(): pass\n");
    const auto r = record(ran("tests.test_a", "test_x"));
    std::map<std::string, std::string> why;
    for (const auto& t : r.tests) why[t.file] = std::string(stateId(t.state)) + " " + t.evidence;
    EXPECT_EQ(why["tests/test_a.py"], "not-selected marked slow, and addopts in pyproject.toml has -m \"not slow\"");
    EXPECT_EQ(why["tests/test_py2.py"], "left-out collect_ignore in tests/conftest.py names tests/test_py2.py");
    EXPECT_EQ(why["tests/old/test_b.py"], "left-out addopts in pyproject.toml has --ignore=tests/old");
    EXPECT_EQ(why["tests/data/test_c.py"], "left-out norecursedirs in pyproject.toml has data");
    EXPECT_EQ(why["bench/test_d.py"], "left-out testpaths in pyproject.toml has only tests");
    EXPECT_EQ(why["tests/test_e.py"], "not-read marked slow, and addopts in pyproject.toml has -m \"not slow\"");
    const auto out = report({r});
    EXPECT_EQ(out.findings(), 3u);
    EXPECT_EQ(out.count(Cause::LeftOut), 8u);
    EXPECT_EQ(report({r}, true).findings(), 11u);
    ASSERT_EQ(out.notes.size(), 1u);
    EXPECT_EQ(out.notes[0], "one file has test functions, but pytest does not read it, because its name fits none of test_*.py *_test.py: tests/checks.py");
}

TEST_F(Pytest, OtherWordsInAConftestLeaveNothingOut) {
    dir.write("conftest.py", "import os\nHERE = os.path.dirname(__file__)\ncollect_ignore = ['setup.py', 'lib/test_a.py', f\"{HERE}/lib/test_b.py\", 'old/']  # don't\ncollect_ignore_glob = [\"*_py2.py\"]\nsys.path.insert(0, 'src/testsupport')\nDATA = 'files/test_d.pyc'\n");
    for (const char* f : {"test/test_c.py", "test/test_d.py", "test/test_a.py", "lib/test_a.py", "lib/test_b.py", "old/test_e.py", "lib/test_f_py2.py", "test_x.py"}) dir.write(f, "def test_x(): pass\n");
    dir.write("test/conftest.py", "import glob\ncollect_ignore = ['setup.py']\nFILES = glob.glob('*')\n");
    const auto r = record(ran("test_x", "test_x"));
    EXPECT_EQ(states(r), "lib/test_a.py:1 test_x left-out\nlib/test_b.py:1 test_x left-out\nlib/test_f_py2.py:1 test_x left-out\nold/test_e.py:1 test_x left-out\n"
                         "test/test_a.py:1 test_x not-read\ntest/test_c.py:1 test_x not-read\ntest/test_d.py:1 test_x not-read\ntest_x.py:1 test_x runs\n");
    EXPECT_EQ(r.tests[2].evidence, "collect_ignore in conftest.py names lib/test_f_py2.py");
}

// pytest compares them with the whole path, so a "*/" also stands for the directories above the source.
TEST_F(Pytest, PatternsWithASlashCountFromTheTopOfTheDisk) {
    dir.write("pytest.ini", "[pytest]\nnorecursedirs = */old */x/new\npython_files = */checks/*.py test_*.py\n");
    for (const char* f : {"old/test_a.py", "new/test_b.py", "checks/c.py", "test_d.py"}) dir.write(f, "def test_x(): pass\n");
    EXPECT_EQ(states(record(ran("test_d", "test_x"))), "checks/c.py:1 test_x not-read\nnew/test_b.py:1 test_x not-read\nold/test_a.py:1 test_x left-out\ntest_d.py:1 test_x runs\n");
}

TEST_F(Pytest, NoClassFitsAnEmptySetting) {
    dir.write("pytest.ini", "[pytest]\npython_classes =\n");
    dir.write("test_a.py", "class TestA:\n    def test_a(self): pass\ndef test_b(): pass\n");
    EXPECT_EQ(evidence(record(ran("test_a", "test_b")), "TestA::test_a"), "class-not-collected: pytest collects only children of unittest.TestCase, not a class named TestA");
}

TEST_F(Pytest, NamesWhatAClassTakesFromItsBase) {
    dir.write("base.py", "class Base:\n    __test__ = False\n    def test_a(self): pass\n");
    dir.write("test_a.py", "from base import Base\nimport dataclasses\nclass TestA(Base):\n    def test_b(self): pass\nclass TestB(Base):\n    __test__ = True\n    def test_c(self): pass\n"
                           "@dataclasses.dataclass\nclass TestD:\n    def test_d(self): pass\nclass TestE:\n    def __init__(self): pass\n    def test_e(self): pass\nclass TestF(TestE): pass\n"
                           "@dataclasses.dataclass(init=False)\nclass TestG:\n    def test_g(self): pass\n");
    const auto r = record(ran("test_a.TestB", "test_a") + ran("test_a.TestB", "test_c") + ran("test_a.TestG", "test_g"));
    EXPECT_EQ(evidence(r, "Base::test_a"), "runs: in the results of pytest");
    EXPECT_EQ(evidence(r, "TestA::test_b"), "class-not-collected: class TestA takes __test__ = False from Base in base.py, so pytest does not collect it");
    EXPECT_EQ(evidence(r, "TestD::test_d"), "class-not-collected: class TestD has __init__() from @dataclasses.dataclass, so pytest does not collect it");
    EXPECT_EQ(evidence(r, "TestE::test_e"), "class-not-collected: class TestE has __init__(), so pytest does not collect it");
    EXPECT_EQ(evidence(r, "TestG::test_g"), "runs: in the results of pytest");
}

TEST_F(Pytest, ABaseThatIsOffIsLostIfNoChildRanIt) {
    dir.write("base.py", "class Base:\n    __test__ = False\n    def test_a(self): pass\n    def test_b(self): pass\nclass Mine(Base):\n    def test_b(self): pass\n");
    dir.write("test_a.py", "from base import Base\nclass TestA(Base):\n    __test__ = True\n");
    dir.write("test_b.py", "def test_x(): pass\n");
    EXPECT_EQ(evidence(record(ran("test_b", "test_x")), "Base::test_a"), "not-read: a class in test_a.py has it from here, and no result names a test of that file");
    // One child brings its own test_b, and the other has the one of the base.
    EXPECT_EQ(evidence(record(ran("test_b", "test_x")), "Base::test_b"), "not-read: a class in test_a.py has it from here, and no result names a test of that file");
    dir.write("test_a.py", "from base import Base\nclass TestA(Base): pass\n");
    EXPECT_EQ(evidence(record(ran("test_b", "test_x")), "Base::test_a"), "class-not-collected: class TestA takes __test__ = False from Base in base.py, so pytest does not collect it");
    // The file of the child skips itself.
    dir.write("test_a.py", "from base import Base\nclass TestA(Base):\n    __test__ = True\n");
    EXPECT_EQ(evidence(record(ran("test_b", "test_x") + "<testcase classname=\"\" name=\"test_a\"><skipped message=\"collection skipped\">('a', 1, 'Skipped: no gpu')</skipped></testcase>"), "Base::test_a"),
              "skipped: pytest skipped the whole file test_a.py: no gpu");
}

TEST_F(Pytest, NothingInAFileThatIsLeftOutFailsTheRun) {
    dir.write("pytest.ini", "[pytest]\ntestpaths = a* ./d\nnorecursedirs = old\n");
    dir.write("a1/old/test_a.py", "class Helper:\n    def test_a(self): pass\ndef test_b(): pass\ndef test_b(): pass\n");
    dir.write("a1/test_c.py", "def test_x(): pass\n");
    dir.write("d/test_d.py", "def test_x(): pass\n");
    EXPECT_EQ(states(record(ran("a1.test_c", "test_x") + ran("d.test_d", "test_x"))), "a1/old/test_a.py:2 Helper::test_a left-out\na1/old/test_a.py:3 test_b left-out\na1/old/test_a.py:4 test_b left-out\na1/test_c.py:1 test_x runs\nd/test_d.py:1 test_x runs\n");
    // A star in testpaths stays in one directory, and --ignore has none at all.
    dir.write("pytest.ini", "[pytest]\ntestpaths = a*/c **/d\naddopts = --ignore=a*\n");
    dir.write("a1/b/c/test_e.py", "def test_x(): pass\n");
    EXPECT_EQ(evidence(record(ran("d.test_d", "test_x")), "Helper::test_a"), "left-out: testpaths in pytest.ini has only a*/c **/d");
    std::filesystem::remove_all(dir.path() / "a1/old");
    std::filesystem::remove_all(dir.path() / "a1/test_c.py");
    EXPECT_EQ(states(record(ran("d.test_d", "test_x"))), "a1/b/c/test_e.py:1 test_x left-out\nd/test_d.py:1 test_x runs\n");
}

// The settings of one directory call check_a() a test, and those of the other do not.
TEST_F(Pytest, JobsMayReadDifferentSettings) {
    dir.write("sub/pytest.ini", "[pytest]\npython_functions = check_\n");
    dir.write("sub/test_a.py", "def check_a(): pass\n");
    dir.write("test_b.py", "def test_b(): pass\n");
    const auto top = record(ran("test_b", "test_b")), sub = record(ran("test_a", "check_a"), "sub");
    EXPECT_EQ(report({top, sub}).findings(), 0u);
    EXPECT_EQ(report({sub, top}).exitCode(), 0);
}

TEST_F(Pytest, AWholeFileThatSkipsItself) {
    dir.write("test_a.py", "def test_x(): pass\n");
    dir.write("test_b.py", "def test_x(): pass\n");
    dir.write("test_c.py", "def test_x(): pass\n");
    const auto r = record(ran("test_c", "test_x") + "<testcase classname=\"\" name=\"test_a\"><skipped message=\"collection skipped\">('a', 1, 'Skipped: no numpy')</skipped></testcase><testcase classname=\"\" name=\"test_b\"><error message=\"collection failure\">x</error></testcase>");
    ASSERT_EQ(r.tests.size(), 3u);
    EXPECT_EQ(r.tests[0].evidence, "pytest skipped the whole file: no numpy");
    EXPECT_EQ(r.tests[0].state, State::Skipped);
    EXPECT_EQ(r.tests[1].evidence, "pytest could not import the file");
}

TEST_F(Pytest, ADoctestIsNoTestOfTheFile) {
    dir.write("a.py", "def test_next(): pass\n");
    dir.write("test_b.py", "def test_x(): pass\n");
    EXPECT_EQ(states(record(ran("a", "a.test_next") + ran("test_b", "test_x"))), "a.py:1 test_next other-name\ntest_b.py:1 test_x runs\n");
}

TEST_F(Pytest, ADirectoryIsNoFileWithTheSameName) {
    dir.write("pytest.ini", "[pytest]\ntestpaths = tests\npython_files = test_*.py tests.py\n");
    dir.write("tests.py", "def test_x(): pass\n");
    dir.write("tests/test_a.py", "def test_x(): pass\n");
    EXPECT_EQ(states(record(ran("tests.test_a", "test_x"))), "tests.py:1 test_x left-out\ntests/test_a.py:1 test_x runs\n");
    // A plugin made this one.
    EXPECT_EQ(states(record(ran("tests.test_a", "test_x") + ran("tests.TestMade", "test_y"))), "tests.py:1 test_x not-selected\ntests/test_a.py:1 test_x runs\n");
}

TEST_F(Pytest, StopsIfPytestDid) {
    dir.write("test_a.py", "def test_x(): pass\n");
    dir.write("test_b.py", "def test_x(): pass\n");
    EXPECT_THROW(record("<testcase classname=\"\" name=\"test_b\"><error message=\"collection failure\">x</error></testcase>"), CannotCheck);
    // Another run went on after the error, and in this one only a file skipped itself.
    RecordOptions o;
    o.source = dir.path();
    o.pytest = {results / "1.xml", results / "2.xml"};
    writeFile(o.pytest[0], suite("<testcase classname=\"\" name=\"test_b\"><error message=\"collection failure\">x</error></testcase>" + ran("test_a", "test_x")));
    dir.write("test_c.py", "def test_x(): pass\n");
    writeFile(o.pytest[1], suite("<testcase classname=\"\" name=\"test_c\"><skipped message=\"collection skipped\">('c', 1, 'Skipped: no')</skipped></testcase>"));
    EXPECT_EQ(states(makeRecord(o)), "test_a.py:1 test_x runs\ntest_b.py:1 test_x not-selected\ntest_c.py:1 test_x skipped\n");
}

TEST_F(Pytest, FindsTheDirectoryThatNamesAreRelativeTo) {
    for (const char* f : {"a/tests/test_x.py", "b/tests/test_x.py"}) dir.write(f, "def test_x(): pass\n");
    dir.write("b/tests/test_y.py", "def test_y(): pass\n");
    // Only b has both.
    EXPECT_EQ(states(record(ran("tests.test_x", "test_x") + ran("tests.test_y", "test_y"))), "a/tests/test_x.py:1 test_x not-read\nb/tests/test_x.py:1 test_x runs\nb/tests/test_y.py:1 test_y runs\n");
    EXPECT_THROW(record(ran("tests.test_x", "test_x")), CannotCheck);
    EXPECT_EQ(states(record(ran("tests.test_x", "test_x"), "a")).substr(0, 32), "a/tests/test_x.py:1 test_x runs\n");
    EXPECT_EQ(states(record(ran("tests.test_x", "test_x"), (dir.path() / "a").string())).substr(0, 32), "a/tests/test_x.py:1 test_x runs\n");
    EXPECT_THROW(record(ran("tests.test_x", "test_x"), "c"), CannotCheck);
    // Installed, or with --junitprefix.
    EXPECT_NE(states(record(ran("site-packages.b.tests.test_y", "test_y"))).find("b/tests/test_y.py:1 test_y runs"), std::string::npos);
}

TEST_F(Pytest, StopsIfNothingFits) {
    dir.write("test_a.py", "def test_x(): pass\n");
    EXPECT_THROW(record(ran("tests.test_b", "test_x")), CannotCheck);
    EXPECT_THROW(record(""), CannotCheck);
    const auto r = record(ran("test_a", "test_x") + ran("test_a", "test_made"));
    ASSERT_EQ(r.notes.size(), 1u);
    EXPECT_NE(r.notes[0].find("1 of 2 results"), std::string::npos);
}

TEST_F(Pytest, RunsAndBuildsStandNextToEachOther) {
    dir.write("test_a.py", "def test_x(): pass\n");
    dir.write("t.cpp", "#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    Record cpp;
    cpp.job = "cpp";
    cpp.hashes["t.cpp"] = textHash("#include <gtest/gtest.h>\nTEST(A, B) {}\n");
    cpp.tests.push_back({"t.cpp", 2, "A.B", Framework::GoogleTest, State::Runs, "e"});
    const auto out = report({record(ran("test_a", "test_x")), cpp});
    EXPECT_EQ(out.seen, 2u);
    EXPECT_EQ(out.exitCode(), 0);
    EXPECT_NE(asText(out, false).find("2 recorded jobs"), std::string::npos);
}

TEST_F(Pytest, FollowsAnImportToTheRightOfTwoFiles) {
    for (const char* f : {"a/base.py", "b/base.py", "b/c/base.py"}) dir.write(f, "class Base:\n    def test_a(self): pass\n");
    dir.write("test_x.py", "from a.base import Base\nclass TestX(Base): pass\n");
    dir.write("b/c/test_y.py", "from ..base import Base\nclass TestY(Base): pass\n");
    dir.write("b/c/test_z.py", "from . import base as other\nclass TestZ(other.Base): pass\n");
    auto ranIn = [&](const std::string& cases) {
        std::string s;
        for (const auto& t : record(cases).tests) if (t.state == State::Runs) s += t.file + " ";
        return s;
    };
    EXPECT_EQ(ranIn(ran("test_x.TestX", "test_a")), "a/base.py ");
    EXPECT_EQ(ranIn(ran("b.c.test_y.TestY", "test_a")), "b/base.py ");
    EXPECT_EQ(ranIn(ran("b.c.test_z.TestZ", "test_a")), "b/c/base.py ");
}

TEST_F(Pytest, EndsWithImportsAndClassesInCircles) {
    // Each file could mean any of the others.
    for (int i = 0; i < 30; ++i) dir.write("d" + std::to_string(i) + "/utils.py", "from utils import *\nfrom x.utils import *\nclass A(B): pass\nclass B(A): pass\n");
    // Many ways lead to the top.
    std::string text = "from utils import *\nclass C0(A):\n    def test_a(self): pass\nclass D0(C0): pass\n";
    for (int i = 1; i < 60; ++i) text += "class C" + std::to_string(i) + "(C" + std::to_string(i - 1) + ", D" + std::to_string(i - 1) + "): pass\nclass D" + std::to_string(i) + "(C" + std::to_string(i - 1) + ", D" + std::to_string(i - 1) + "): pass\n";
    dir.write("test_a.py", text + "class TestE(C59, D59): pass\n");
    EXPECT_EQ(states(record(ran("test_a.TestE", "test_a") + ran("test_a.TestE", "test_none"))), "test_a.py:3 C0::test_a runs\n");
}

TEST_F(Pytest, TheProgramCountsOnlyTests) {
    dir.write("tests/test_a.py", "def test_x(): pass\ndef test_y(): pass\n");
    dir.write("tests/tool.py", "def test_z(): pass\n");
    writeFile(results / "r.xml", suite(ran("tests.test_a", "test_x")));
    const auto r = run({RSNR_PROGRAM, "record", "--source", dir.path().string(), "--pytest", (results / "r.xml").string(), "-o", (results / "r.json").string()}, results);
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(trim(r.out), "recorded 2 tests, 1 of them in this run");
    for (const std::vector<std::string>& wrong : std::vector<std::vector<std::string>>{{"--log", "x"}, {"--timeout", "3"}}) {
        std::vector<std::string> a{RSNR_PROGRAM, "record", "--pytest", (results / "r.xml").string(), "-o", (results / "r.json").string()};
        a.insert(a.end(), wrong.begin(), wrong.end());
        EXPECT_EQ(run(a, results).code, 2);
    }
    EXPECT_EQ(run({RSNR_PROGRAM, "record", "--build", ".", "--rootdir", ".", "-o", (results / "r.json").string()}, results).code, 2);
}
