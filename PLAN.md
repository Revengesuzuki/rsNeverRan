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

Result on 25 December: 30 projects, 65 builds, 84 findings, all real. That is after fixing the rules on the same projects; the first pass had 15 false alarms, and 39 more from a half-built project. The configurations were made for the trial, not taken from the projects' CI. Three rules changed because of it: files that another source includes follow that source, globs in CMake files that were never read count as a condition, and a test that CTest registers but cannot find means the build is unfinished.

## State and next steps

0.1.0 is out (25 December). 48 tests pass on Linux with GCC and Clang, with the sanitizers, and on macOS.

1. Measure missed tests. The field test only checked what was reported. Take a test out of a project's CMake list, or make the linker drop it, and see if the tool notices.
2. Repeat the field test on projects that were not used before, with configurations copied from the projects' own CI files.
3. Windows: `src/util.cpp` starts programs with fork and exec, and object files have other symbol names. Try it locally with a cross compiler before spending runner minutes.
4. Makefile generators, if the first three leave time. Then Ninja Multi-Config, doctest and Boost.Test. Bazel and Meson are not planned.

How the field test was run: clone a project, configure it with `-G Ninja` in two or three ways, build all of it, `record` each build, `report` them together, then check every reported file by hand with grep over the build files and `git log -S`. A build with one failing file gives no record, so check the build log first. Names and findings stay out of this repository.

## Small decisions

- Vendored directories and git submodules are skipped by name. The report prints what was skipped.
- A test is matched by file and line first. Two tests with the same name in different files are two tests.
- If CTest lists nothing, the CTest check is skipped and the report says so.
- Actions run by hand and on pull requests only. The macOS job is off unless asked for.
- The tool runs a binary only if it links an object that contains tests, and only to list them.
