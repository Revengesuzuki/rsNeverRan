<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/banner-light.webp"><img width="100%" src="docs/images/art/banner-dark.webp" alt="rsNeverRan. Your C++ suite is green. Which tests never ran? A new running shoe with a tag that says 0 km."></picture>

```console
$ ctest --test-dir build
100% tests passed, 0 tests failed out of 1

$ rsneverran record --build build --job linux -o linux.json
recorded 3 tests, 1 of them in this build

$ rsneverran report --source . linux.json
rsNeverRan 3.1.0, 1 recorded build: linux

       3  tests in the source
       1  in at least one recorded build
       1  File is named in no build file
       1  Compiled, but missing from the test binary

File is named in no build file
  tests/refund_test.cpp  1 test
    no CMake, Bazel, Make, Meson or GN file names it
      line 2  Refund.NeedsReceipt
Compiled, but missing from the test binary
  tests/tax_test.cpp  1 test
    run_tests links libshop_tests.a but does not contain tax_test.cpp.o
      line 2  Tax.RoundsUp

2 tests not in any recorded build.
```

Both missing tests in this example would fail if they ran. Nobody added one file to `CMakeLists.txt`. The other sits in a static library, and the linker drops an object that nothing refers to. CTest was never told about either of them.

rsNeverRan reads the GoogleTest, Catch2, doctest and Boost.Test cases straight from your `.cpp` files and looks for each of them in your builds. For [Python tests](#python-tests-that-no-job-ran) it does the same with the results of pytest. It compares nothing with an earlier run, so it also finds a test that has been missing since the day it was written.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/how-light.webp"><img width="100%" src="docs/images/art/how-dark.webp" alt="Three steps. Each build records the tests it has. The records are compared with your source. Tests that no build has are listed."></picture>

## Try it

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/install-light.webp"><img align="right" width="110" src="docs/images/art/install-dark.webp" alt=""></picture>

You need CMake 3.20, Git and a C++20 compiler to build rsNeverRan:

```sh
git clone https://github.com/Revengesuzuki/rsNeverRan
cmake -S rsNeverRan -B rsNeverRan/build -DCMAKE_BUILD_TYPE=Release -DRSNR_TESTS=OFF
cmake --build rsNeverRan/build --config Release
```

The program is then in `rsNeverRan/build`, or in `rsNeverRan/build/Release` with Visual Studio. Build your own project with its tests, go to its top directory and run the two commands of the example above. `record` looks at one finished build and writes down what became of every test. `report` reads that file and lists the tests that are in no build. `rsneverran --help` shows all options.

## Which projects it can read

Your project has to be built by CMake with Ninja, Ninja Multi-Config, one of the Makefile generators or Visual Studio. Xcode builds cannot be recorded. It has been tried on

- Linux with GCC 11 to 14 and Clang 18, GoogleTest 1.10 to 1.17, Catch2 2.4 to 3.16, doctest 1.0 to 2.5 and Boost.Test 1.83
- Windows with Visual C++ on GitHub's `windows-2025` runner, GoogleTest 1.15, Catch2 3.7, doctest 2.4 and Boost.Test 1.87, with Ninja, Ninja Multi-Config, NMake and Visual Studio 2026
- macOS 15 (Apple silicon) with Homebrew's GoogleTest, Catch2, doctest and Boost.Test

CMake 3.16 to 4.5 made the Makefile builds.

With the Visual Studio generator, only this repository and the projects of its test suite have been recorded, and no project of anybody else. One of the test projects is larger and mixes object libraries, unity builds, precompiled headers, shared libraries, renamed programs and file names with spaces. Every generator gives the same result for it. The ClangCL toolset, C++20 modules, and Debug and Release in one build directory were tried with one small project each.

## Tests that skip themselves

`GTEST_SKIP()` ends a test, and CTest calls the suite passed. If the graphics card, the server or the environment variable that the test asks for is missing in every CI job, it has never run, and nobody is told. CTest keeps what the programs wrote in `Testing/Temporary/LastTest.log`, so run your tests before `record`, and it reads that:

```console
$ ctest --test-dir build
100% tests passed, 0 tests failed out of 2

$ rsneverran record --build build --job linux -o linux.json
recorded 3 tests, 2 of them in this build. 1 more skipped itself when CTest ran them

$ rsneverran report --source . --all linux.json
rsNeverRan 3.1.0, 1 recorded build: linux

       3  tests in the source
       2  in at least one recorded build
       1  Started, but skipped itself in every recorded run (not a failure)

Started, but skipped itself in every recorded run
  tests/render_test.cpp  1 test
    it skipped itself: no graphics card
      line 3  Render.Shadows

No failure; 1 test not in any recorded build for the reasons above.
```

One job in which the test comes to its end is enough. With `--strict` such a test fails the run, and `--allow` accepts it with a reason. This works with GoogleTest, with `SKIP()` of Catch2, and with a precondition of Boost.Test if the program is started with `--log_level=test_suite` or more. doctest has nothing like it. CTest keeps only the log of its last run. If you start it several times, copy the log in between and add the copies with `--log FILE`. Without a log every test that CTest starts counts, as before.

## Checks that no run reached

A test can run and pass without checking anything. The loop around its `EXPECT_EQ` had nothing to go through, an `if` was false on every CI machine, or a `return` came first. Build your tests with `--coverage` in one or more jobs, and rsNeverRan names those lines:

```console
$ cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=--coverage
$ cmake --build build && ctest --test-dir build
100% tests passed, 0 tests failed out of 2

$ rsneverran record --build build --job linux -o linux.json
recorded 2 tests, 2 of them in this build
in the tests that ran, 2 of 3 lines with a check were never reached

$ rsneverran report --source . --all linux.json
rsNeverRan 3.1.0, 1 recorded build: linux

       2  tests in the source
       2  in at least one recorded build
       3  lines with a check, in tests that ran with coverage
       2  Checks that no run with coverage reached, although their test ran (not a failure)

Checks that no run with coverage reached, although their test ran
  tests/order_test.cpp  Order.EveryPriceIsPositive
      line 6  EXPECT_GT(price, 0)
  tests/order_test.cpp  Order.KnowsTheMonths
      line 13  EXPECT_EQ(month("de_DE"), "Mai")

Every test is in a recorded build.
```

A coverage report counts these lines among thousands of others. Here you get only the checks, only in tests that ran, and only those that none of your jobs reached. One job is enough to take a line off the list. With `--strict` they fail the run, and a line in the file for `--allow` accepts all of a test.

This works with GCC and Clang, whose data `gcov` or `llvm-cov` reads. `record` takes the one that belongs to the compiler of the build. If it does not find it, name it with `--gcov`. `EXPECT_` and `ASSERT_`, `CHECK` and `REQUIRE` and the ones of Boost.Test count, also macros of your own with such a name. `FAIL()`, `EXPECT_TRUE(false)` and `EXPECT_FALSE("no")` do not, because they stand where nothing should come.

## Python tests that no job ran

pytest tells you about the tests it ran. It says nothing about the ones it never saw. In this example a CI step names `tests/test_cart.py`, and everything in it is green:

```console
$ pytest -q tests/test_cart.py --junitxml=results.xml
2 passed, 1 skipped in 0.01s

$ rsneverran record --pytest results.xml --job linux -o linux.json
recorded 6 tests, 2 of them in this run. 1 more skipped itself when the tests ran

$ rsneverran report --source . linux.json
rsNeverRan 3.1.0, 1 recorded run: linux

       6  tests in the source
       2  in at least one recorded run
       1  A later test with the same name replaces it
       1  In a class that pytest does not collect
       1  No run of pytest has a test of the file
       1  Started, but skipped itself in every recorded run (not a failure)

A later test with the same name replaces it
  tests/test_cart.py  1 test
    line 13 defines test_discount again
      line 6  test_discount
In a class that pytest does not collect
  tests/test_cart.py  1 test
    pytest collects Test* and children of unittest.TestCase, not a class named CartTests
      line 10  CartTests::test_empty
No run of pytest has a test of the file
  tests/test_refund.py  1 test
    no result names a test of this file
      line 1  test_refund

1 test in the groups marked "not a failure"; --all lists them.
3 tests not in any recorded run.
```

`record` reads the test functions from your `.py` files and compares them with the file that pytest writes. It starts no Python, imports nothing and needs no CMake build. It follows classes and functions that a file takes from another one, so a test in a shared base class counts if one of its children ran it. For `python_files`, `python_classes`, `python_functions`, `testpaths`, `norecursedirs` and `addopts` it reads the same settings file as pytest.

Run it in every job and give all records to one `report`, as described in the next section. If a job has C++ tests as well, use `--build` and `--pytest` together. If one job runs pytest several times, repeat `--pytest`.

## One record per CI job

A test for Windows is never in your Linux build, and that is fine as long as some job has it. So run `record` in each job, after the tests and before anything changes the source, and give all the files to one `report`:

```sh
rsneverran report --source . linux.json windows.json
```

If the build directory has several configurations and more than one of them is built, name the one you mean: `--config Release`. Record each configuration right after you build it, because `gtest_discover_tests()` keeps one list for all of them, that of the last build.

A test counts as present if any record contains it. Records of builds and of pytest can be mixed. The records must come from the same commit. If a test file differs, `report` stops.

`record` runs your test binaries, but only those that contain tests and only to list them. It refuses a build that is not finished, because a missing object file and a test lost by the linker look the same from outside.

A program with a `main()` of its own that does not pass its arguments to the framework runs its tests when it is asked for the list. `record` starts it once, notices that, and its tests could not be checked.

If your tests need a display, start `record` as you start them, for example with `xvfb-run`. Most programs list their tests without one. If one does not, its tests could not be checked and the exit code of `report` is 2.

### What it starts and what it changes

`record` starts your test programs and CTest, both only to list tests. It also starts Ninja if the build uses it, always with `-n`, `git ls-files`, CMake if the build has a `file(GLOB ... CONFIGURE_DEPENDS)` to check, and `gcov` or `llvm-cov`, which only reads, if there is coverage. With `--pytest` alone, `git ls-files` is all it starts. `report` starts nothing. Neither of them connects to a network.

The only file that stays is the one you name with `-o` or `--json`. An existing file is replaced only if rsNeverRan wrote it. Everything else goes into a temporary directory that is removed at the end, also the coverage data that programs built with `--coverage` or `-fprofile-instr-generate` write when they list their tests. CTest empties its `LastTest.log` even for a list, so `record` moves that log aside and back again. Two things are not in its hands: what the code of your test programs does before their `main()`, and the note that CMake leaves in the build directory when a `CONFIGURE_DEPENDS` pattern matches a new file.

If you interrupt `record` or CI cancels it, it cleans up first and stops the program it has started. After a `kill -9` a directory `rsneverran-...` stays in the temporary directory, and the log may still have the name `LastTest.log.rsneverran`. The next `record` puts it back.

## In GitHub Actions

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/action-light.webp"><img align="right" width="110" src="docs/images/art/action-dark.webp" alt=""></picture>

`record` goes after the test step of each job, and one more job merges the files:

```yaml
jobs:
  test:
    strategy:
      matrix:
        compiler: [g++, clang++]
    runs-on: ubuntu-24.04
    steps:
      - uses: actions/checkout@v7
      # install Ninja and your libraries, then:
      - run: cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=${{ matrix.compiler }}
      - run: cmake --build build
      - run: ctest --test-dir build --output-on-failure
      - uses: Revengesuzuki/rsNeverRan@v3.1.0
        with:
          command: record
          job: ${{ matrix.compiler }}
      - uses: actions/upload-artifact@v7
        with:
          name: record-${{ matrix.compiler == 'g++' && 'gcc' || 'clang' }}
          path: rsneverran.json

  never-ran:
    needs: test
    runs-on: ubuntu-24.04
    steps:
      - uses: actions/checkout@v7
      - uses: actions/download-artifact@v8
        with:
          path: records
      - uses: Revengesuzuki/rsNeverRan@v3.1.0
        with:
          command: report
          records: records/*/rsneverran.json
```

For Python, `record` takes the results in place of a build:

```yaml
      - run: pytest --junitxml=results.xml
      - uses: Revengesuzuki/rsNeverRan@v3.1.0
        if: ${{ !cancelled() }}
        with:
          command: record
          pytest: results.xml
          job: ${{ matrix.python }}
```

The report prints one GitHub annotation per file and writes a table to the job summary. Other options go into `args`, one word per line. The Action needs no permission but `contents: read`. It builds rsNeverRan from source in the temporary directory of the runner and downloads nothing else. This repository checks itself [the same way](.github/workflows/ci.yml).

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## What fails and what is only listed

| Cause | Exit code 1 |
|---|---|
| No build file names the source file, or it is commented out | yes |
| Only a `CMakeLists.txt` names it that no other CMake file adds | yes |
| Its target exists but was not built | yes |
| The binary has the test, but CTest does not start it | yes |
| The object was compiled, but the linker left it out | yes |
| Python: a later test with the same name replaces it | yes |
| Python: its class has an `__init__()`, a name that pytest does not collect, or `__test__ = False` from a base | yes |
| Python: pytest read the file, but the test is in no result, for example because of `-m` or `-k` | yes |
| Python: no result names a test of the file | yes |
| Python: `testpaths`, `norecursedirs`, `--ignore` in `addopts`, `collect_ignore` or `collect_ignore_glob` leaves the file out | with `--strict` |
| CMake names the file under a condition no recorded build met | with `--strict` |
| Only a file rsNeverRan does not interpret names it, such as a Makefile, a Jamfile or a Bazel `BUILD` file | with `--strict` |
| `#if` removed the test in every recorded build | with `--strict` |
| The test skipped itself every time that CTest or pytest ran it | with `--strict` |
| The test ran, but a check in it was never reached | with `--strict` |
| `DISABLED_`, a hidden tag, `DISABLED` in CTest, or `__test__ = False` | no |

A test that is only listed appears in the report, but the exit code stays 0. Exit code 2 means something could not be checked: an unfinished build, a binary that would not list its tests, a record from another commit, a build with none of the tests in it, or a project that calls `enable_testing()` and then registers no test. It never counts as a pass.

If CI starts a binary without CTest, tell `record` with `--direct NAME`. When a custom target or a `POST_BUILD` command of the project starts it, the report names that step and the option to add. A program started through a script or a tool like Valgrind is not recognised.

A passing CTest entry can run nothing. GoogleTest, doctest and Catch2 before version 3 call it a pass if a filter selects no test. GoogleTest also shows its help and calls that a pass if it does not understand an option, for example `--gtest_filter A.One` without the `=`. `gtest_discover_tests()` and its relatives write filters that select nothing for some names:

- GoogleTest takes `:` and `-` in a name for parts of the filter. A typed test never runs that way if its own `GetName` calls the type `std::string` or `big-endian`.
- doctest before 2.4.7 cannot select a test with a comma in its name. A semicolon is a problem with newer versions too, because CMake cuts the name there.
- `catch_discover_tests()` of Catch2 before 2.9.2 registers `[` in a name as if it were a tag. Before 3.4 a semicolon or a backslash in a name leaves the test out. Before 3.8 an unpaired bracket, as in `random is in [0, 1)`, leaves out the test and all tests after it.

`gtest_add_tests()` does not ask the program. It searches the source files for `TEST` and the like, and CTest gets no entry that starts these:

- a test in a header or in a file that is not in its list, or one that a macro makes,
- a test with a comment between its parentheses,
- a `TEST_P` whose `INSTANTIATE_TEST_SUITE_P` has an empty first argument,
- before CMake 3.30 a test whose parentheses span several lines or have a tab in them,
- since CMake 3.30 the second test in one line, and one in the last line of a file without a line end.

rsNeverRan works out which tests a filter selects, or asks the program, and reports the others. It also finds a filter that comes through `cmake -E env`, `env` or a script for `sh -c`. If that script takes the arguments from a variable, all tests of the program count as started. If a typed test runs for one type and not for another, it counts as started, and the report has a note with the filter that selects nothing.

If a test is left out on purpose, put it in a file for `--allow`, with the reason:

```
tests/gpu_test.cpp            # needs a graphics card
tests/net_test.cpp Proxy.*    # run by hand before a release
```

A line that no longer matches anything is mentioned in the report.

## Where it can be wrong

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/limits-light.webp"><img align="right" width="110" src="docs/images/art/limits-dark.webp" alt=""></picture>

"Not in any recorded build" is about the builds you recorded. The test may run in a job you did not record or in another build system.

### Reading the source

- Macros are not expanded. A test created by your own macro or with `RegisterTest()` is not counted. If CTest does not start it, and its program has ordinary tests too, the report has a note with its name.
- Boost.Test cases that are registered by hand with `BOOST_TEST_CASE` are not seen.
- Directories with names like `third_party` or `external`, Git submodules and directories that Git ignores are skipped. The report names them. `--include DIR` reads one anyway, and `--exclude DIR` leaves one out. Both are named relative to `--source`, and all jobs need the same ones. Without a `git` program, ignored directories are read like the rest.
- A test file that includes no test framework may rely on a precompiled header. If nothing compiles the file, rsNeverRan judges it by the precompiled header of the tests in its directory or the ones above. If those have none, its tests are counted as "Not checked".
- A source file in UTF-16 is read only if it begins with a byte order mark.
- A file compiled with `DOCTEST_CONFIG_DISABLE` has no test cases. They are listed like those behind `#if`.

### Not tried

- The Visual Studio generator was not tried on any project of somebody else.
- Python projects of other people were only tried on Linux, with pytest 7.4, 8.4 and 9.2.
- The notes about an option that GoogleTest does not understand and about tests from macros or `RegisterTest()` came with 0.6.6. None of the 18 projects recorded since then has such an option. One project of somebody else has such a test, and the note about it is right.

### Tests that skip themselves

In doubt a test counts as run. That is so

- if only a section of a Catch2 test calls `SKIP()`, because its report does not say whether another section ran,
- with `--gtest_brief=1`, a listener that replaces GoogleTest's own output, or a reporter of Catch2 other than `console`, because the names of skipped tests are not in the output,
- if a program ends before it starts a test and CTest calls that skipped because of `SKIP_RETURN_CODE`,
- if CI starts the program without CTest,
- if the program was built again after the last run of CTest. There is a note then.

A test that does part of its work before it skips itself is listed too.

### Checks that no run reached

- Only lines are counted. `if (x) EXPECT_TRUE(y);` in one line counts as reached when the `if` is, and so does a test in a single line.
- Checks outside of a test, in a helper function or a fixture, are not looked at.
- The compiler makes no code for some lines, such as those in a lambda that nobody calls or in a template that nothing uses. They are not listed.
- GCC 11 and later count the end of a range-based loop at the last line in it. If that is a check without braces around it, as in `for (int x : list) EXPECT_GT(x, 0);` on two lines, it counts as reached. With braces it does not.
- Optimized code and the data of Clang call some lines reached that were not. Build with `-O0` for the fullest list. The other way round, a line that was reached and is listed all the same, did not come up in the trials.
- What a test does in another process, as in `EXPECT_DEATH`, is left out, and so is a test that calls `fork()` itself. A helper of yours that calls it goes unnoticed: a check in the new process is listed if that ends with `_exit()`. A program that crashes or is killed writes no coverage.
- If the coverage of one object is older than the object or cannot be read, the checks in its files are not listed, and `record` says so.
- The data add up over all runs since the last build. Visual C++ has none that `gcov` could read.

### Python tests

- Only functions that are written in a `.py` file count. Tests that a plugin, a loop or `type()` makes, doctests and the cases of `runTest()` are in the results and not in the source. `record` says how many there are.
- If the same name stands in an `if` and its `else`, the results do not say which of the two ran, so both count as run. The same is true if a file imports a test under a condition.
- Where Python would look for a module is not known. If two files fit an import equally well, a test in one of them can count as run because of the other.
- A test in which one subtest skips, or that skips while it is cleaned up, looks in the results as if it had skipped as a whole. It is listed as skipped unless it ran without that in another job.
- If pytest stops early, because of `-x`, a crash or a timeout, the tests after that are reported. If it could not import a file and ran nothing at all, `record` refuses the results.
- A star in `collect_ignore_glob` and any string in a `conftest.py` with `collect_ignore` count as a name of something to leave out, also if the code uses them for something else.
- Options on the command line of pytest, such as `-c` or `-o`, are not in the results. If they change what pytest collects, the cause can be wrong. Whether a test ran does not depend on it.
- A test function in a file whose name pytest does not collect is no test. If the file stands next to test files and nothing imports it, there is a note.
- Virtual environments, hidden directories, `node_modules` and what Git ignores are not read.
- The names in the results are relative to pytest's `rootdir`. `record` works out which directory that is. If two fit equally well, name it with `--rootdir`.

### Finding the cause

- A file named only in a Makefile, a Jamfile, a Bazel `BUILD` file or a Visual Studio project is listed, not reported, even if nobody uses that file any more.
- A `CMakeLists.txt` counts as never used only if there is no doubt. No build read it, it has no `project()` of its own, and there is another `CMakeLists.txt` above it. No CMake file names its directory or could add it in a loop, and no CMake module from outside the project that the build used does either. If one of these is unclear, its tests are listed and not reported.
- A test whose suite name is itself a macro cannot be found in an object file. If the linker drops it, the cause is wrong or missing.
- doctest before 2.3.6 lists its tests without a file and a line. If two files in one program use the same test name and one of the tests is lost, nothing is reported.
- If a project does not use CTest at all, every test in a finished binary counts as started. So does every case of a Boost.Test program whose `--run_test` filter has labels, `!` or `+`. The report says so.
- CMake before 3.20 looks for the headers of a Makefile build itself and does not understand `#if`. A test in a header that is included under a condition can then end up as "could not be checked".

### Is the build finished?

- A custom target that runs in every build, for example to write the Git version into a header, makes Ninja want to build again every time. rsNeverRan then compares the times of the files. It does not know whether the custom target would write something new.
- With Makefiles and Visual Studio, only compiling, linking and CMake itself are checked for being up to date. If the input of another custom command changed after the build, rsNeverRan does not notice.
- If a project sets `CMAKE_SUPPRESS_REGENERATION`, CMake does not write down which files it read. rsNeverRan then checks only that no `CMakeLists.txt` changed after the build. It does not notice a changed `.cmake` file.
- With GNU ld, Ninja and a recent CMake, a build is called unfinished if a directory or source file has a space in its name. The linker writes a list of its inputs that Ninja misreads, so Ninja itself wants to link again every time. Configure with `-DCMAKE_LINK_DEPENDS_USE_LINKER=OFF`.
- With Visual C++ and Ninja, a build is called unfinished if letters outside ASCII are in the path of a header, because Ninja wants to compile such files again every time. Visual Studio's generator can be used instead.
- With Visual Studio, a change of compiler options after the build is not noticed. Visual Studio does not record the headers it reads in the temporary directory and in `AppData`, so a project in there gets exit code 2.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## How often it is wrong

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/measured-light.webp"><img align="right" width="110" src="docs/images/art/measured-dark.webp" alt=""></picture>

### Reported, but fine

It was run on open-source projects, one trial after the other, and corrected after each. The numbers are tests, counted after the corrections. The last column says how many more were reported by mistake before them. A dash means that the number was not kept.

| Projects | In the source | In a build | Only listed | Not checked | Reported | By mistake at first |
|---|---:|---:|---:|---:|---:|---:|
| 39 with GoogleTest or Catch2, in 60 builds with the options of their CI | 11,791 | 10,831 | 588 | 305 | 67 | 645 |
| 26, each with Ninja, Ninja Multi-Config and Makefiles | 10,333 | – | – | – | 51 | 0 |
| 22 with doctest and 26 with Boost.Test | 12,422 | 11,328 | 465 | 47 | 582 | 0 |
| 29 with precompiled headers | 5,174 | 4,689 | 354 | 90 | 41 | 3,421 |
| 24 with Qt, SDL3, vcpkg or a virtual display | 7,213 | 6,838 | 153 | 63 | 159 | 0 |
| 11 that could be built out of 40, taken in a random order | 7,136 | 5,462 | 1,049 | 0 | 625 | 0 |
| 33 that could be built out of 100, by rules written down before the first build | 6,454 | 5,857 | 592 | 0 | 5 | 6 |
| 16 that could be built out of 120, by the same rules | 8,298 | 6,791 | 888 | 9 | 610 | 0 |
| 24 with doctest that could be built out of 60, by the same rules | 1,473 | 1,435 | 28 | 3 | 7 | 0 |
| 15 that could be built out of 142, mostly chosen for how they register tests, by the same rules | 2,531 | 2,075 | 454 | 0 | 2 | 55 |

All 2,149 tests in the column "Reported" were checked by hand and are real:

- 1,660 are in files that no build file names, or that are commented out there.
- 357 are in directories whose `CMakeLists.txt` no CMake file adds. 149 of them are in one project, 104 each in two others.
- 132 are in programs that CTest does not start, or does not start for this test. At least 66 of these are left out on purpose, because they are benchmarks or belong to a filter. They should go into an `--allow` file. Two others are in a large project where `gtest_add_tests()` overlooks a test whose arguments go over two lines.

The last four rows are the best measure of what to expect. There the released version made its first pass on projects chosen by a hash. 0.6.1 reported 37 tests in 6 of the 36 projects that were built, and 15 of them in 2 projects were false alarms. 9 of the 15 are not in the table, because that project was built without its tests. Both causes are corrected in 0.6.2. That version reported 610 tests in 2 of 18 projects, none by mistake. But 601 of them are in one project. It is a copy of another one that was probably in an earlier row, so this row adds less than its number suggests. 0.6.3 reported 7 tests in 3 of 24 projects with doctest, none by mistake. 6 of them have a semicolon in the name. In the last row, 0.6.5 and 0.6.6 reported the same 57 tests in 2 of 15 projects. 55 of them, all in one project, were false alarms: they are built only with an option that was off. 0.6.6 lists them now.

Each false alarm came from a habit of one project: programs with a version number that CTest starts through a symbolic link, file names put together in a loop, a library unpacked into a directory that Git ignores (3,252 tests), a pattern like `"net/*.cpp"` passed to a project's own CMake function, Catch2 tests started by file name (`-#`), a file name with a part that is put together from several variables, a function that builds every file of the directory it is given. All have a test now. Other projects will have habits that nobody has thought of yet.

The rule for a `CMakeLists.txt` that is never used got a trial of its own on 612 projects, from a list that was fixed before the first of them was looked at. Most of them do not build here, but CMake can tell which files it goes through until it stops. It went through 4,022 `CMakeLists.txt` files. Version 0.6.0 would have called 7 of them unused, version 0.6.1 none. In 19 of the projects, version 0.6.1 finds 150 test files that only an unused `CMakeLists.txt` names. By hand, that is true for 140. The other 10 belong to a project that needs a CMake module of its own organisation, and a macro in there adds the directory `test`. `record` reads such modules in a finished build, but this project could not be built.

The builds were made on Linux with Ninja. The three generators of the second row gave the same result for every test. So did 22 projects of the fourth and fifth row that were built again with Makefiles, 13 of them with Clang. 4 projects with 1,014 tests were built again on Windows with Visual C++, with Ninja, NMake and Ninja Multi-Config. The results were the same, and nothing was reported.

Projects that did not build here say nothing and are not in the table: about 30 for the third row, about 70 for the fourth, 32 for the fifth, 29 of the 40 for the sixth, 67 of the 100 for the seventh, 104 of the 120 for the eighth, 36 of the 60 for the ninth and 127 of the 142 for the last. Of the 29, 21 did not configure, compile or link in 7 minutes, 5 built without their tests, and 3 were refused: Ninja never calls two of them finished, and one builds its tests only with a target of its own. Of the 67, 47 did not configure, 15 did not compile or link, 2 took more than 10 minutes, and 3 were built without their tests. Of the 104, 78 did not configure, mostly for a missing library, 20 did not compile or link, 3 took more than 8 minutes, 2 were built without their tests, and 1 was refused because its tests need a target of their own. 0.6.4 records such a build. Of the 36, 19 did not configure, 9 did not compile or link, 1 took more than 5 minutes, and 7 were built without their tests.

Another 60 projects were chosen because their test names have commas, semicolons, brackets or `::` in them, so they show what such names do and not how often it happens. 15 could be recorded, with 5,068 tests. 122 were reported in 2 of them, none by mistake: 4 are left out on purpose, and 118 come after a name with an unpaired bracket. In two projects that were built by hand, CTest reports only passes although 4 of 14 tests with doctest 2.4.5 and 6 of 81 typed tests with GoogleTest run nothing.

The tests with doctest in the third row were counted before 0.6.3. Some of them may have a comma in the name and never run, which was not noticed then.

### Missing, but not reported

In 15 of the projects of the first row, tests were taken out of the build on purpose, one way at a time: a file deleted from a CMake list or commented out, an object left out by the linker, a CTest entry removed, a target not built, a test put behind `#if`.

| 193 cases | |
|---|---:|
| Reported as failures | 121 |
| One file reported with only some of its tests | 1 |
| Exit code 2, could not be checked | 38 |
| Listed because they are behind `#if` or a CMake condition | 32 |
| Listed with the wrong cause | 1 |
| Not noticed | 0 |

The first run did not notice 4 cases in a project that calls `enable_testing()` in a subdirectory.

In 28 of the projects with precompiled headers, a running test file of every test directory was copied under a new name that no build file has. Of these 96 copies, 81 were reported, 13 made the build unfinished (exit code 2), and 2 were listed because a pattern in CMake matches them. Without their `#include` lines, 45 of the copies went unnoticed at first, because only the precompiled header made them compile. Now 43 of these are reported and 2 listed.

The Git history of 24 projects has 149 commits that add a forgotten test file to CMake. In the versions before them, 402 test files are known to be missing. rsNeverRan reports 230 and lists the other 172, because a Makefile, a Bazel file or something similar names them. The rules were corrected on these commits, so this shows what was learned and not what to expect. The old versions were only read, not built.

### Checks, compared with markers

Six open-source projects with GoogleTest, Catch2 or doctest were built with GCC 13, `--coverage` and `-O0` on Linux, and their tests started once. They have 16,451 lines with a check in tests that ran, and 26 of these, in 2 projects, are listed. Then a copy of each project was built without coverage and with a marker in front of 16,440 of the checks. The other 11 stand in the middle of a line. The markers agree with the list on every line: the 26 were not reached, the others were. 20 of the 26 need a locale that the machine does not have.

Two of the projects were built again with Clang 18, and one with `-O3`. Nothing was listed that had been reached. With `-O3`, 2 of the 26 lines were missing from the list.

These projects are well tested, so the numbers do not say how often it happens elsewhere. On macOS only the tests of rsNeverRan itself were run.

### Python tests, compared with a log

17 open-source projects from PyPI were run once with pytest on Linux. A small plugin wrote down the source line of every test function that was started, and that list was compared with the record.

| 17 projects | Tests |
|---|---:|
| In the source | 17,992 |
| In the results | 16,602 |
| Skipped themselves, mostly because a package was not installed | 828 |
| Left out by the settings of pytest | 109 |
| Reported | 453 |

The log and the record agree on every one of them. 448 of the 453 have a marker that the project itself deselects in `addopts`, so somebody has to start them on purpose. The other 5 are methods called `test_...` in a class that is no test class, and pytest has never started them. Before a correction, one function in a module that has doctests was reported by mistake.

Three more projects said nothing: one has no tests in its archive, one needs modules that were not installed, and one took too long.

## Licence

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/license-light.webp"><img align="right" width="110" src="docs/images/art/license-dark.webp" alt=""></picture>

[GPL-3.0-or-later](LICENSE). Keep the [NOTICE](NOTICE) file and its credit to Revengesuzuki in copies and changed versions.
