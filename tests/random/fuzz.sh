#!/usr/bin/env bash
# Builds fuzz.cpp with Clang and its sanitizers in a directory of its own and runs it.
#   bash fuzz.sh SECONDS [mode...]     needs libclang-rt
set -eu
here=$(cd "$(dirname "$0")" && pwd); src=$here/../../src; seconds=$1; shift
[ $# -gt 0 ] || set -- json scan words dep cmake report log
work=$(mktemp -d); cd "$work"
clang++ -std=c++20 -g -O1 -I"$src" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -o fuzz \
  "$here/fuzz.cpp" "$src"/{build_make,build_ninja,build_vs,buildfiles,json,report,results,run_posix,scan,util}.cpp
mkdir json scan words dep cmake report log
cp "$here"/../results_test.cpp log
cp "$here"/../*.cpp scan
cp "$here/../../action.yml" words
cp "$here/../../CMakeLists.txt" cmake
printf 'a.o: b.h \\\n c\\ d.h\n' > dep/a
# A record that fits the source t.cpp of the target.
printf '{"format": 1, "files": {"t.cpp": "%s"}, "tests": [{"file": "t.cpp", "line": 1, "name": "A.B", "framework": "GoogleTest", "state": "not-compiled", "evidence": "e"}], "notes": ["n"], "skipped": ["d"], "cmake": ["CMakeLists.txt"], "adds": ["*"], "targets": ["t"]}' 9c00ed00c6a34531 | tee json/a > report/a
status=0
for mode; do
  MODE=$mode ./fuzz -max_total_time="$seconds" -max_len=6000 -timeout=20 -rss_limit_mb=2500 -print_final_stats=1 "$mode" > "$mode.log" 2>&1 || { status=1; tail -30 "$mode.log"; }
  echo "$mode: $(grep number_of_executed "$mode.log" || echo stopped)"
done
exit $status
