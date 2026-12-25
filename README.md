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

rsNeverRan reads the GoogleTest and Catch2 tests straight from your `.cpp` files and looks for each of them in your builds. It needs no earlier report to compare with.

## What it needs

Your project has to be built by CMake with the `Ninja` generator. rsNeverRan itself needs CMake 3.20 and a C++20 compiler.

```sh
cmake -S . -B build -DRSNR_TESTS=OFF
cmake --build build
```

It has been tried on Linux with GCC 13, Clang 18, GoogleTest 1.14 and Catch2 2.13 and 3.4, and on macOS 15 (Apple silicon) with Homebrew's GoogleTest and Catch2. The field trial below ran on Linux only. It does not run on Windows.

## One record per CI job

A test for Windows is never in your Linux build, and that is fine as long as some job has it. So run `record` in each job, after the build and before anything changes the source, and give all the files to one `report`:

```sh
rsneverran report --source . linux.json linux-openssl.json
```

A test counts as present if any record contains it. The records must come from the same commit. If a test file differs, `report` stops.

`record` runs your test binaries, but only those that contain tests and only to list them. It refuses a build that is not finished, because a missing object file and a test lost by the linker look the same from outside.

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
      - uses: Revengesuzuki/rsNeverRan@v0.1.0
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
      - uses: Revengesuzuki/rsNeverRan@v0.1.0
        with:
          command: report
          records: records/*/rsneverran.json
```

The report prints one GitHub annotation per file and writes a table to the job summary. Other options go into `args`, one word per line. This repository checks itself [the same way](.github/workflows/ci.yml).

## What fails and what is only listed

| Cause | Exit code 1 |
|---|---|
| No build file names the source file, or it is commented out | yes |
| Its target exists but was not built | yes |
| The binary has the test, but CTest does not start it | yes |
| The object was compiled, but the linker left it out | yes |
| CMake names the file under a condition no recorded build met | with `--strict` |
| Only a file rsNeverRan does not interpret names it, such as a Makefile or a Bazel `BUILD` file | with `--strict` |
| `#if` removed the test in every recorded build | with `--strict` |
| `DISABLED_`, a hidden tag, or `DISABLED` in CTest | no |

Exit code 0 means nothing was found. Exit code 2 means something could not be checked: an unfinished build, a binary that would not list its tests, a record from another commit, or a build with none of the tests in it. It is never reported as a pass.

If CI starts a binary without CTest, tell `record` with `--direct NAME`. If a test is left out on purpose, put it in a file for `--allow`, with the reason:

```
tests/gpu_test.cpp            # needs a graphics card
tests/net_test.cpp Proxy.*    # run by hand before a release
```

A line that no longer matches anything is mentioned in the report.

## Where it can be wrong

- Macros are not expanded. A test created by your own macro is not seen.
- "Not in any recorded build" is about the builds you recorded. The test may run in a job you did not record or in another build system.
- Directories with names like `third_party` or `external`, and git submodules, are skipped. The report names them. `--include DIR` reads one anyway.
- A build with a step that rewrites a source file every time never looks finished to Ninja, so it gets exit code 2.
- Catch2 v2 lists names without files. If two tests share a name and the linker drops one, only a file and line would tell them apart, so that loss is missed.
- doctest and Boost.Test are not supported. doctest cases are counted as not checked.

## How often it is wrong

It was run on 30 open-source projects, each built in two or three configurations on Linux: other C++ standards, GCC and Clang, optional features on and off. These were not the projects' own CI jobs, but builds made for this trial.

| | Tests |
|---|---:|
| In the source | 12,395 |
| In at least one build | 11,094 |
| Listed, not a failure | 1,217 |
| Reported as failures | 84 |

All 84 were checked by hand. None of them is a false alarm: 67 are in files that no build file names, 16 are in files that are commented out, and 1 is in a binary that CTest does not start. Some of the commented-out ones have a reason written next to them, and the report prints that line.

This is the second measurement. The first one had 15 false alarms in one project, and another project whose tests were only half built gave 39 more. Both rules were fixed and the same projects measured again, so expect a somewhat worse result on projects it has never seen.

The trial did not measure the opposite mistake, a missing test that is not reported. The 1,217 listed tests are where to look for one. Run with `--all` to see them with their reasons.

## Licence

[GPL-3.0-or-later](LICENSE). Keep the [NOTICE](NOTICE) file and its credit to Revengesuzuki in copies and changed versions.
