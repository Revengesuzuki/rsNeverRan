#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random tests with their checks in branches, loops, lambdas and handlers, built with coverage. Each check writes down
# that it was reached, and that is compared with the record.
#   python3 checks.py path/to/rsneverran FIRST_SEED SECONDS [COMPILER...]
import json, os, random, re, shutil, subprocess, sys, time

TOOL, seed, limit = os.path.abspath(sys.argv[1]), int(sys.argv[2]), float(sys.argv[3])
COMPILERS = sys.argv[4:] or ['g++', 'clang++']
W = '/tmp/checks_%d' % os.getpid()
KINDS = {
    'gtest': ('#include <gtest/gtest.h>\n', 'find_package(GTest REQUIRED)', 'GTest::gtest_main', ['EXPECT_TRUE(%s)', 'EXPECT_EQ(true,\n        %s)', 'ASSERT_TRUE(%s)', 'EXPECT_EQ(%s, true)', 'EXPECT_THAT_(%s)']),
    'catch': ('#include <catch2/catch_test_macros.hpp>\n', 'find_package(Catch2 3 REQUIRED)', 'Catch2::Catch2WithMain', ['CHECK(%s)', 'CHECK(%s ==\n        true)', 'REQUIRE(%s)', 'CHECK_FALSE(!%s)', 'REQUIRE_FALSE(!%s)']),
    'doctest': ('#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n', 'find_package(doctest REQUIRED)', 'doctest::doctest', ['CHECK(%s)', 'REQUIRE(%s)', 'CHECK_EQ(%s, true)', 'DOCTEST_CHECK(%s)']),
    'boost': ('#define BOOST_TEST_MODULE m\n#include <boost/test/included/unit_test.hpp>\n', '', '', ['BOOST_TEST(%s)', 'BOOST_CHECK(%s)', 'BOOST_REQUIRE(%s)', 'BOOST_CHECK_EQUAL(%s, true)']),
}


class Body:
    def __init__(self, r, macros, n):
        self.r, self.macros, self.n, self.out = r, macros, n, []

    def line(self, depth, s): self.out.append('    ' * (depth + 1) + s)

    def check(self, d):
        r, i = self.r, self.n[0]
        self.n[0] += 1
        m = r.choice(self.macros)
        arg = r.choice(['at(%d)', 'at(%d)', 'at(\n            %d)', 'at(%d /* ) */)', 'at(%d, ")")', '[&] {\n            return at(%d);\n        }()']) % i
        self.line(d, m % arg + ';' + r.choice(['', '', '  // CHECK(at(0))']))

    def loop(self, d, head):
        if self.r.random() < .4: self.line(d, head); self.check(d + 1)
        else: self.line(d, head + ' {'); self.block(d + 1); self.line(d, '}')

    def block(self, d):
        r = self.r
        for _ in range(r.randint(1, 3)):
            k = r.randrange(13) if d < 3 else 0
            c = r.choice(['yes()', '!yes()', 'three() > %d' % r.randint(1, 5)])
            if k < 4: self.check(d)
            elif k == 4:
                self.line(d, 'if (%s) {' % c); self.block(d + 1)
                if r.random() < .5: self.line(d, '} else {'); self.block(d + 1)
                self.line(d, '}')
            elif k == 5: self.loop(d, 'for (int i = 0; i < three() - %d; ++i)' % r.randint(2, 4))
            elif k == 6:
                f = 'f%d' % len(self.out)
                self.line(d, 'auto %s = [&] {' % f); self.block(d + 1); self.line(d, '};')
                if r.random() < .5: self.line(d, f + '();')
                else: self.line(d, '(void)%s;' % f)
            elif k == 7:
                self.line(d, 'try {'); self.line(d + 1, 'if (%s) throw 1;' % c); self.block(d + 1); self.line(d, '} catch (int) {'); self.block(d + 1); self.line(d, '}')
            elif k == 8: self.line(d, 'if (%s) return;' % c)
            elif k == 9:
                self.line(d, 'switch (three()) {')
                for v in r.sample(range(1, 6), 2): self.line(d, 'case %d: {' % v); self.block(d + 1); self.line(d + 1, 'break;'); self.line(d, '}')
                self.line(d, '}')
            elif k == 12: self.loop(d, r.choice(['if (%s)' % c, 'for ([[maybe_unused]] int x : std::vector<int>(three() - %d))' % r.randint(1, 3)]))
            elif k == 10: self.line(d, '#if %d' % r.randint(0, 1)); self.block(d); self.line(d, '#endif')
            else: self.line(d, 'const char* s%d = "CHECK(} {"; (void)s%d;' % (len(self.out), len(self.out)))


def new_gcc(cxx, known={}):
    if cxx not in known: known[cxx] = 'clang' not in cxx and int(subprocess.run([cxx, '-dumpversion'], capture_output=True, text=True).stdout.split('.')[0]) >= 11
    return known[cxx]


tried = bad = lines = missed = silent = hidden = ends = 0
end = time.time() + limit
while time.time() < end:
    r = random.Random(seed)
    shutil.rmtree(W, ignore_errors=True)
    S, B = W + '/s', W + '/b'
    os.makedirs(S)
    fw = r.choice(list(KINDS))
    head, find, link, macros = KINDS[fw]
    n, where, names = [0], {}, []
    files = ['a_test.cpp'] + (['b_test.cpp'] if fw in ('gtest', 'catch') and r.random() < .5 else [])
    for f in files:
        src = head + '#include <cstdio>\n#include <cstdlib>\n#include <vector>\nstatic bool yes() { return std::getenv("NO") == nullptr; }\nstatic int three() { return std::getenv("NO") ? 2 : 3; }\n'
        src += 'static bool at(int n, const char* = "") {\n    if (std::FILE* f = std::fopen(std::getenv("MARKS"), "a")) { std::fprintf(f, "%d\\n", n); std::fclose(f); }\n    return true;\n}\n'
        if fw == 'gtest': src += '#define EXPECT_THAT_(x) EXPECT_TRUE(x) << "no"\n'
        for t in range(r.randint(1, 5)):
            name = '%s%d' % (f[0], t)
            names.append(name)
            b = Body(r, macros, n)
            b.block(0)
            start = {'gtest': 'TEST(%s, X) {', 'catch': 'TEST_CASE("%s") {', 'doctest': 'TEST_CASE("%s") {', 'boost': 'BOOST_AUTO_TEST_CASE(%s) {'}[fw] % name
            src += start + '\n' + '\n'.join(b.out) + '\n}\n'
        open(S + '/' + f, 'w').write(src)
        for i, l in enumerate(src.split('\n'), 1):
            for m in re.finditer(r'\b(?:%s)\(' % '|'.join({x.split('(')[0] for x in macros}), l.split('//')[0]):
                if '"CHECK' in l or l.startswith('#'): continue
                text = '\n'.join(src.split('\n')[i - 1:i + 3])
                where[int(re.search(r'at\(\s*(\d+)', text)[1])] = (f, i)
    pick = {'gtest': '--gtest_filter=%s.X', 'catch': '%s', 'doctest': '--test-case=%s', 'boost': '--run_test=%s'}[fw]
    tests = ''
    for i in range(r.randint(1, 3)):
        tests += 'add_test(NAME t%d COMMAND t%s)\n' % (i, '' if r.random() < .4 else ' ' + pick % r.choice(names))
        if r.random() < .4: tests += 'set_tests_properties(t%d PROPERTIES ENVIRONMENT NO=1)\n' % i
    cxx = r.choice(COMPILERS)
    lib = r.random() < .3 and len(files) == 2
    open(S + '/CMakeLists.txt', 'w').write('cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nenable_testing()\n%s\n' % find
        + ('add_library(l OBJECT b_test.cpp)\ntarget_link_libraries(l %s)\nadd_executable(t a_test.cpp $<TARGET_OBJECTS:l>)\n' % link if lib else 'add_executable(t %s)\n' % ' '.join(files))
        + 'target_link_libraries(t %s)\n' % link + tests)
    env = dict(os.environ, MARKS=W + '/marks')
    env.pop('NO', None)
    flags = '--coverage ' + r.choice(['-O0', '-O0 -g', '-O1', '-O2'])
    q = subprocess.run(['cmake', '-S', S, '-B', B, '-G', r.choice(['Ninja', 'Unix Makefiles']), '-DCMAKE_CXX_COMPILER=' + cxx, '-DCMAKE_CXX_FLAGS=' + flags], capture_output=True, text=True)
    q2 = subprocess.run(['cmake', '--build', B, '-j2'], capture_output=True, text=True)
    if q2.returncode:
        print(seed, 'no build', (q.stderr + q2.stdout)[-600:]); bad += 1; seed += 1; continue
    open(W + '/marks', 'w').close()
    subprocess.run(['ctest', '--test-dir', B], capture_output=True, env=env)
    marks = {int(x) for x in open(W + '/marks')}
    open(W + '/marks', 'w').close()
    x = subprocess.run([TOOL, 'record', '--build', B, '-o', W + '/r.json'], capture_output=True, text=True, env=env)
    y = subprocess.run([TOOL, 'report', '--source', S, '--strict', '--json', W + '/o.json', W + '/r.json'], capture_output=True, text=True)
    tried += 1
    try:
        rec, rep = json.load(open(W + '/r.json')), json.load(open(W + '/o.json'))
    except Exception as e:
        print(seed, fw, cxx, x.stdout + x.stderr + y.stderr); bad += 1; seed += 1; continue
    said = {}
    for f, c in rec.get('checks', {}).items():
        for l in c['reached']: said[f, l] = True
        for l in c['missed']: said[f, l] = False
    ran = {(t['file'], t['line']) for t in rec['tests'] if t['state'] == 'runs'}
    wrong = []
    for i, (f, l) in where.items():
        inside = max((a for g, a in ((t['file'], t['line']) for t in rec['tests']) if g == f and a <= l), default=0)
        off = False
        depth = []
        for k, s in enumerate(open(S + '/' + f).read().split('\n')[:l], 1):
            if s.strip().startswith('#if '): depth.append(s.strip() == '#if 0')
            elif s.strip() == '#endif': depth.pop()
        want = None if any(depth) or (f, inside) not in ran else i in marks
        # The compilers make no code for a lambda that nobody calls, and none after a return.
        if want is False and (f, l) not in said: silent += 1; continue
        # Clang's data call all lines of some functions reached, also comments. Optimized code is mixed up by GCC too.
        if ('clang' in cxx or '-O1' in flags or '-O2' in flags) and said.get((f, l)) and not want: hidden += 1; continue
        # GCC 11 and later count the end of a range-based loop at its last line, and that is the check if there are no braces.
        if want is False and said.get((f, l)) and new_gcc(cxx) and re.match(r'\s*for \(.*\)$', open(S + '/' + f).read().split('\n')[l - 2]): ends += 1; continue
        if said.get((f, l)) != want: wrong.append((f, l, 'said', said.get((f, l)), 'really', want))
        if want is not None: lines += 1; missed += not want
    if {(c['file'], c['line']) for c in rep.get('checks', {}).get('not_reached', [])} != {k for k, v in said.items() if not v}: wrong.append('report')
    if wrong:
        bad += 1
        print(seed, fw, cxx, flags, wrong[:4], x.stdout)
        if not os.path.exists("/tmp/checks_bad"): shutil.rmtree('/tmp/checks_bad', ignore_errors=True); shutil.copytree(W, '/tmp/checks_bad')
    seed += 1
print('projects', tried, 'checks', lines, 'never reached', missed, 'without code', silent, 'hidden', hidden, 'ends of loops', ends, 'bad', bad)
shutil.rmtree(W, ignore_errors=True)
