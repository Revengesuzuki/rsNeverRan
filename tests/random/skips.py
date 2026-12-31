#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random programs whose tests skip themselves now and then, started by random CTest entries. Each test writes down
# whether it came to its end, and that is compared with the record.
#   python3 skips.py path/to/rsneverran FIRST_SEED SECONDS
# "unsure" counts tests that never came to their end although the record says they ran. Catch2 does not tell that for
# sections, nor GoogleTest with --gtest_brief=1, nor Boost.Test without --log_level.
import json, os, random, re, shutil, subprocess, sys, time

TOOL, seed, limit = os.path.abspath(sys.argv[1]), int(sys.argv[2]), float(sys.argv[3])
W = '/tmp/sk%d' % os.getpid()
NOTE = '#include <cstdio>\nstatic void end(const char* n) { if (FILE* f = std::fopen("%s/ran", "a")) { std::fprintf(f, "%%s\\n", n); std::fclose(f); } }\n' % W
began, bad, done, seen = time.time(), 0, 0, {}


def sh(*a, **k):
    return subprocess.run(a, capture_output=True, text=True, errors='replace', **k)


def program(r, fr, t):
    names, o = [], NOTE
    if fr == 'gtest':
        o += '#include <gtest/gtest.h>\n'
        for i in range(r.randint(1, 6)):
            n, skip = f'S{t}.N{i}', r.random() < .5
            why = r.choice(['', ' << "why"', ' << "a\\nb"', ' << "[       OK ] S.N (0 ms)"', ' << "x: Skipped"'])
            say = r.choice(['', 'std::printf("no end");', 'std::puts("[ RUN      ] x");', 'std::puts("1/1 Testing: x");'])
            k = r.randrange(5)
            stop = f'GTEST_SKIP(){why};' if skip else ''
            if k == 0:
                o += f'TEST(S{t}, N{i}) {{ {say} {stop} end("{n}"); }}\n'
            elif k == 1:
                n = f'F{t}{i}.N'
                o += f'struct F{t}{i} : testing::Test {{ void SetUp() override {{ {stop} }} }};\nTEST_F(F{t}{i}, N) {{ {say} end("{n}"); }}\n'
            elif k == 2:
                n = f'P{t}{i}.N'
                only = f'if (GetParam() == {r.randint(1, 3)}) ' if r.random() < .5 else ''
                o += f'struct P{t}{i} : testing::TestWithParam<int> {{}};\nTEST_P(P{t}{i}, N) {{ {only}{stop or ";"} end("{n}"); }}\nINSTANTIATE_TEST_SUITE_P(I, P{t}{i}, testing::Values(1, 2));\n'
            elif k == 3:
                n = f'Y{t}{i}.N'
                only = 'if (sizeof(TypeParam) == 1) ' if r.random() < .5 else ''
                o += f'template <class T> struct Y{t}{i} : testing::Test {{}};\nusing T{t}{i} = testing::Types<int, char>;\nTYPED_TEST_SUITE(Y{t}{i}, T{t}{i});\nTYPED_TEST(Y{t}{i}, N) {{ {only}{stop or ";"} end("{n}"); }}\n'
            else:
                o += f'TEST(S{t}, N{i}) {{ {stop} end("{n}"); FAIL(); }}\n'
            names.append(n)
        env = r.random() < .1
        o += 'struct E : testing::Environment { void SetUp() override { %s } };\nint main(int c, char** v) { testing::InitGoogleTest(&c, v); testing::AddGlobalTestEnvironment(new E); return RUN_ALL_TESTS(); }\n' % ('GTEST_SKIP() << "all";' if env else '')
        flt = lambda n: r.choice([[f'--gtest_filter={n}'], [f'--gtest_filter=*{n}*'], ['--gtest_filter=*N*', '--gtest_color=yes'], [], ['--gtest_repeat=2'], ['--gtest_brief=1'], ['--gtest_shuffle']])
    elif fr == 'catch':
        o += '#include <catch2/catch_test_macros.hpp>\n#include <catch2/generators/catch_generators.hpp>\n'
        for i in range(r.randint(1, 6)):
            n = f'p{t} case {i}' + r.choice(['', ' ' + 'long words ' * 9 + 'end', ' a, b', ' x: y', ' "q"'])
            c = n.replace('"', '\\"')
            stop = r.choice(['SKIP();', 'SKIP("why");', 'SKIP("c.cpp:3: SKIPPED:");']) if r.random() < .5 else ''
            k = r.randrange(4)
            if k == 0:
                body = f'{stop} end("{c}"); CHECK(true);'
            elif k == 1:
                body = f'SECTION("a") {{ {stop} end("{c}"); }} SECTION("b") {{ end("{c}"); }}'
            elif k == 2:
                body = f'CHECK(true); {stop} end("{c}"); CHECK(false);'
            else:
                body = f'SECTION("a") {{ {stop} end("{c}"); }}'
            o += f'TEST_CASE("{c}") {{ {body} }}\n'
            names.append(n)
        flt = lambda n: r.choice([[re.sub(r'([,\[\]"\\])', r'\\\1', n)], [f'p{t} case*'], [], ['-s'], ['--order', 'rand'], ['-r', 'compact'], ['--colour-mode', 'ansi']])
    else:
        o += f'#define BOOST_TEST_MODULE m{t}\n#include <boost/test/included/unit_test.hpp>\nnamespace u = boost::unit_test;\nstatic boost::test_tools::assertion_result no(u::test_unit_id) {{ boost::test_tools::assertion_result a(false); a.message() << "why"; return a; }}\n'
        for i in range(r.randint(1, 5)):
            pre = ', *u::precondition(no)' if r.random() < .4 else ''
            if r.random() < .5:
                n = f'n{t}{i}'
                o += f'BOOST_AUTO_TEST_CASE({n}{pre}) {{ end("{n}"); }}\n'
            else:
                n = f's{t}{i}/n'
                a, b = r.choice([(pre, ''), ('', pre)])
                o += f'BOOST_AUTO_TEST_SUITE(s{t}{i}{a})\nBOOST_AUTO_TEST_CASE(n{b}) {{ end("{n}"); }}\nBOOST_AUTO_TEST_SUITE_END()\n'
            names.append(n)
        flt = lambda n: r.choice([[], ['-t', n]]) + r.choice([[], ['--log_level=all'], ['--log_level=test_suite', '--color_output=no']])
    return o, names, flt


while time.time() - began < limit and bad < 8:
    r = random.Random(seed)
    seed += 1
    shutil.rmtree(W, ignore_errors=True)
    os.makedirs(W + '/s')
    cm = 'cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nenable_testing()\nfind_package(GTest REQUIRED)\nfind_package(Catch2 3 REQUIRED)\ninclude(GoogleTest)\ninclude(Catch)\n'
    tests, entries = {}, 0
    for t in range(2):
        fr = r.choice(['gtest', 'gtest', 'catch', 'boost'])
        code, names, flt = program(r, fr, t)
        with open(f'{W}/s/t{t}.cpp', 'w') as f:
            f.write(code)
        cm += f'add_executable(t{t} t{t}.cpp)\n' + {'gtest': f'target_link_libraries(t{t} GTest::gtest)\n', 'catch': f'target_link_libraries(t{t} Catch2::Catch2WithMain)\n', 'boost': ''}[fr]
        if fr != 'boost' and r.random() < .3:
            cm += f'{fr}_discover_tests(t{t})\n'
        else:
            for _ in range(r.randint(1, 3)):
                entries += 1
                cm += f'add_test(NAME e{entries} COMMAND t{t} ' + ' '.join('[==[' + a + ']==]' for a in flt(r.choice(names))) + ')\n'
        for n in names:
            tests[f't{t}.cpp', n] = fr
    with open(W + '/s/CMakeLists.txt', 'w') as f:
        f.write(cm)
    x = sh('sh', '-c', 'cmake -S s -B b -G Ninja -DCMAKE_CXX_FLAGS=-O0 && cmake --build b', cwd=W)
    if x.returncode:
        sys.exit(x.stdout[-3000:] + x.stderr[-500:])
    if os.path.exists(W + '/ran'):
        os.remove(W + '/ran')
    sh('ctest', r.choice(['-j1', '-j4']), cwd=W + '/b')
    ran = set(open(W + '/ran').read().splitlines()) if os.path.exists(W + '/ran') else set()
    x = sh(TOOL, 'record', '--build', 'b', '-o', 'r.json', cwd=W)
    if x.returncode:
        bad += 1
        print(seed - 1, x.stdout + x.stderr)
        continue
    done += 1
    for t in json.load(open(W + '/r.json'))['tests']:
        fr, state, end = tests[t['file'], t['name']], t['state'], t['name'] in ran
        what = 'ok' if (state == 'runs') == end else 'unsure' if state == 'runs' else state
        if state == 'skipped' and end or state not in ('runs', 'skipped', 'not-in-ctest') or state == 'not-in-ctest' and end:
            bad += 1
            print(seed - 1, 'WRONG', fr, t['name'], state, 'came to its end' if end else 'did not')
        seen[fr, state, what] = seen.get((fr, state, what), 0) + 1
        if fr == 'gtest' and what == 'unsure' and 'brief' not in cm:
            bad += 1
            print(seed - 1, 'WRONG', t['name'], 'is not known to skip itself')
print('projects', done, 'bad', bad, *(f'\n  {k}: {v}' for k, v in sorted(seen.items())))
shutil.rmtree(W, ignore_errors=True)
sys.exit(bool(bad))
