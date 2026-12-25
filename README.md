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

**Status:** in development, no release yet.

## What it needs

Your project has to be built by CMake with the `Ninja` generator. rsNeverRan itself needs CMake 3.20 and a C++20 compiler.

```sh
cmake -S . -B build -DRSNR_TESTS=OFF
cmake --build build
```

It has been tried on Linux with GCC 13 and Clang 18, GoogleTest 1.14 and Catch2 3.4. It does not run on Windows. macOS is untried.

## One record per CI job

A test for Windows is never in your Linux build, and that is fine as long as some job has it. So run `record` in each job, after the build and before anything changes the source, and give all the files to one `report`:

```sh
rsneverran report --source . linux.json linux-openssl.json
```

A test counts as present if any record contains it. The records must come from the same commit. If a test file differs, `report` stops.

`record` runs your test binaries, but only those that contain tests and only to list them. It refuses a build that is not finished, because a missing object file and a test lost by the linker look the same from outside.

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

Exit code 0 means nothing was found. Exit code 2 means something could not be checked: an unfinished build, a binary that would not list its tests, a record from another commit. It is never reported as a pass.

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
- doctest and Boost.Test are not supported. doctest cases are counted as not checked.

It was run on 18 open-source projects, each built once on Linux with one configuration. They contain 8,700 GoogleTest and Catch2 tests, and 8,046 of those were in the build. Of the rest, 14 were reported as failures. All 14 were checked by hand and are really in no target or not started by CTest.

## Licence

[GPL-3.0-or-later](LICENSE). Keep the [NOTICE](NOTICE) file and its credit to Revengesuzuki in copies and changed versions.
