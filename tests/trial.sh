#!/usr/bin/env bash
# Builds each project of $PROJECTS with every generator and compares what was recorded.
#   PROJECTS='owner/name -DOPTION=ON; owner/other' tests/trial.sh path/to/rsneverran [generator...]
set -u
tool=$(realpath "$1"); shift
[ $# -gt 0 ] || set -- "Ninja" "NMake Makefiles" "Ninja Multi-Config"
work=$(mktemp -d); cd "$work" || exit 2
failed=0
IFS=';' read -ra projects <<< "$PROJECTS"
for project in "${projects[@]}"; do
  read -ra options <<< "$project"
  name=${options[0]}
  echo "::group::$name"
  rm -rf src; git clone -q --depth 1 --recurse-submodules --shallow-submodules "https://github.com/$name" src || { failed=1; continue; }
  records=()
  for generator in "$@"; do
    rm -rf build
    file="${name//\//_}-${generator// /_}"
    cmake -S src -B build -G "$generator" -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON "${options[@]:1}" > "$file.log" 2>&1 &&
      cmake --build build --config Debug >> "$file.log" 2>&1 || { echo "$generator: build failed"; grep -m5 -iE "error" "$file.log"; failed=1; continue; }
    echo "$generator: $("$tool" record --build build --source src --job "$generator" -o "$file.json" 2>&1)"
    [ -f "$file.json" ] && records+=("$file.json")
  done
  echo "::endgroup::"
  [ ${#records[@]} -gt 0 ] || { failed=1; continue; }
  "$tool" report --source src "${records[0]}"
  "$(command -v python || command -v python3)" - "${records[@]}" <<'PY' || failed=1
import json, sys
states = [{(t["file"], t["line"], t["name"]): t["state"] for t in json.load(open(f, encoding="utf-8"))["tests"]} for f in sys.argv[1:]]
different = [k for k in states[0] if any(s.get(k) != states[0][k] for s in states[1:])]
print(f"{len(states)} records, {len(states[0])} tests, {len(different)} with different results", *different[:9], sep="\n  ")
sys.exit(bool(different))
PY
done
exit $failed
