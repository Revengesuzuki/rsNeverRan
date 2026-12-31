#!/usr/bin/env bash
# Builds fuzz.cpp with Clang and its sanitizers in a directory of its own and runs it.
#   bash fuzz.sh SECONDS [mode...]     needs libclang-rt
set -eu
here=$(cd "$(dirname "$0")" && pwd); src=$here/../../src; seconds=$1; shift
[ $# -gt 0 ] || set -- json scan words dep cmake report log gcov python pytest
work=$(mktemp -d); cd "$work"
clang++ -std=c++20 -g -O1 -I"$src" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -o fuzz \
  "$here/fuzz.cpp" "$src"/{build_make,build_ninja,build_vs,buildfiles,coverage,json,pytest,python,python_tests,report,results,run_posix,scan,util}.cpp
mkdir json scan words dep cmake report log gcov python pytest
cp "$here"/../results_test.cpp log
cp "$here"/../*.cpp scan
cp "$here/../../action.yml" words
cp "$here/../../CMakeLists.txt" cmake
printf 'a.o: b.h \\\n c\\ d.h\n' > dep/a
printf 't.gcno:cannot open notes file\n' > gcov/b
printf '        -:    0:Source:t.cpp\n        -:    0:Working directory:/b\n        -:    1:#include <x>\n       2*:    2:TEST(A, B) {\n    #####:    3:  EXPECT_TRUE(a);\n------------------\n_ZN1AIiE1bEv:\n    =====:    3:  EXPECT_TRUE(a);\n' > gcov/a
printf 'TEST(A, B) {\n  EXPECT_TRUE(a);\n  if (b)\n    EXPECT_EQ(c, "::error::|");\n}\n' > t.cpp
# A record that fits the source t.cpp of the target.
printf '{"format": 1, "files": {"t.cpp": "%s"}, "tests": [{"file": "t.cpp", "line": 1, "name": "A.B", "framework": "GoogleTest", "state": "runs", "evidence": "e"}], "checks": {"t.cpp": {"reached": [2], "missed": [4]}}, "notes": ["n"], "skipped": ["d"], "cmake": ["CMakeLists.txt"], "adds": ["*"], "targets": ["t"]}' f7e33641faa65949 | tee json/a > report/a
cp "$here"/*.py python
printf 'class A(B[int], x=1):\n  @c.d("")\n  async def test_a(self): pass\n  __test__ = False\nfrom .a import (b as c, d)\ndel A\nx = f"{y:{z}}"\n' > python/a
printf '[tool.pytest.ini_options]\ntestpaths = ["a", "[b]*"]\naddopts = "-m x --ignore=b"\npython_files = "test_*.py"\n@@<?xml version="1.0"?><testsuites><testsuite><testcase classname="a.test_a.TestA" name="test_a[1]"><skipped type="pytest.skip" message="&lt;b&#10;">c</skipped></testcase><testcase classname="test_b.TestB" name="test_c"/><testcase classname="" name="a.test_a"><error message="collection failure"/></testcase></testsuite></testsuites>@@import x\nclass TestA(TestA, x.Y):\n  def test_a(self): pass\n  def test_c(self): pass\nclass TestA(TestA): pass\n' > pytest/a
status=0
for mode; do
  MODE=$mode ./fuzz -max_total_time="$seconds" -max_len=6000 -timeout=20 -rss_limit_mb=2500 -print_final_stats=1 "$mode" > "$mode.log" 2>&1 || { status=1; tail -30 "$mode.log"; }
  echo "$mode: $(grep number_of_executed "$mode.log" || echo stopped)"
done
exit $status
