# Changes

## 3.1.0 (1 January 2027)

Only corrections, most of them for Python tests.

- A test in a base class with `__test__ = False` was never reported, even if no child class ran it. It is now, with the file of the child.
- A test was not reported if one child class replaces it, although another child takes it over and never ran.
- If the file of a child class skips itself, the tests it takes from a base count as skipped and no longer fail the run.
- Tests in a file that the settings of pytest leave out never fail the run. Those in a class that pytest does not collect, or with the same name twice, did.
- `report` stopped with "do not cover the same test files" if two jobs ran pytest with different `python_functions`.
- A `*` in `testpaths` stays in one directory, and a path in `--ignore` is no pattern.
- Several statements in one line are read, as in `class TestA(Base): __test__ = False` and `import a; import b`. So are `from .import a`, `A.__test__ = B.__test__ = False` and a later `__test__ = True`.
- The report says so if a class takes `__test__ = False` from a base, or has its `__init__()` from `@dataclass` or `attrs`. Until now it gave a general reason.
- CTest entries that give Catch2 names and a file of names (`-f`) keep their order, which decides what it selects.
- C++ files in UTF-16 are read if they begin with a byte order mark. They were left out without a word.
- Two versions of the Action in one job no longer share the program of the first one.

## 3.0.0 (1 January 2027)

rsNeverRan now finds [Python tests that no job ran](README.md#python-tests-that-no-job-ran). pytest reports the tests it started. It does not mention a file that no job names, a test that a later one with the same name replaces, or a class that it does not collect.

- `record --pytest results.xml` reads the file of `pytest --junitxml` and compares it with the test functions in the source. No CMake build is needed. No Python is started and nothing is imported.
- `--rootdir DIR` names the directory where pytest ran, if two fit equally well.
- `report` merges these records like the others, also with those of builds. It has five new causes: `replaced`, `class-not-collected`, `not-selected`, `file-not-collected` and `left-out`. The last one fails the run only with `--strict`.
- The Action has a new input `pytest`. The default of `build` is still `build`, unless `pytest` is given.
- `report` of 2.0.0 and older cannot read a record with Python tests. Use the same version in all jobs.

Nothing changes for records of CMake builds.

## 2.0.0 (31 December 2026)

rsNeverRan now names [checks that no run reached](README.md#checks-that-no-run-reached): the `EXPECT_EQ` in a loop over nothing, behind an `if` that is false on every CI machine, or after an early `return`. The test ran and passed, but that line never did.

- `record` reads the coverage of a build with GCC's or Clang's `--coverage`, after `ctest` has run. It uses the `gcov` or `llvm-cov` of the compiler, or the one named with `--gcov`. Without coverage nothing changes.
- `report` merges the jobs. A line that one of them reached is not listed. The list fails the run only with `--strict`, and `--allow` accepts the checks of a test like the test itself. If you use `--strict` and one of your jobs builds with `--coverage`, 2.0.0 may fail a run that passed with 1.0.0.
- The file of `--json` has the lines under `checks`.

One error is corrected, which has been there since 0.6.12. On Linux and macOS, `record` could lose the output of a program that ended at an unlucky moment on a busy machine. It then said that CTest or a test program did not list its tests, or that a program has none.

## 1.0.0 (31 December 2026)

rsNeverRan now finds tests that CTest starts and that [skip themselves](README.md#tests-that-skip-themselves) in every CI job, with `GTEST_SKIP()`, Catch2's `SKIP()` or a precondition of Boost.Test. Until now they counted as run.

- `record` reads the `LastTest.log` that CTest leaves in the build directory. Run `ctest` before `record` to use this. Nothing else has to change, and without a log the result is the same as before.
- `--log FILE` adds more logs if CTest runs several times.
- `report` lists these tests with the reason they gave. They fail the run only with `--strict`, like tests behind `#if`. If you use `--strict` already, 1.0.0 may report tests that 0.6.12 did not.
- `report` of 0.6.12 and older cannot read a record with such a test. Use the same version in all jobs.

One error is corrected, which has been there from the beginning: a test counted as run if a file of the same name in a directory that is left out, such as `third_party`, has a test in the same line, and the same program has tests of yours. The report may name a test now that it did not name before.

## 0.6.12 (31 December 2026)

A fifth audit read all of the code again. This time it also compared a project, the home directory and the temporary directory before and after each command, and sent signals at random moments. Each of these errors has a test that failed before. The README has a new section about [what rsNeverRan starts and changes](README.md#what-it-starts-and-what-it-changes).

Things were left behind:

- An interrupted `record` left its temporary directory, and sometimes CTest's `LastTest.log` under another name. It cleans up first now, also for `SIGQUIT` and on Windows.
- A signal in the moment when a program was being started did not stop that program.
- A process that a test program starts while it lists its tests went on running on Linux and macOS. If it kept the output open, `record` waited for the whole time limit and could not check the tests.
- `record` made an empty directory `Testing/Temporary` in a build where CTest had not run yet.
- Listing the tests of a program with coverage changed its `.gcda` files or wrote a `default.profraw`.
- If the disk was full, half a record was left, and the next `record` refused to replace it.
- With an `-o` that is a link to a file that does not exist, that file was made. This is refused now.

Commands in the log of GitHub Actions:

- A file name that begins with a no-break space or another space outside ASCII and goes on with `::error::` was printed so that GitHub takes it for a command.

Tests were judged wrongly:

- `--config` was ignored with a generator that has only one configuration. CTest gets it now, so `add_test(... CONFIGURATIONS Release ...)` counts as it does with `ctest -C Release`.
- Boost.Test: the short forms `--he`, `--ver`, `--list_l` and the like run nothing, and their tests were called started. `--list_labels=no` runs the tests, and so does everything after `--`.
- doctest: `-ltc=1` and `--list-test-cases=0` run the tests, but the record said that they do not.

Directories on the command line:

- `--exclude` and `--include` take an absolute path too, and there is a note if a name fits no directory.
- There is a note if `--source` is a directory below the top of the CMake project.
- If records do not fit together, the message names a file that only one of them has.

## 0.6.11 (31 December 2026)

A fourth audit read all of the code again. It also tried random projects in which a file belongs to several programs, files and tests share their names, and programs mix frameworks, with `--direct`, `--ctest-arg`, `--config`, `--include` and `--exclude`. Each of these errors has a test that failed before.

Tests that never ran were called started:

- if a file ends the path of another one, as `util/x_test.cpp` does with `lib/util/x_test.cpp`, and both have a test in the same line or a Catch2 test with the same name,
- if a test in another program has the same name, with Catch2 before version 3, doctest before 2.3.6, and `TEST_P` in old versions of GoogleTest.

Tests were reported although they run:

- with short options of Catch2 in one word, as in `-sr compact`, and with `--shard-count:2`, where a `:` stands for the `=`,
- with the options `-p`, `-g` and `--premature-exit-guard-file` of newer versions of Catch2.

And the rest:

- In a file with a byte order mark the first line was not read. If that line includes the framework and nothing compiles the file, its tests were "Not checked" and the exit code was 0. In a CMake file, a `project()` or `if()` in the first line was overlooked.
- A line in a CMake file that begins with `if` inside a string, or has a tab after the `if`, was read wrongly.
- `--include third_party/mine` had no effect, because `third_party` was left out as a whole.
- If a name for `--direct` fits several programs, all their tests count as started. The record has a note about that now.

## 0.6.10 (31 December 2026)

This version changes only the Action. If you use it, update to `v0.6.10`.

- The Action built rsNeverRan from the directory of your project, and files in there could change that build or make it fail. It builds in the temporary directory of the runner now. The commands `record` and `report` still run in your project, so relative paths mean the same as before.

## 0.6.9 (31 December 2026)

A third audit read all of the code again, and tried random projects with three generators, random CMake files, several records at once and allow files. Each of these errors has a test that failed before.

Tests that never ran were called started:

- A filter in a wrapper or a script was overlooked, as in `cmake -E env GTEST_FILTER=A.* prog` and `sh -c "prog --gtest_filter=A.*"`.
- `--gtest-filter=A.*`, with a second `-` in place of the `_`, makes GoogleTest show its help and run nothing.
- The filter in a file for `--gtest_flagfile` was not read, nor the one in `TESTBRIDGE_TEST_ONLY`.
- `reset` in `ENVIRONMENT_MODIFICATION` was ignored.

Tests were not counted at all:

- with a function try block as their body, as in `TEST(A, B) try {} catch (...) {}`,
- with an `#if` between the name and the body,
- made with `GTEST_TEST_F`,
- in files that end in `.CPP`, `.ixx`, `.cppm`, `.ccm`, `.cxxm`, `.c++m` or `.mpp`.

Tests were judged wrongly:

- A program that is started by a relative path behind a wrapper or in a script, as in `sh -c "cd sub && ./prog"`, was reported as not started by CTest.
- A file or directory with a letter outside ASCII, a space, a parenthesis or the like in its name was called "named in no build file" or never added, although CMake names it under a condition.
- With Makefiles, everything in a directory whose name begins with a dot could not be checked.
- With Ninja and a directory that has a space in its name, tests in headers and unity builds were listed as not compiled although they ran. Ninja does not learn there which files the compiler read, and does not notice a changed header either. `record` does now.
- Tests of a unity build whose target was not built were only listed, not reported.
- If one record knew the framework of a test and another did not, the result depended on the order of the records.
- doctest takes `--no-run=0 -nr` for "run". The record said that nothing runs.
- A comment that begins in a `#define` after `'"'` was read as code.

And smaller things:

- A line in the allow file was called unused if an earlier line fits the same tests. A tab before the `#` was an error.
- If `record` was killed while it asked CTest, the log of the last test run stayed under another name. The next call puts it back.

## 0.6.8 (31 December 2026)

The first audit went on with the rest of the code, the Action and the scripts. Each of these errors has a test that failed before:

- `record` emptied `Testing/Temporary/LastTest.log` in the build directory, the log of the last test run. `ctest` does that even if it only lists the tests. The log is put aside now and comes back unchanged.
- If a command in CTest names the program twice, as in `valgrind --log-file=/build/t.log /build/t`, the wrong place was taken for the start, and the tests of the program could be reported by mistake. The same happened if another name begins like that of the program.
- Boost.Test leaves out tests of a suite if a filter selects the suite and something else in the same run needs a test in it. `--run_test=*` then runs one test of the suite, and all of them were called started. The filter `/` runs everything, and its tests were reported as never started.
- A Catch2 program that runs its tests instead of listing them was started five times. Now it is started once, and the record says what happened.
- If `record` was stopped with Ctrl+C on Linux or macOS while a test program listed its tests, that program went on.
- `--timeout 5m` was taken for 5 seconds, and a very large number for none.
- A comment or a string that ends in a backslash goes on in the next line. With Windows line ends a test in that line was counted. A test with a comment or such a backslash between its name and its parentheses was not seen at all.
- A list of Boost.Test in which many tests depend on each other took for ever, and so did one with a suite inside itself. A source file with one number of 600,000 characters or with thousands of `#else` took minutes.
- `report` ran out of memory if a CMake file had very many words in one comment or under one long condition, or tens of thousands of `else()`. With tens of thousands of files in a report it took very long.
- Control characters in the reason for a finding still reached the annotations of GitHub Actions.
- The result of `--json` was no valid UTF-8 if a test name or a file name was not. Such bytes are replaced by U+FFFD there.
- If the Action could not build rsNeverRan with Ninja or Visual C++, its log did not say why.

## 0.6.7 (31 December 2026)

Broken, very large and hostile input was tried: records, allow files, source trees, answers of CTest and lists of test programs. These errors were found:

- `report` crashed or ran out of memory if a CMake file had a line of about a million characters.
- A record could name a file outside the source, and `report` read it. With `/dev/zero` it used all memory. Such a record is refused now.
- Text from a record, such as the name of a test, could contain control characters or a line that GitHub Actions takes for a command. Control characters are replaced now, and such a line is changed so that it is only text.
- `-o` and `--json` replaced any file, also a source file named by mistake. Now `-o` replaces only an empty file or a record, `--json` only an empty file or an earlier result of its own.
- `record` waited forever for a test program that closed its output and went on. One that never stopped writing used all memory. Both are stopped now.
- On Windows, `git` was looked for in the current directory first. A project could have had its own `git.exe` started that way.
- An allow file from an editor that puts a byte order mark at the start lost its first line.

## 0.6.6 (31 December 2026)

A new test gives `gtest_add_tests()` 22 tests written in different ways, lets CTest run everything, and compares what ran with the record. The tables of command lines have more entries too, because the code was changed on purpose again and many of the changes went unnoticed. They found tests that were called started and never run:

- Two tests that begin in the same line were taken for one, by `record` and by `report`. If one of them ran, the other counted too. `gtest_add_tests()` leaves out the second one since CMake 3.30.
- An option that GoogleTest does not know, a typing error like `--gtest_fitler=A.*`, or `--gtest_filter A.One` without the `=`, makes it show its help and run nothing, and CTest calls that a pass. The report has a note about it.
- An empty filter, `--gtest_filter=` or an empty `GTEST_FILTER`, selects no test.
- `GTEST_TOTAL_SHARDS` and `GTEST_SHARD_INDEX` leave out the tests of the other shards. If only one of them is set, or the index is too high, GoogleTest stops with an error before the first test.
- A backslash in `--gtest_filter` is an ordinary character. A filter like `A.\One` does not select `A.One`.
- `--gtest_repeat=0` and `--gtest_list_tests=1` run nothing.
- `-f` and `--input-file` of Catch2 name a file with test specs, and only these tests run.

And tests that were judged wrongly the other way round:

- If a program has tests of two frameworks, a filter for one of them was applied to the tests of the other as well.
- If the first CTest entry of a program sets `GTEST_TOTAL_SHARDS`, the tests of the other shards were not found in the program.
- `GTEST_ALSO_RUN_DISABLED_TESTS=1` runs the tests with `DISABLED_`, and `--gtest_also_run_disabled_tests=0` does not.

A `CMakeLists.txt` that no recorded build read may build every file of a directory that a function gets, as in `file(GLOB files "${folder}/*")`. Test files below it were reported as named in no build file. Now they are listed.

The last line of a report said "Every test is in a recorded build" even if some of them are only in the allow file. Now it mentions that file.

A test that a macro of the project or `RegisterTest()` makes is still not counted. But if CTest does not start it, and its program has ordinary tests too, the report now has a note with its name and place.

## 0.6.5 (27 December 2026)

New tests give the discovery commands of CMake names with commas, semicolons, brackets, quotes and the like, let CTest run everything, and compare what ran with the record. They found tests that were called started and never run:

- `catch_discover_tests()` of Catch2 before 2.9.2 registers a name with a `[` as it is, and Catch2 reads that as a tag. Before 2.4.2 the same happened to a comma. Version 2.9.2 writes a backslash in front of both, but does not understand it. CTest reports a pass for all of these.
- A name in a Catch2 command that is in quotes, or that has a single backslash, does not select the test of that name.
- doctest does not find a test with a backslash in front of a comma in its name.

The note about a filter that selects no test was written only for doctest. Now GoogleTest and Catch2 have it too, with up to five of the filters. It is the only sign of a typed test that runs for one type and not for another, for example because GoogleTest reads the `::` in `Suite/std::string.Test` as a part of the filter.

The note also says when CMake took several names for one. That happens with an unpaired bracket, as in `random is in [0, 1)`, with Catch2 before 3.8 and with doctest.

If CTest cannot read its own files, the message says what CMake found wrong there instead of "bad JSON".

A program is asked for up to a minute what its filters mean, not up to 50 times.

## 0.6.4 (27 December 2026)

A build was refused as unfinished if CTest has an entry for a program that is not part of `all`, for example a target with `EXCLUDE_FROM_ALL` and `gtest_discover_tests()`. It is recorded now, and the tests of that program are reported with "Target exists but was never built". An entry for a program that no target makes is still a reason to refuse.

`doctest_discover_tests()` cuts the name of a test at a semicolon and registers the pieces. No piece selects a test, so the test never runs. It was reported before, and the note now says why.

## 0.6.3 (27 December 2026)

New tests compare what a record says about a CTest entry with what the program does when it is started that way, for 130 command lines of GoogleTest, Catch2, doctest and Boost.Test. They found tests that were called started and never run:

- doctest before 2.4.7 cannot select a test with a comma in its name. Its own `doctest_discover_tests()` registers the test all the same, CTest reports a pass, and nothing runs.
- A doctest filter `Scenario: x` without the two spaces in front of the name selects nothing either.
- An entry with `--help`, `--version`, `--count`, `--no-run` or a list option starts no test.
- A Boost.Test case that depends on a disabled one does not run, and neither does one named without its type, `typed` for `typed<int>`.
- `--run=x` is short for `--run_test=x`. `BOOST_TEST_RUN_FILTERS` counts only without that option.
- `--shard-count` of Catch2 with a fixed order leaves tests out.

And tests that were reported although they run:

- Boost.Test also runs what a chosen case depends on, and everything disabled in a chosen suite. `/x` and `a//x` are valid filters.
- If the first CTest entry of a GoogleTest program sets `GTEST_FILTER`, the other tests of that program were not found.
- A doctest, Catch2 or Boost.Test program that stops in the middle of its list is named now. The rest of its tests had been reported as left out by the linker.

Filters of Boost.Test with commas and colons are resolved now.

## 0.6.2 (27 December 2026)

Two false alarms from a trial with 100 new projects:

- `my_test(unit/DayTest)` counts as a mention of `unit/DayTest.cpp`, however short the name is.
- `test${SUFFIX}.cpp` counts as one of `test_debug_on.cpp` if `SUFFIX` is put together from other variables.

Errors found by reading the code and by changing it on purpose to see whether a test fails:

- Comments in brackets, `#[[ ... ]]`, were read as code. A file named only in there was listed and not reported.
- After an escaped quote such as `"\""` in a CMake file, the commands that follow were not recognised.
- `doctest_discover_tests(tests)` and similar commands counted as a sign that the directory `tests` is used.
- A finished Ninja build was refused if a program has a space in its name and a custom target runs in every build.
- `cmake -E env A=1 -- ./tests` in a custom target was not recognised as the step that starts the tests.
- Test names written as raw strings, `R"(...)"`, were read wrongly, and a test whose parenthesis is on the next line was not seen.
- A record with an unknown escape sequence was read instead of refused.

## 0.6.1 (26 December 2026)

A trial of the rule for unused `CMakeLists.txt` files found that it was too sure of itself:

- `subdirs(${DIRS})`, `include(${dir}/CMakeLists.txt)`, a call that goes over several lines, a loop variable called `PATH` or `ROOT`, and a function defined in one `CMakeLists.txt` and called from another can add a directory too.
- A macro of a module outside the project may add `test` in every project. `record` writes down which directories such modules add (`adds` in the JSON file).
- A `CMakeLists.txt` with no other above it is where somebody starts CMake, even without `project()`.
- macOS and Windows accept `CmakeLists.txt`. It is read now.
- Jamfiles, `xmake.lua`, premake files, Xcode projects and `Makefile.*` count as build files of another system. Tests named only in a Jamfile had been reported.

## 0.6.0 (26 December 2026)

A test file that is named only in a `CMakeLists.txt` nothing adds is reported with a cause of its own. The sixth trial found a project where 149 tests had never been built for this reason, and 0.5.1 had only listed them.

## 0.5.1 (26 December 2026)

A trial with precompiled headers found these errors:

- A forgotten test file that includes no framework, because a precompiled header does it for its neighbours, was only counted as "Not checked". It is judged by those neighbours now.
- Directories that Git ignores are skipped. A package manager had unpacked a large library into one project, and 3,252 of its tests were reported.
- A pattern like `"net/*.cpp"` that a project passes to its own CMake function counts as a mention, like `file(GLOB)`.
- Catch2's `-#` (file names as tags) is handed on when a CTest filter is resolved.
- With C++20 module scanning, a header written in every build made a finished build look unfinished.
- `report` needed five minutes for a source tree with 38,000 C++ files. Build files and includes are looked up by name now, and it takes 30 seconds.

## 0.5.0 (26 December 2026)

The report names the custom target or `POST_BUILD` step that starts a test program, and a larger mixed project is part of the test suite. That project and its smaller relatives found these errors, all fixed:

- Tests that get GoogleTest, Catch2 or doctest only through a precompiled header were not checked (seen with GCC and every generator).
- File names with letters outside ASCII did not match what GoogleTest lists. On Windows the program now runs with the UTF-8 code page.
- A build with `CMAKE_SUPPRESS_REGENERATION` could not be recorded.
- Visual Studio: a project with C++20 modules keeps its log under another name, so its headers were not seen. As a precaution, `/WHOLEARCHIVE:` before the name of a library is now read too.

Earlier versions are described in their release notes.
