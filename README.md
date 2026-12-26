# Your C++ suite is green. Which tests never ran?

```console
$ ctest --test-dir build
100% tests passed, 0 tests failed out of 1

$ rsneverran record --build build --job linux -o linux.json
recorded 3 tests, 1 of them in this build

$ rsneverran report --source . linux.json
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

rsNeverRan reads the GoogleTest, Catch2, doctest and Boost.Test cases straight from your `.cpp` files and looks for each of them in your builds. It needs no earlier report to compare with.

## What it needs

Your project has to be built by CMake with Ninja, Ninja Multi-Config, one of the Makefile generators or Visual Studio. Xcode builds cannot be recorded. rsNeverRan itself needs CMake 3.20 and a C++20 compiler.

```sh
cmake -S . -B build -DRSNR_TESTS=OFF
cmake --build build
```

It has been tried on

- Linux with GCC 11 to 14 and Clang 18, GoogleTest 1.14, Catch2 2.13 and 3.4, doctest 1.0 to 2.5 and Boost.Test 1.83
- Windows with Visual C++ on GitHub's `windows-2025` runner, GoogleTest 1.15, Catch2 3.7, doctest 2.4 and Boost.Test 1.87, with Ninja, Ninja Multi-Config, NMake and Visual Studio 2026
- macOS 15 (Apple silicon) with Homebrew's GoogleTest, Catch2, doctest and Boost.Test

CMake 3.16 to 4.5 made the Makefile builds. With the Visual Studio generator, only this repository and the projects of its test suite have been recorded. One of these projects is larger and mixes object libraries, unity builds, precompiled headers, shared libraries, renamed programs and file names with spaces. Every generator gives the same result for it. The ClangCL toolset and C++20 modules were tried with one small project each.

## One record per CI job

A test for Windows is never in your Linux build, and that is fine as long as some job has it. So run `record` in each job, after the build and before anything changes the source, and give all the files to one `report`:

```sh
rsneverran report --source . linux.json windows.json
```

If the build directory has several configurations and more than one of them is built, name the one you mean: `--config Release`.

A test counts as present if any record contains it. The records must come from the same commit. If a test file differs, `report` stops.

`record` runs your test binaries, but only those that contain tests and only to list them. It refuses a build that is not finished, because a missing object file and a test lost by the linker look the same from outside.

If your tests need a display, start `record` as you start them, for example with `xvfb-run`. Most programs list their tests without one. If one does not, its tests could not be checked and the exit code of `report` is 2.

## In GitHub Actions

`record` goes after the build step of each job, and one more job merges the files:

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
      - uses: Revengesuzuki/rsNeverRan@v0.6.0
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
      - uses: Revengesuzuki/rsNeverRan@v0.6.0
        with:
          command: report
          records: records/*/rsneverran.json
```

The report prints one GitHub annotation per file and writes a table to the job summary. Other options go into `args`, one word per line. This repository checks itself [the same way](.github/workflows/ci.yml).

## What fails and what is only listed

| Cause | Exit code 1 |
|---|---|
| No build file names the source file, or it is commented out | yes |
| Only a `CMakeLists.txt` names it that no other CMake file adds | yes |
| Its target exists but was not built | yes |
| The binary has the test, but CTest does not start it | yes |
| The object was compiled, but the linker left it out | yes |
| CMake names the file under a condition no recorded build met | with `--strict` |
| Only a file rsNeverRan does not interpret names it, such as a Makefile or a Bazel `BUILD` file | with `--strict` |
| `#if` removed the test in every recorded build | with `--strict` |
| `DISABLED_`, a hidden tag, or `DISABLED` in CTest | no |

Exit code 0 means nothing was found. Exit code 2 means something could not be checked: an unfinished build, a binary that would not list its tests, a record from another commit, a build with none of the tests in it, or a project that calls `enable_testing()` and then registers no test. It is never reported as a pass.

If CI starts a binary without CTest, tell `record` with `--direct NAME`. When a custom target or a `POST_BUILD` command of the project starts it, the report names that step and the option to add. A program started through a script or a tool like Valgrind is not recognised.

If a test is left out on purpose, put it in a file for `--allow`, with the reason:

```
tests/gpu_test.cpp            # needs a graphics card
tests/net_test.cpp Proxy.*    # run by hand before a release
```

A line that no longer matches anything is mentioned in the report.

## Where it can be wrong

- Macros are not expanded. A test created by your own macro is not seen.
- "Not in any recorded build" is about the builds you recorded. The test may run in a job you did not record or in another build system.
- Directories with names like `third_party` or `external`, Git submodules and directories that Git ignores are skipped. The report names them. `--include DIR` reads one anyway. Without a `git` program, ignored directories are read like the rest.
- A test file that includes no test framework may rely on a precompiled header. If nothing compiles the file, rsNeverRan judges it by the precompiled header of the tests in its directory or the ones above. If those have none, its tests are counted as "Not checked".
- A `CMakeLists.txt` counts as never used only if no build read it, it has no `project()` of its own, and no CMake file names its directory or could add it in a loop. If one of these is unclear, its tests are listed and not reported.
- A custom target that runs in every build, for example to write the Git version into a header, makes Ninja want to build again every time. rsNeverRan then compares the times of the files. It does not know whether the custom target would write something new.
- With Makefiles and Visual Studio, only compiling, linking and CMake itself are checked for being up to date. If the input of another custom command changed after the build, rsNeverRan does not notice.
- CMake before 3.20 looks for the headers of a Makefile build itself and does not understand `#if`. A test in a header that is included under a condition can then end up as "could not be checked".
- If a project sets `CMAKE_SUPPRESS_REGENERATION`, CMake does not write down which files it read. rsNeverRan then checks only that no `CMakeLists.txt` changed after the build. It does not notice a changed `.cmake` file.
- With GNU ld, Ninja and a recent CMake, a build is called unfinished if a directory or source file has a space in its name. The linker writes a list of its inputs that Ninja misreads, so Ninja itself wants to link again every time. Configure with `-DCMAKE_LINK_DEPENDS_USE_LINKER=OFF`.
- With Visual C++ and Ninja, a build is called unfinished if letters outside ASCII are in the path of a header, because Ninja wants to compile such files again every time. Visual Studio's generator can be used instead.
- With Visual Studio, a change of compiler options after the build is not noticed. Visual Studio does not record the headers it reads in the temporary directory and in `AppData`, so a project in there gets exit code 2.
- doctest before 2.3.6 lists its tests without a file and a line. If two files in one program use the same test name and one of the tests is lost, nothing is reported.
- If a project does not use CTest at all, every test in a finished binary counts as started.
- A file named only in a Makefile, a Bazel `BUILD` file or a Visual Studio project is listed, not reported, even if nobody uses that file any more.
- A test whose suite name is itself a macro cannot be found in an object file. If the linker drops it, the cause is wrong or missing.
- Boost.Test cases that are registered by hand with `BOOST_TEST_CASE` are not seen. A `--run_test` filter with labels, commas, `!` or `+` is not resolved: all cases of that program count as started, and the report says so.
- A file compiled with `DOCTEST_CONFIG_DISABLE` has no test cases. They are listed like those behind `#if`.

## How often it is wrong

### Reported, but fine

It was run on 39 open-source projects it had not seen before, in 60 builds with the options from the projects' own CI files. Optimisation was turned down to save time, and only Linux jobs could be copied.

| | Tests |
|---|---:|
| In the source | 11,791 |
| In at least one build | 10,831 |
| Listed, not a failure | 588 |
| Could not be checked (2 projects) | 305 |
| Reported as failures | 67 |

All 67 were checked by hand and are real. No build file names the files they are in.

This is the result after two corrections. The first run reported 645 more tests in two of the projects, and all of those were wrong. In one of them CMake gave the test programs a version number, so CTest started them through a symbolic link that rsNeverRan did not follow. Both causes are fixed and have a test now. Other projects will have habits that nobody has thought of yet.

That trial used Ninja, GoogleTest and Catch2 only. For version 0.3.0, 26 projects with 10,333 tests were built with Ninja, Ninja Multi-Config and Makefiles. The three gave the same result for every test. 51 tests were reported, and all of them are real: 5 are in files that no build file names, and CTest does not start the other 46. In 42 of those 46 cases that is on purpose, because they are benchmarks or left out by a filter, and they belong in an `--allow` file. 6 of the projects use doctest and 2 use Boost.Test.

4 of the projects were built again on Windows with Visual C++, with Ninja, NMake and Ninja Multi-Config. The results were the same for each of their 1,014 tests, and nothing was reported.

For version 0.4.0, 22 projects with doctest and 26 with Boost.Test were built on Linux with Ninja.

| | Tests |
|---|---:|
| In the source | 12,422 |
| In the build | 11,328 |
| Listed, not a failure | 465 |
| Could not be checked (2 projects) | 47 |
| Reported as failures | 582 |

All 582 were checked by hand and are real. 571 are in files that no build file names or that are commented out, and one project has 497 of them. The other 11 are left out by a filter in the project's own CTest commands. The first run reported no other tests, but it could not check 2 of the projects. One uses doctest 1.1, and one writes its Git version into a header in every build. Both work now. Two others start their test programs without CTest and need `--direct`.

For version 0.5.1, 29 projects with precompiled headers were built on Linux with Ninja, most of them with CMake 4.5 and GCC 14. They use Catch2, GoogleTest and doctest.

| | Tests |
|---|---:|
| In the source | 5,174 |
| In the build | 4,689 |
| Listed, not a failure | 354 |
| Could not be checked (2 projects) | 90 |
| Reported as failures | 41 |

All 41 were checked by hand and are real: 7 are in files that no build file names or that are commented out, and CTest does not start the other 34. One of the projects that could not be checked needs a display even to list its tests. 12 projects were built a second time with Makefiles, 8 of them with Clang, and every test had the same result.

This is the result after corrections, and the first run was much worse. In one project it reported 3,307 tests that are fine. 3,252 of them belong to a library that CMake had unpacked into a directory of the project that Git ignores. The other 55 are built from a pattern like `"net/*.cpp"` that the project passes to its own CMake function. Another project, without a precompiled header, starts its Catch2 tests by file name (`-#`), and all 114 were reported. One finished build was refused. It writes its version into a header in every build, and CMake had looked for C++20 modules in it.

For version 0.6.0, 56 projects that use Qt, SDL3 or vcpkg, or that run their tests on a virtual display, were chosen before the first of them was built. 24 could be built on Linux with their tests, 11 of them Qt projects. The other 32 needed a library, a compiler, another system or more memory than there was, and say nothing here.

| | Tests |
|---|---:|
| In the source | 7,213 |
| In the build | 6,838 |
| Listed, not a failure | 153 |
| Could not be checked (1 project with its own test framework) | 63 |
| Reported as failures | 159 |

All 159 were checked by hand and are real, and there was no false alarm. 10 are in files that no build file names. The other 149 are in one project whose `tests/CMakeLists.txt` is not added by any CMake file. Version 0.5.1 only listed those. 10 of the projects were built a second time with Makefiles, 5 of them with Clang, and every test had the same result.

### Missing, but not reported

In 15 of these projects, tests were taken out of the build on purpose, one way at a time: a file deleted from a CMake list or commented out, an object left out by the linker, a CTest entry removed, a target not built, a test put behind `#if`.

| 193 cases | |
|---|---:|
| Reported as failures | 121 |
| One file reported with only some of its tests | 1 |
| Exit code 2, could not be checked | 38 |
| Listed because they are behind `#if` or a CMake condition | 32 |
| Listed with the wrong cause | 1 |
| Not noticed | 0 |

Here too, the first run was worse. It did not notice 4 cases in a project that calls `enable_testing()` in a subdirectory.

In 28 of the projects with precompiled headers, a running test file of every test directory was copied under a new name that no build file has: 96 copies. 81 were reported, 13 made the build unfinished (exit code 2), and 2 were listed because a pattern in CMake matches them. With the `#include` lines removed from the copies, 0.5.0 did not notice 45 files that the precompiled header alone would have made compile. 0.5.1 reports 43 of them and lists 2.

The Git history of 24 projects gave a second check: 149 commits that add a forgotten test file to CMake. In the version before each commit, 402 test files are known to be missing from the CMake build. rsNeverRan reports 230 of them. The other 172 are named in a Makefile, a Bazel file or something similar, so they are listed. Version 0.1.0 also excused 49 and overlooked 6. The rules were corrected on these commits, so this number shows what was learned, not what to expect. The old versions were not built for this check, only read.

## Licence

[GPL-3.0-or-later](LICENSE). Keep the [NOTICE](NOTICE) file and its credit to Revengesuzuki in copies and changed versions.
