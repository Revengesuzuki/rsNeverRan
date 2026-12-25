# Plan

rsNeverRan compares the GoogleTest and Catch2 tests written in a repository with the tests its CI builds contain. It needs no earlier report to compare against, so it can find a test that has been missing since the day it was written.

## How it works

`record` looks at one finished build. It asks Ninja which files the compiler read, asks each test binary to list its tests, and asks CTest what it would start. `report` merges the records of all CI jobs and lists the tests that none of them contains.

One build is not enough evidence. In a trial on 17 projects, a plain comparison with a single Linux build gave 626 differences. Most of the ones checked by hand were for another system, processor or C++ version. That is why records are merged, and why a test behind `#if` or a CMake condition is listed but does not fail the run unless `--strict` is given.

## Rules

- A build that cannot be shown to be finished gives exit code 2 and no record.
- The wording is "not in any recorded build". The tool cannot know what runs elsewhere.
- Each finding names a file, a line and the place its cause was read from.
- Tests that could not be checked are counted and never reported as fine.
- Problems found in other projects are not named in this repository.

## Causes, in the order they are looked at

1. No build file names the source file, or it is commented out.
2. The target exists but was not built.
3. The test is in a binary that CTest does not start.
4. The object was compiled, but the linker left it out.
5. `#if` or a CMake condition removed it.
6. It is switched off with `DISABLED_`, a hidden tag or a CTest property.

An uninstantiated `TEST_P` gets no cause of its own, because GoogleTest already fails on it.

## Dates

| Until | Work |
|---|---|
| 28 Dec 2026 | Plan, licence, project skeleton |
| 3 Jan 2027 | Source reader and `record` |
| 10 Jan 2027 | `report`, GitHub Action, first working version |
| 20 Jan 2027 | macOS and Windows trials, false alarms measured on at least 20 projects |
| 23 Jan 2027 | Audit and bug fixes only from the 21st, last version ready |

Goal for the field test: at least 90% of the findings checked by hand are real.

First trial, 25 December: 30 projects, 65 builds, 84 findings, all real. That was after fixing the rules on the same projects; the first pass had 15 false alarms, and 39 more from a half-built project.

Second trial, the same day, on 39 other projects with the options from their own CI files: 60 builds. The first pass had 712 findings, 645 of them false (one project with versioned programs, one with file names put together in a loop). After the two fixes there are 67, all real.

Missed tests: 193 cases made on purpose in 15 projects of the second trial, none unnoticed after one fix (4 before it), 1 listed with the wrong cause. 402 test files known from Git history to have been forgotten: 230 reported, 172 listed because another build system names them. The numbers and what they do not show are in the README.

## State and next steps

0.2.0 is out (25 December). 70 tests pass on Linux with GCC and Clang, on macOS, and on Windows with Visual C++ and MinGW.

1. Makefile generators. `record` gets everything from Ninja (`-t deps`, `-t query`, `-n`), so this needs a second source for the same facts: `compiler_depend.internal`, `link.txt` and `make -n`. Most projects in the trial do not use Ninja in CI and would have to add `-G Ninja` first.
2. Ninja Multi-Config. Common on Windows.
3. A record on a real Windows project. So far only the test suite and this repository were recorded there.
4. doctest and Boost.Test, if time is left. Bazel and Meson are not planned.
5. From 21 January only audit and bug fixes.

How the trials were run: clone a project, copy the configure options of its Linux jobs, add `-G Ninja`, build all of it, `record` each build, `report` them together, then check every reported file by hand with grep over the build files and `git log -S`. A build with one failing file gives no record, so check the build log first. Names and findings stay out of this repository.

How missed tests were made: a script edits the CMake list, moves one source file into a static library with `cmake_language(DEFER)`, removes lines from the generated CTest files, sets `EXCLUDE_FROM_ALL`, or wraps a test in `#ifdef`. It then checks that the test is really gone before it counts the answer.

Windows without a runner: Wine 9 with the Windows builds of CMake and Ninja and with w64devkit runs the whole test suite. Wine needs a clean environment (`env -i`), or it crashes at the start.

## Small decisions

- Vendored directories and git submodules are skipped by name. The report prints what was skipped.
- A test is matched by file and line first. Two tests with the same name in different files are two tests.
- If CTest lists nothing, the CTest check is skipped and the report says so.
- Actions run by hand and on pull requests only. A run by hand takes one system, because macOS and Windows minutes cost more.
- A project that calls `enable_testing()` and registers nothing gets exit code 2. One of 39 projects does this and starts its test program itself; it needs `--direct`. The other choice, to say nothing, hid a missing `add_test` in every project with a single test program.
- A target name is not a mention of a source file. Only commands the project defines itself, `set`, `list` and `foreach` can turn a bare word into one.
- A glob whose files go only to a custom target (clang-format, cppcheck) is not a mention.
- The tool runs a binary only if it links an object that contains tests, and only to list them.
