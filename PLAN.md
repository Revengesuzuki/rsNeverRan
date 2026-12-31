# Plan

rsNeverRan compares the GoogleTest, Catch2, doctest and Boost.Test cases written in a repository with the tests its CI builds contain. It needs no earlier report to compare against, so it can find a test that has been missing since the day it was written.

## How it works

`record` looks at one finished build. It finds out which files the compiler read, asks each test binary to list its tests, and asks CTest what it would start. `report` merges the records of all CI jobs and lists the tests that none of them contains.

Three classes know how a build is laid out. `build_ninja.cpp` asks Ninja (`-t deps`, `-t query`, `-n`) and handles Multi-Config as one configuration at a time. `build_make.cpp` reads what CMake wrote for make: `DependInfo.cmake`, the `.d` files, `build.make` and `Makefile2`. `build_vs.cpp` reads the `.vcxproj` files and the `CL.read.1.tlog` files of MSBuild. All fill the same `BuildGraph`, and everything after that is shared.

One build is not enough evidence. In a trial on 17 projects, a plain comparison with a single Linux build gave 626 differences. Most of the ones checked by hand were for another system, processor or C++ version. That is why records are merged, and why a test behind `#if` or a CMake condition is listed but does not fail the run unless `--strict` is given.

## Rules

- A build that cannot be shown to be finished gives exit code 2 and no record.
- The wording is "not in any recorded build". The tool cannot know what runs elsewhere.
- Each finding names a file, a line and the place its cause was read from.
- Tests that could not be checked are counted and never reported as fine.
- Problems found in other projects are not named in this repository.

## Causes, in the order they are looked at

1. No build file names the source file, or it is commented out.
2. Only a `CMakeLists.txt` that nothing adds names it. In doubt it counts as added.
3. The target exists but was not built.
4. The test is in a binary that CTest does not start.
5. The object was compiled, but the linker left it out.
6. `#if` or a CMake condition removed it.
7. It is switched off with `DISABLED_`, a hidden tag or a CTest property.

An uninstantiated `TEST_P` gets no cause of its own, because GoogleTest already fails on it.

## Dates

| Until | Work |
|---|---|
| 7 Jan 2027 | 1.0.0, 2.0.0 and 3.0.0, each with its own feature and only when it has passed the gate below. The gate is not lowered for the date. What is not ready then is written down here |

Goal for the field test: at least 90% of the findings checked by hand are real.

First trial, 25 December: 30 projects, 65 builds, 84 findings, all real. That was after fixing the rules on the same projects; the first pass had 15 false alarms, and 39 more from a half-built project.

Second trial, the same day, on 39 other projects with the options from their own CI files: 60 builds. The first pass had 712 findings, 645 of them false (one project with versioned programs, one with file names put together in a loop). After the two fixes there are 67, all real.

Missed tests: 193 cases made on purpose in 15 projects of the second trial, none unnoticed after one fix (4 before it), 1 listed with the wrong cause. 402 test files known from Git history to have been forgotten: 230 reported, 172 listed because another build system names them. The numbers and what they do not show are in the README.

## State and next steps

What each version changed is in [CHANGELOG.md](CHANGELOG.md).

0.6.7 is out (31 December), with the first half of the audit below, because two of its errors could cost somebody a file or start a foreign program. Both have a test that fails with the code of 0.6.6: `OverwritesNothingButItsOwnFiles` on Linux, and `StartsNoProgramFromTheWorkingDirectory` under Wine with a planted program. With `NoDefaultCurrentDirectoryInExePath` in the environment Windows does not look in the current directory, so the test removes that variable first. An `-o` that names a JSON file of the project, such as `CMakePresets.json`, was still accepted at first. It is refused now, and that has a failing test too. The whole suite passes: 231 tests on Linux with GCC and Clang and on macOS, 292 on Windows with Visual C++ and all four generators in one run.

0.6.8 is out (31 December), with the second half and what the second audit found. Each of its errors was shown by a failing test first, apart from the silent log of the Action, which was tried by hand with a compiler flag that breaks the build.

0.6.9 is out (31 December), with what the third audit found, again with a failing test for each error. Two guards in `build_make.cpp` that no test had noticed have one now: a recipe line with nothing but a tab, and empty names in a list of headers.

0.6.10 is out (31 December). It corrects the Action, which built rsNeverRan in the directory of the project that calls it. CI on Linux and macOS puts a program named `cmake` there before it calls the Action, and the old `action.yml` fails with it. `rsneverran` itself starts CMake, CTest and Ninja by the full path in the CMake cache, and was not affected by such files when that was tried with three generators on Linux.

0.6.11 is out (31 December), with what the fourth audit found, and a failing test for each error.

0.6.12 is out (31 December), with what the fifth audit found, again with a failing test for each error. A release has no files of its own, only the source archives that GitHub makes from the tag, so there is no program in it that somebody would have to trust.

The programs that make random input for the audits are in `tests/random`, each with its call in the first lines. They run on Linux, only by hand and not in CI. A new audit should take new seeds.

To run the whole suite, choose `all` and enter `.` as the name. Without the `.`, a run for `windows` leaves out the tests with Visual Studio's generator.

1.0.0 brings tests that skip themselves. Everything before it asks whether CTest would start a test. But a suite is also green if each CI job lacks what a test needs and the test ends with `GTEST_SKIP()`. That is the question of this project, "which tests never ran?", and no summary of CTest answers it across several jobs. The other candidates for a large feature were a comparison with an earlier record, which would show tests that vanished between two commits, and builds of Meson. They are kept for 2.0.0 and 3.0.0.

How it works: `results.cpp` reads `LastTest.log`, in which CTest keeps the whole output of each entry. The JUnit file of CTest was not taken, because it cuts the output of a passed entry after 1,024 bytes. A test is called skipped only if every entry that starts it says so. `tests/random/skips.py` compares that with what the tests themselves write down.

1.0.0 is out (31 December). Before that, CI passed on all systems, the code was read once from beginning to end with the new feature, and the random programs ran with new seeds from 1,300,000 on. `targets.py` found one error that is older than 1.0.0: a file in `third_party/` could stand for one with the same name and a test in the same line. It has a failing test now and is corrected, and after that the changed code was read again and the random programs ran once more. `records.py` had an error in its own rules, which had not been told about skipped tests. Four projects of other people were recorded after their tests had run. In one of them five tests skip themselves, all five were named, and the log of CTest agrees. The Action ran in [rsNeverRan-example](https://github.com/Revengesuzuki/rsNeverRan-example) with nothing but `contents: read`, on Linux, macOS and Windows.

2.0.0 is out (31 December). It names lines with a check that no run reached, although their test ran. `coverage.cpp` reads what `gcov --stdout` or `llvm-cov gcov --stdout` prints, `scan.cpp` finds the checks in the body of each test, and `readChecks()` in `record.cpp` brings both together. A line counts as lost only if another line in the same test ran. So data that do not fit to the build, a skipped test and a filter cannot cause a false alarm.

Why this one: 1.0.0 asks whether a test ran, and this asks whether it checked anything. It needs several jobs for the answer, as everything here does, because an `if` for one system is no loss if another job takes it. The first trial was a script of 40 lines around `gcov`, with two projects of other people. It named 28 lines of 2,689 in one of them, all of them right, among them checks for a locale that the machine does not have. The other candidates were a comparison with an earlier record and builds of Meson. The first is only a difference of two files, and the second a new input without a new answer.

`tests/random/checks.py` builds random tests with their checks in branches, loops, lambdas and handlers, with GCC 9 to 14 and Clang 15 to 18, and compares the record with what the checks write down themselves. In 282 projects with 4,945 checks no line was called lost that had been reached. The other way round it happens, with optimized code and with Clang, and the README says so.

GCC 11 and later count the end of a range-based loop at its last line. So a check in a loop over nothing counts as reached if there are no braces around it. `gcov --all-blocks` was tried against that: the line is lost if its first block did not run but a later one did. That named the missing lines with GCC 9 to 13, but with GCC 14 it also named lines that had been reached. So it was taken out again, because a line too few is better than a false alarm.

The gate for 2.0.0, 31 December. The code was read from beginning to end with the new feature. That and the trials found these errors, each with a test that failed before:

- A test file that belongs to two programs could cause a false alarm. If the coverage of one program was too old or broken, and only that program had reached a check, the check was listed. Now no check in such a file is listed.
- One test of a template with `corrupt` or a similar word in its name was enough, and no coverage was read at all, because the name was taken for a complaint of `gcov`.
- `EXPECT_EQ(0, x)` was left out like `EXPECT_TRUE(0)`, which can only fail. The other way round, `EXPECT_FALSE("no")`, `CHECK(!true)` and `EXPECT_TRUE(0 && "no")` were not recognised.
- A check in a process that the test makes with `fork()` could be listed although it had been reached.
- On a busy macOS runner of CI the output of `gcov` was empty. `run()` waits for output for 100 ms at a time and then looks whether the program has ended. What the program wrote between these two steps was lost. That is older than 2.0.0. The new test makes the time between them longer.
- `report` took checks from a record for a file whose hash the record does not have.

New seeds from 2,500,000 on: `checks.py` built 324 projects with GCC 9 to 14 and Clang 15 to 18, with 5,431 checks, and `records.py` compares the checks of several jobs now. All programs in `tests/random` ran and found nothing else. `fuzz.cpp` got a mode for the output of `gcov`, and its record has checks. `harmless.py` works with coverage now, so it also follows `gcov` and `llvm-cov`, and puts a program with that name in their way.

Six projects of other people have been tried, see the README. Each check got a marker in a copy of the project, and the markers were compared with the record. That is done by a script outside of this repository, because it changes the source of the project.

CI passed on Linux, macOS and Windows, with the `gcov` of Xcode too. The commands of the README, apart from `git clone`, were run in an empty directory with a fresh copy of the source. The Action ran in rsNeverRan-example with coverage in the Linux job.

3.0.0 is Python: tests of pytest that are in the source and in no result file of any job. It was tried small first, on 31 December, with a script that reads the source and the file of `pytest --junitxml`, and with five projects of other people. They have 2,643 test functions, and 100 were not in the file or only skipped. Most of the 100 are left out on purpose, such as benchmarks, tests with a marker, and tests for Windows. In one of them, two tests have the same name, so Python keeps only the second. That is a loss that pytest does not mention.

The riskiest part was to find the source of a result again, and it works. `classname` is the path with dots and then the classes, also for nested classes, for directories with a dot in the name and with all three values of `junit_family`. `name` has the parameters in brackets at its end. `xunit1` and `legacy` also have the file and the line. What the script got wrong is to be solved in the program:

- A function `test...` in a file that pytest does not collect is no test. The patterns are `test_*.py` and `*_test.py`, or those in `pytest.ini`, `pyproject.toml`, `tox.ini` or `setup.cfg`, and also `testpaths`.
- An inherited test has the name of the class that inherits it. The class it is written in may be called anything.
- Methods of a `unittest.TestCase` count in a class of any name.
- If a whole file skips itself, the result has the file and not the tests.
- A test that is made by a call or a plugin is in the result and not in the source.

The program must not start Python or import anything, so it needs a reader for the source of its own: strings in triple quotes, indentation, decorators and `class`. `ast` of Python can check it on random files.

1. Try the Visual Studio generator on other people's projects on a Windows computer. Their names must not go into Actions, and there is no such computer to use yet.
2. Bazel, Meson and Xcode are not planned.

`python.cpp` reads the source, `pytest.cpp` the settings and the results, and `python_tests.cpp` puts them together. What was decided on the way:

- Which class a name stands for depends on the line where it is used, because a file can define or import it again later. In doubt a test counts as run.
- A file outside of `testpaths` or in `norecursedirs` is listed and does not fail the run. It is like a file behind a condition in CMake. A test that `-m` in `addopts` deselects is reported, because every job deselects it.
- An abstract test in a base class is no test if a child class has its own.
- If pytest could not import a file and then ran nothing, `record` stops. Otherwise every test would be reported.

`tests/random/pytest_projects.py` makes random projects with all of that, runs pytest, and compares the record with what the tests write down themselves. It found three errors in the first version: the order of definitions, `del`, and `__test__ = False` in a file whose classes another file imports. `records.py`, `harmless.py` and `fuzz.cpp` know Python too.

17 projects of other people were tried, see the README. The names stay out of this repository.

The gate for 3.0.0, so far: 3,460 random Python projects with seeds between 3,000,000 and 3,011,500, the other programs in `tests/random` with seeds from 3,000,000 to 3,003,000, and CI on Linux, macOS and Windows for 8b565f9. The first reading of the new files found that a chain of `import *` between files of the same name, or a class with many ways to its bases, could take forever, and that an import was followed by the last part of its name only. Both have a test now.

On 1 January all of the code was read once more, with new seeds from 3,020,000 on. The new part had seven errors, each with a test that failed before:

- Any string in a `conftest.py` with `collect_ignore` could leave a file out, if only its beginning fitted. So a lost file did not fail the run. `collect_ignore_glob` was not read.
- Results for `tests/test_a.py` also counted for a file `tests.py`.
- `norecursedirs` and `python_files` with a `*/` in front did not fit directories at the top.
- An empty `[tool.pytest]` stopped the search for settings.
- `record` refused a run in which only whole files skipped themselves, if another run could not import a file.
- A result file with a million `&` took minutes.
- The reason for a class was half a sentence if `python_classes` is empty.

`pytest_settings.py` and `pytest_files.py` in `tests/random` are new. The first compares the settings with what pytest reads, 9,000 files so far, and the second which files are left out, in 400 projects. Then 335 tests passed on Linux, `harmless.py` and the fuzzer found nothing, and five projects of other people with 1,349 tests that ran agreed with their logs.

3.0.0 is out (1 January 2027).

For 3.1, nothing that could cost somebody a file or give a wrong result:

- A second complete reading of the code after these corrections, and long runs with new seeds.
- A class that inherits `__test__ = False`, a dataclass, and a class with `__init__()` that has child classes get the general reason "other tests of the file are in the results". It should name the real one.
- Python projects of other people on Windows and macOS.
- The `git clone` line of the README was never run from a script.

Main versions come one after the other, 1.0.0, 2.0.0 and 3.0.0, and each brings one large new feature that somebody who uses the program notices. Corrections, audits and documentation only raise the small numbers. Before each main version:

- The feature was tried on real projects, and the tests pass on every system.
- `tests/random/harmless.py` finds nothing.
- The package, every command of the README and the Action are tried from a clean directory and in a separate public example.
- No open pull request and no draft. README, CHANGELOG and the known limits are up to date.

Only three things stop a release: harm to a file or computer of somebody, a security hole, or a wrong result of the main feature.

Audits so far, all on 31 December. Each read every source file, `action.yml`, the workflows and `tests/trial.sh`, and each found errors, which are in the CHANGELOG:

- First: broken, empty, very large and hostile input with the address and undefined behaviour sanitizers, and about 150,000 inputs from a fuzzer.
- Second: about 6,000 random command lines for the four frameworks and 62 random source files, compared with what the programs do.
- Third: 6,000 trees of CMake files, 5,000 sets of records, about 450 projects with three generators, and command lines behind wrappers.
- Fourth: all of these with new seeds, and `targets.py`, about 700 projects in which files, names and frameworks are shared.
- Fifth: new seeds from 700,000 on. 3,200 command lines, 1,200 sets of records, 1,200 trees of CMake files, 212 projects, 52 programs from random sources and six minutes of fuzzing found nothing. More options for Boost.Test and doctest in `command_lines.py` found the errors in their short forms and values. `harmless.py` is new and found the files and processes that were left behind. Reading found the rest.

Not bounded is the time that an absurd CMake file can take, for example one with 100,000 calls of `file(GLOB)`. `harmless.py` runs only on Linux. On Windows and macOS the tests of the suite have to do.

Thirteenth trial, planned on 31 December, for the notes that are new in 0.6.6. It was not run: no project was cloned or built, because the workspace did not allow it. So these notes stay under "Not tried" in the README. The rules are kept for whoever runs it.

- Question: are the notes right about an option that GoogleTest does not understand, about a filter that selects nothing, and about a test from a macro or `RegisterTest()`? In projects of other people, that is.
- Source: 8 code searches on GitHub, up to 100 results each: `--gtest_filter` followed by a space and a name in a `CMakeLists.txt` and in a `.cmake` file, `--gtest-` and `-gtest_filter`, the options `brief`, `fail_fast`, `recreate_environments_when_repeating`, `stream_result_to` and `install_failure_signal_handler`, `GTEST_FILTER=`, `--gtest_filter=` with `add_test`, and `testing::RegisterTest` in C++. They gave 1,157 projects, 379 of them with different names.
- Order: the SHA-256 of `rsNeverRan-13:owner/name`, from the bottom. Of several projects with the same name only the first counts.
- Taken: a `CMakeLists.txt` in the top directory, at most 100 MB with submodules, and outside of directories for third-party code either a CMake file that has one of these options and calls `add_test`, `gtest_add_tests` or `gtest_discover_tests`, or a call of `RegisterTest` in a project that calls one of the last two.
- Build: Linux on x86-64, GCC 13, CMake 3.28, Ninja, `-O0`, `BUILD_TESTING=ON` and every option of the project with TEST in its name, by a user of its own. A project that does not configure is tried once more with `CMAKE_POLICY_VERSION_MINIMUM=3.5` and CMake 4. 3 minutes to configure, 8 minutes to build. Nothing else is adjusted.
- End: 50 projects that passed the filter, or 3 hours.
- Check: for each of the three notes the CTest entry is started with `ctest -V`, and the note is right if it runs no test. For a macro or `RegisterTest()` the named test must not be among those that CTest starts. The other way round, every CTest entry that ends with 0 and prints that it ran 0 tests must have a note. Every reported test is checked by hand as before.
- Limits: the projects are chosen for their options, so this says nothing about how often such mistakes happen. If it meets none, the README says so.

Twelfth trial, planned on 31 December, for the rules that are new in 0.6.6. These rules were uploaded before the first project was built.

- Questions: how many tests does 0.6.6 report by mistake in projects it has never seen, and are its new notes right?
- Source: 7 code searches on GitHub, up to 100 results each: `gtest_add_tests` with `path:CMakeLists.txt`, `path:*.cmake`, `path:test/CMakeLists.txt`, with `SOURCES` and `path:tests/CMakeLists.txt`, and with `EXTRA_ARGS`, then `GTEST_TOTAL_SHARDS path:CMakeLists.txt` and `testing::RegisterTest language:C++`. They gave 618 projects.
- Left out: every project that the eighth or the ninth trial could have taken, by the SHA-256 of `rsNeverRan-8:owner/name` (lower 45%) and `rsNeverRan-9:owner/name` (lower 75%). Of several projects with the same name only the first counts. 59 are left. A few may have been in one of the trials whose names were not kept.
- Order: the SHA-256 of `rsNeverRan-12:owner/name`, from the bottom. All 59 are tried.
- Skipped without a build: more than 100 MB of files with submodules, no `CMakeLists.txt` in the top directory, fewer than 3 files with tests.
- Build: Linux on x86-64, GCC 13, CMake 3.28, Ninja, `-O0`, `BUILD_TESTING=ON` and every option of the project with TEST in its name. 3 minutes to configure, 8 minutes to build. Nothing is adjusted by hand for one project.
- Each build is recorded by the released 0.6.5 and by the version on `add-tests`. Every reported file is checked by hand by the rules of the eighth trial, and so is every difference between the two.
- Limits: as in the eighth trial. The projects are chosen for how they register tests, and some are copies of well-known ones.

Only 4 of the 59 projects could be recorded. So a second list was made before anything of it was built, by the same rules but with searches for `gtest_discover_tests`, `catch_discover_tests` and `add_test` with `GTest::gtest_main` or `Catch2::Catch2WithMain`. They gave 745 projects, and 83 are left. All of them are tried.

Result, 31 December. Of the 142 projects 48 did not configure, 10 did not compile or link, 15 were too large, 36 had no `CMakeLists.txt` in the top directory and 15 had fewer than 3 files with tests. 18 were recorded, 3 of them without their tests. `report` gave the same for 0.6.5 and 0.6.6 in all 18.

154 tests were reported in 4 projects. 97 are real and in 2 projects whose test programs are not part of `all`, so these are not in the table of the README. 2 are benchmarks that a target of the project starts, which the report says. The other 55 are false alarms in one project: a function gets a directory and builds each file in it, with `file(GLOB files "${folder}/**")`, and the option for it was off. Now a pattern like `${folder}/*` in a `CMakeLists.txt` that was not read stands for the files below its own directory, and the 55 tests are listed. In the other 17 projects, and in 8 of the 9 that were compared on 27 December, no test changed its result. The ninth was not repeated.

The trial did not answer the second question. None of the 18 projects has a filter that selects nothing, an option that GoogleTest does not know, or a test from a macro that CTest does not start.

Tests added by gtest_add_tests(), 27 December. A test project has 22 tests written in different ways: over several lines, two in one line, with a comment or a tab between the parentheses, in a header, by a macro, `TEST_P`, `TYPED_TEST`, `TYPED_TEST_P`, `DISABLED_` and more. CTest starts everything that `gtest_add_tests()` registers, and the names that ran are compared with the record. With CMake 3.28 nothing was wrong. With CMake 4.5 the second test in a line does not run, and 0.6.5 called it started. The change in CMake came with 3.30. The README lists what `gtest_add_tests()` leaves out. Tests that a macro makes were not mentioned at all. They are still not counted, because the source reader does not see them, but there is a note now. In a program without any ordinary test there is none, because such a program is not started.

The other errors in 0.6.6 came from more command lines in the tables of the tests that compare a filter with what the program does. Tried with GoogleTest 1.8.1, 1.10, 1.12, 1.14 and 1.17, Catch2 3.4 and 3.12, doctest 2.4.11 and 2.4.12, CMake 3.28 and 4.5. With GoogleTest 1.8.1 only the table of filters was tried, because the other test projects use a macro that it does not have. Nine open-source projects with 5,146 tests get the same report from 0.6.5 and 0.6.6, apart from one new note.

Changing the code on purpose again, 27 December, only the parts of `record.cpp` for filters and names: 754 small changes, 4 of them did not compile. The tests written until then noticed 530 of 739, those written since 638 of 750. The 112 that were left have been read one by one since.

Result of the reading, 31 December. Three errors were behind them, and each got a failing test first: a backslash in `--gtest_filter`, only one of the two shard variables, and a filter in a program with two frameworks. With the new tests 671 of 756 changes are noticed and 85 are not:

- 3 were in a line for Windows, which was not compiled. The line was wrong and is gone.
- 9 are noticed with another GoogleTest: 8 with version 1.10, which shows its help for `-h`, `-?` and `/?`, and 1 with the development version, which has `--gtest_fail_if_no_test_selected`.
- 73 change no result that a test could show. Most of them ask the program although the answer is known, or ask it again. Others matter only if the time limit is hit exactly. The rest are conditions that another one repeats, a comparison one character behind the end of a name, or the wording of a note.

Eleventh trial, planned on 27 December, for names that the discovery commands of CMake cannot pass on. These rules were uploaded before the first project was built.

- Questions: does 0.6.4 find the tests with a comma in the name that doctest before 2.4.7 never starts, now in projects of other people? What does it say about names with a semicolon or a square bracket in projects with `catch_discover_tests()`, and about names of types with `:` or `-` with `gtest_discover_tests()`? Does it report a test there that does run?
- Known before the start: tests written today compare every CTest entry of a program with what it runs. 0.6.4 calls a test started if Catch2 before 2.11 registers a name with an unescaped bracket, and it does not say that a type with `::` in its name is left out as long as another type of the same suite runs. The first pass is made with these errors in.
- Source: code searches on GitHub, up to 100 results each. Projects that call `doctest_discover_tests` (45 searches, 1,077 projects), of these the ones with a doctest from 2.3.0 to 2.4.6 in a `doctest.h` or in the CMake or Conan file that fetches it, of these the ones with a test name with a comma: 11. Projects with a Catch2 test name with a semicolon or a bracket (6 searches) that call `catch_discover_tests`: 48. Projects with a `GetName` for typed tests that gives back a text with `::` or `-`, or asks the compiler for the name of the type (6 searches), and that call `gtest_discover_tests`: 1.
- The projects are chosen for their names. So this trial says nothing about how often such tests are lost.
- Taken: all 60, in the order of the SHA-256 of `rsNeverRan-11:owner/name`, if they have a `CMakeLists.txt` in the top directory and at most 100 MB with submodules.
- Build: Linux on x86-64, GCC 13, CMake 3.28, Ninja, `-O0`, `BUILD_TESTING=ON` and every option of the project with TEST in its name. A project that does not configure is tried once more with CMake 4.5 and `CMAKE_POLICY_VERSION_MINIMUM=3.5`. Nothing else is adjusted. Limits: 5 minutes to configure, 8 minutes to build.
- Check: every CTest entry of each recorded project is started with `ctest -V` and compared with the report. Every other report is checked by hand as before. `report` runs a second time with the corrected version on a new record of the same build.
- End: the end of the list or 3 hours.

Result, 27 December. Of the 60 projects 27 did not configure, 3 did not compile or link, 3 were too slow, 8 had no `CMakeLists.txt` in the top directory, 4 were too large and 15 were recorded. 3 of the 15 have no tests that CTest starts. Two things were changed after the start: options of a GoogleTest copy inside a project no longer count as options of the project (one project was built again for that), and a project with an old doctest or Catch2 is built once more without signal handlers. doctest before 2.4.7 does not compile with the glibc of Ubuntu 24.04 otherwise, because `SIGSTKSZ` is no constant there. That is why the tenth trial met so few of them.

First pass with 0.6.4: 5,068 tests, 4,785 in the build, 122 reported in 2 projects, all real. 4 have a tag that the project leaves out on purpose. The other 118 are in one CTest entry. A name with a half-open interval has an unpaired bracket, and Catch2 3.4 from Ubuntu, which this build picked up instead of the version the project asks for, gives CTest all the names after it as one. Catch2 fails then, so CTest shows it too. `ctest -V` was run for the 12 projects with CTest. In 11 of them every other entry of a test program runs one test, as recorded, apart from 24 that did not end within 30 seconds. The twelfth took too long. 0.6.5 changes no result, only the notes.

So few projects of the first and third question were left that six were built by hand, with other options or without a broken target. These are not in the numbers above:

- The first question has an answer. A project with doctest 2.4.5 has 14 tests, 4 with a comma in the name. CTest says that 14 of 14 passed, and 4 of its entries run nothing. 0.6.4 reports these 4 and no other.
- The third as well. In a project with typed tests one of the types has a `-` in its name. CTest says that all 81 passed, and the 6 entries of this type run nothing, with every other type of the suite they do run. 0.6.4 says nothing about it, 0.6.5 has a note that counts exactly these 6.
- In a third project `doctest_discover_tests()` took several names for one because of a half-open interval in the first and wrote a file that CTest cannot read. 0.6.4 calls that "bad JSON", 0.6.5 repeats the message of CMake.
- One has no commas in the part that was built, one does not let CTest start its tests, and one does not configure by hand either.

Tenth trial, planned on 27 December, for doctest. These rules were uploaded before the first project was built.

- Questions: does 0.6.3 find the tests with a comma in the name that doctest before 2.4.7 never starts, and does it report anything there that does run? How many false alarms are there in projects with doctest at all? The fourth trial asked the second question with 22 such projects. Their names were not kept, so it is repeated with new ones.
- Expected: every test whose name has a comma and that `doctest_discover_tests()` registers with such a version is reported, and no other test of the same program is.
- Source: 12 code searches on GitHub, up to 100 results each. 7 look for a `doctest.h` with a version from 2.3.0 to 2.4.6 in it, 3 for a CMake file that fetches such a version, 2 for `doctest_discover_tests` with any version.
- Order: the SHA-256 of `rsNeverRan-10:owner/name`, from the bottom, one project per name.
- Taken: projects with a `CMakeLists.txt` in the top directory, at most 100 MB, whose own CMake files call `doctest_discover_tests`.
- Build: as in the ninth trial, with 5 minutes to build. The first pass is made with the released 0.6.3.
- End: 60 projects that passed the filter, 3 hours, or the end of the list.
- Check: each test that is reported as not started by CTest is started with the arguments CTest has for it, and the number of tests that ran is read from the output of doctest. Every other report is checked by hand as before.
- Limits: as in the eighth trial.

Result, 27 December. The searches gave 551 projects with different names. 251 were needed for 60 that passed the filter: 84 had no `CMakeLists.txt` in the top directory, 73 do not call `doctest_discover_tests`, 32 were too large, 2 could not be cloned. Of the 60, 19 did not configure, 9 did not compile or link, 1 was too slow, 7 were built without their tests and 24 were recorded with them.

The first question stays open. 13 of the 24 have tests with a comma in the name, 91 of them, but all with doctest 2.4.7 or later. Only one of the 24 has an older version, 2.4.6, and no such name. So the error is shown with doctest 2.4.0 and a sample project, and not with a project of somebody else.

The check found something else. 6 tests in 2 projects have a semicolon in the name. `doctest_discover_tests()` cuts such a name there and registers the pieces, with doctest 2.4.12 and 2.5.3 as well, and no piece selects a test. 0.6.3 reports these 6, and it reports no other test of these programs. For 12 projects every entry that CTest has was started: 758 of 770 run a test, and the other 12 are the pieces of the 6 names.

First pass: 1,473 tests, 1,435 in the build, 7 reported in 3 projects, all real, 28 listed, 3 not checked.

Why 104 of the 120 projects of the ninth trial could not be recorded, counted from their logs: 78 do not configure (55 miss a package, 4 need a newer CMake, 3 a download or toolchain, 16 another compiler, system or tool or have an error of their own), 13 do not compile, 6 miss a header, 1 does not link, 3 are too slow, and 2 have tests that no option with TEST in its name switches on. The last one shows a gap in rsNeverRan: a program outside `all` with an entry in CTest. It was found in the seventh trial already, and 0.6.4 closes it.

Ninth trial, planned on 27 December. These rules were uploaded before the first project was built.

- Question: how many reported tests are false alarms in projects that 0.6.2 has never seen? The released 0.6.2 makes the first pass. Numbers after a correction are given next to those of the first pass and do not replace them.
- Known before the start: tests of the filters in `record.cpp` found errors in how 0.6.2 reads the filters of doctest and Boost.Test in CTest commands. They are corrected after the first pass, so it is made with the errors in.
- Source: 8 code searches on GitHub, up to 100 results each: `path:tests/CMakeLists.txt gtest_discover_tests`, the same with `path:test/CMakeLists.txt`, both paths with `catch_discover_tests`, `path:**/CMakeLists.txt doctest_discover_tests`, `path:**/CMakeLists.txt Boost::unit_test_framework`, `path:tests/CMakeLists.txt gtest_add_tests`, `path:test/CMakeLists.txt GTest::gtest_main add_test`.
- Left out: every project whose SHA-256 of `rsNeverRan-8:owner/name` is in the lower 45% of all values. The eighth trial took its projects from the bottom and needed 259 of 686, about 38%, so none of its projects can come back. The names of the trials before it were not kept, so a few of those may be in this one. Of several projects with the same name only the first in the list counts.
- Order: the SHA-256 of `rsNeverRan-9:owner/name`. Projects are taken from the bottom.
- Skipped without a build: more than 100 MB of files with submodules, no `CMakeLists.txt` in the top directory, fewer than 3 files with tests.
- Build: Linux on a 64-bit ARM processor, GCC 13, CMake 3.28, Ninja, `-O0`, `BUILD_TESTING=ON` and every option of the project with TEST in its name. Installed beforehand are GoogleTest, Catch2, doctest, Boost and the usual small libraries of Ubuntu 24.04. Nothing is adjusted by hand for one project. Limits: 3 minutes to configure, 8 minutes to build.
- End: 60 projects that passed the filter, or 3 hours, whichever comes first.
- Counted apart: not configured, not built, too slow, built without tests, refused by `record`.
- Check by hand: every reported file, by the rules of the eighth trial. `report` runs a second time with the corrected version on a new record of the same build, and every difference between the two is checked too.
- Limits: as in the eighth trial.

Result, 27 December. The searches gave 679 projects, 319 were left after the exclusions. The first 112 of them were needed for 60 that passed the filter, and only 11 of those could be recorded. So 60 more were taken from the same list by the same rules, up to the 225th project. Skipped were 45 that were too large, 24 without a `CMakeLists.txt` in the top directory, 34 with fewer than 3 test files and 2 that could not be cloned. Of the 120, 78 did not configure, 20 did not compile or link, 3 were too slow, 2 were built without their tests, 1 was refused and 16 were recorded with them.

First pass with 0.6.2: 610 tests reported in 2 projects, all real, no false alarm. 601 are in one project, a copy of another one. 104 of these are in a directory nobody adds, exactly as many as in a project of an earlier trial, so it was probably counted there under another name. In the 16 projects: 8,298 tests, 6,791 in the build, 888 listed, 9 not checked (one program stops with exit code 134, one ignores its arguments and runs its tests). 0.6.3 gives the same report for all of them.

Filters, 27 December. The changes of `record.cpp` that no test had noticed were mostly in the code for filters. Four tests now start a program with a command line, collect the names it prints, and compare them with what `record` says about a CTest entry with that command line: 132 command lines, and a few with environment variables. Tried with GoogleTest 1.14 and 1.15, Catch2 3.4, 3.7 and 3.12, doctest 2.3.6, 2.4.0, 2.4.11 and 2.4.12, Boost.Test 1.75, 1.83, 1.87 and 1.89. What was wrong is in the changelog. In Boost.Test 1.65 one thing is different: a case does not run when it is chosen alone and its suite depends on something else. A fifth test has programs that answer with nothing, with noise, with half a list, with a crash or not at all.

Eighth trial, planned on 26 December. These rules were uploaded before the first project was built, and the result is added below them.

- Question: how many reported tests are false alarms in projects that 0.6.1 has never seen? The released 0.6.1 makes the first pass. Numbers after a correction are given next to those of the first pass and do not replace them.
- Source: 8 code searches on GitHub, up to 100 results each. Four look for a `CMakeLists.txt` in the top directory with `gtest_discover_tests`, `catch_discover_tests`, `doctest_discover_tests` or `unit_test_framework`. Four look for workflow files that contain `ctest`, `ubuntu` and one of `gtest`, `catch2`, `doctest` or `ninja`.
- Left out: all 1,278 projects of the seventh trial's searches and every project with the same name as one of them or as an earlier one in the list. The names of the older trials were not kept.
- Order: the SHA-256 of `rsNeverRan-8:owner/name`. Projects are taken from the top.
- Skipped without a build: more than 100 MB of files with submodules, no `CMakeLists.txt` in the top directory, fewer than 3 files with tests.
- Build: Linux, GCC 13, CMake 3.28, Ninja, `-O0`, `BUILD_TESTING=ON` and every option of the project with TEST in its name. Nothing is adjusted by hand for one project. Limits: 3 minutes to configure, 10 minutes to build.
- End: 100 projects that passed the filter, or 5 hours of building, whichever comes first.
- Counted apart: not configured, not built, too slow, built without tests, refused by `record`.
- Check by hand: every reported file, against the build files, the CI files and the list of CTest. A false alarm is a test that this build does contain and start, a file that a build file names and another configuration would build, or something that is no test. A test left out on purpose is not a false alarm.
- Limits: one build per project, one system, one compiler, one generator. It says nothing about projects that do not build here, about missed tests, or about Windows and macOS.

Result, 27 December. The searches gave 788 projects, 686 were left after the exclusions. The first 259 of them were needed for 100 that passed the filter: 27 were too large, 49 had no `CMakeLists.txt` in the top directory, 81 had fewer than 3 test files, 2 could not be cloned. Of the 100, 47 did not configure, 15 did not compile or link, 2 were too slow, 3 were built without their tests and 33 were recorded with them. `record` refused none.

First pass with 0.6.1: 37 tests reported in 6 projects, 22 real, 15 false alarms in 2 projects. In the 33 projects with tests: 6,454 tests, 5,857 in the build, 586 listed, 11 reported, 6 of these false. The other 26 reports are from projects that were built without their tests: 17 real (their target is not part of `all`), 9 false.

Both causes were file names that CMake puts together: `my_test(unit/DayTest)`, where the name was too short to count, and `test${SUFFIX}.cpp` with `set(SUFFIX _${LEVEL}_${MODE})`. With 0.6.2 the 15 tests are listed. Nothing else changed in the 36 reports.

Changing the code on purpose, 27 December: a script made 5,910 small changes in the sources (a condition always true or false, `&&` and `||` swapped, a statement left out, a number one higher and the like), one at a time. 101 did not compile. Of the other 5,809, the 170 tests of 0.6.1 noticed 3,800. 1,481 ran unnoticed, and no test ran the code of 528. With the tests written since, 4,187 are noticed. Of the 1,622 that are left, many change nothing a user could see, such as the size of a cache. They were not sorted one by one. Most are in `record.cpp`, where filters of doctest and Boost.Test and programs that answer badly have few tests. `run_windows.cpp` was not part of this. How: all changes were compiled into one program and switched on by a number in the environment, and the builds of the sample projects were kept, so that the whole suite took 24 seconds instead of 250.

Seventh trial, 26 December, for the rule about unused `CMakeLists.txt` files: 14 code searches gave 1,278 projects, half of the searches for unusual ways to add a directory. Without copies of the same name 1,147 were left, and their order was fixed by a hash before the first was cloned. 69 were larger than 250 MB, 5 could not be cloned, 461 had fewer than 3 test files. The other 612 were configured once with every option that has TEST in its name, and CMake's `--trace` gave the `CMakeLists.txt` files it went through, 4,022 of them. 175 projects finished configuring, 433 stopped earlier, 4 had no project to start with. A file that CMake went through and the rule calls unused is a false alarm that needs no check by hand: 7 in 2 projects for 0.6.0, none for 0.6.1. 150 test files in 19 projects are called unused by 0.6.1, checked by hand: 140 are. The names of earlier trials were not kept, so a few projects may have been in them too.

The first 40 of the 175 were built for up to 7 minutes: 11 with tests, 5 without, 17 with compile or link errors, 3 too slow, 1 did not configure a second time, 3 refused by `record`. The 11 have 7,136 tests, 625 reported, all real. 0.6.0 and 0.6.1 give the same report for all 11.

Sixth trial, 26 December: 56 projects in a list that was fixed before the first build: 20 with Qt, 12 with SDL3, 16 with vcpkg, 8 whose CI uses a virtual display. They were taken from a code search in the order of a hash of their names, without projects of the trial before no larger than 250 MB and with at least 3 test files. Qt 6.8 came from the Qt archive, SDL 3.4 was built here, and vcpkg fetched packages where it could. 24 were built with their tests: 11 with Qt, 5 with SDL3, 3 with vcpkg, 5 from the last group. 32 were not: missing packages and vcpkg downloads that failed, code for Windows only, compile errors with GCC 14, and two that were too large for 7 GB of memory or the disk. 7,213 tests, 159 reported, all real, no false alarm. 17 finished builds were recorded with and without a display, with the same result. The project of the fifth trial that needs one to list its tests works with `xvfb-run`: 86 of its 92 tests are in the build, 6 are behind `#if`. 10 projects were built again with Makefiles, 5 of them with Clang, without a difference.

Fifth trial, 26 December: 29 projects with precompiled headers, 5,174 tests, one Linux build each with Ninja (CMake 4.5 and GCC 14, five with CMake 3.28 and GCC 13), 12 of them again with Makefiles, 8 of those with Clang. After the corrections above 41 tests are reported, all checked by hand and real. About 70 other projects did not configure or compile here, mostly for a missing library. To see what is missed, a copy of a running test file was put into every test directory under a new name, once as it is and once without its `#include` lines.

Fourth trial, 26 December: 22 projects with doctest and 26 with Boost.Test, 12,422 tests of these two, one Linux build each with Ninja, `-O0` and every option that looked like "build the tests". No false alarm. 582 reported, all checked by hand. It found that doctest 1.1 could not be asked and that a header written by an always-running target looked like an unfinished build. The names of earlier trials were not kept, so a few projects may have been in them too. Another 30 projects or so did not configure or compile here and say nothing.

Third trial, 26 December: 26 projects with 10,333 tests on Linux, each built with Ninja, Ninja Multi-Config and Makefiles. No test had different results between the three. 51 tests were reported, all real; 42 of them are left out on purpose by their projects. 4 of the projects on Windows with Visual C++ and the same three kinds of generator (NMake there): no difference and no report. Two test cases written for doctest showed that a lost `SCENARIO` or `TEMPLATE_TEST_CASE` of Catch2 had been "could not be checked"; both are fixed.

`tests/trial.sh` repeats such a comparison, and the workflow "Windows trial" runs it with Visual C++. The names of the projects are typed in by hand and stay in the logs of the run. Delete those runs before this repository is made public.

How the trials were run: clone a project, copy the configure options of its Linux jobs, add `-G Ninja`, build all of it, `record` each build, `report` them together, then check every reported file by hand with grep over the build files and `git log -S`. A build with one failing file gives no record, so check the build log first. Names and findings stay out of this repository.

How missed tests were made: a script edits the CMake list, moves one source file into a static library with `cmake_language(DEFER)`, removes lines from the generated CTest files, sets `EXCLUDE_FROM_ALL`, or wraps a test in `#ifdef`. It then checks that the test is really gone before it counts the answer.

Windows without a runner: Wine 9 with the Windows builds of CMake and Ninja and with w64devkit runs the whole test suite. Wine needs a clean environment (`env -i`), or it crashes at the start.

## Small decisions

- A short name like `main` or `DayTest` without its extension counts as a mention only if the file is where the CMake file would look for it.
- The first pass of a trial is made with the released version, and its false alarms stay in the README next to the corrected numbers.
- Vendored directories and git submodules are skipped by name, and so is what `git ls-files --ignored --directory` lists. The report prints what was skipped, ignored directories only if C++ files are in them.
- The precompiled header of another directory says something about a file only if both are below one directory that is not the root of the repository.
- A test is matched by file and line first. Two tests with the same name in different files are two tests.
- A `CMakeLists.txt` is called unused only if there is no doubt: a word with the name of its directory in the arguments of any command that could add it is enough to list it instead. Commands that only name targets, include directories or files do not count.
- With `cmake_minimum_required` but without `project()`, a `CMakeLists.txt` below another one still counts as unused if nothing adds it. Two projects of the seventh trial have such files, and both are leftovers.
- `add_subdirectory(${NAME_SOURCE_DIR})` most likely adds a fetched project and proves nothing about a directory here.
- `if(!APPLE)` is never true in CMake, and one project of the sixth trial loses 8 tests that way. They are listed as behind a condition. A check for this one mistake is not worth its own cause.
- If CTest lists nothing, the CTest check is skipped and the report says so.
- CMake versions tried with Makefiles: 3.16, 3.20, 3.28 and 4.5.
- Actions run by hand and on pull requests only. A run by hand takes one system, because macOS and Windows minutes cost more.
- A project that calls `enable_testing()` and registers nothing gets exit code 2. One of 39 projects does this and starts its test program itself; it needs `--direct`. The other choice, to say nothing, hid a missing `add_test` in every project with a single test program.
- `make` is never started. After a first build `make -n` does not know the headers yet, and it cannot list what the compiler read. File times are compared instead, more finely than make 3.81 on macOS does with its whole seconds, for compiling, linking and CMake's own files. Other custom commands are not followed: one that never touches its output would make the build look unfinished for ever.
- C and assembler objects count for a finished build, but their targets are left out of the record, as with Ninja.
- With several configurations in one directory, the only one that is built is taken. If there are more, `--config` is required, because a guess could hide a test behind `#ifdef NDEBUG`.
- A doctest program is started only if doctest's runner is in it. doctest cases may sit in the sources of an ordinary program, and that one would do its real work.
- doctest and Boost.Test resolve or name their own filters, so an entry with a filter is asked or matched. What cannot be resolved counts as started, with a note.
- MSBuild is not started. `-question` answers whether a build is finished, but it counts custom targets that always run. Times are compared, as with Makefiles.
- Visual Studio's file lists leave out everything below `TEMP` and `AppData`. A project there is refused, because a changed header would go unnoticed. The tests of this repository use the build directory on Windows for that reason.
- In Ninja's explanations, a missing `CMakeFiles/NAME` means a custom target that always runs. Any other reason to build again is taken as an unfinished build.
- The step that starts a test program is read from the generator's files, where variables and generator expressions are already resolved. Only a direct start or one through `cmake -E env` counts, because `strip t` or a copy looks much the same. The tool does not count such tests as started by itself: it cannot know whether CI builds that target.
- Without regeneration rules the list of CMake files comes from the `cmake_install.cmake` files, which name their source directory.
- If Visual Studio leaves no log of what it read for a project, the build is refused.
- With Visual C++, file names outside ASCII are only tested with Visual Studio's generator. nmake cannot link such a program and Ninja never finishes the build.
- The mixed test project switches `CMAKE_LINK_DEPENDS_USE_LINKER` off. Without it, CMake 4.5, GNU ld and Ninja together never finish a build with spaces in its names. CMake 3.28 does not have the problem. A `&` or an apostrophe in a directory name has the same effect with Ninja 1.11, so the project has neither.
- The Visual Studio tests take minutes, so CI has its own choice for them.
- A target name is not a mention of a source file. Only commands the project defines itself, `set`, `list` and `foreach` can turn a bare word into one.
- A glob whose files go only to a custom target (clang-format, cppcheck) is not a mention.
- The tool runs a binary only if it links an object that contains tests, and only to list them.
