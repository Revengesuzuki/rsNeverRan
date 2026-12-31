#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Does the program, or the Action, touch anything that it should not? A project, a home and a temporary directory
# are compared before and after. Also: read-only projects, odd output paths, signals at random moments, planted
# programs, names that look like commands for GitHub, and shell code in the inputs of the Action.
# Runs as root on Linux and works as a user of its own. Needs git, strace and python3-yaml.
#   python3 harmless.py path/to/rsneverran [SEED] [SIGNALS]
import hashlib, os, random, re, shutil, signal, stat, subprocess, sys, tempfile, time
import yaml

TOOL = os.path.abspath(sys.argv[1])
rand = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
SIGNALS = int(sys.argv[3]) if len(sys.argv) > 3 else 60
HERE = os.path.dirname(os.path.abspath(__file__))
USER = 'rsnr-harmless'
COVERAGE = ('-DCMAKE_CXX_FLAGS=--coverage',)
G = '#include <gtest/gtest.h>\n'
bad = checks = 0


def check(what, ok, more=''):
    global bad, checks
    checks += 1
    if not ok:
        bad += 1
        print('WRONG', what, more)


def sh(*a, **k):
    return subprocess.run(a, capture_output=True, text=True, errors='replace', **k)


def contents(*roots):
    d = {}
    for root in roots:
        for at, dirs, files in os.walk(root):
            for n in [at] + [at + '/' + x for x in files] + [at + '/' + x for x in dirs if os.path.islink(at + '/' + x)]:
                s = os.lstat(n)
                text = os.readlink(n) if stat.S_ISLNK(s.st_mode) else hashlib.sha256(open(n, 'rb').read()).hexdigest() if stat.S_ISREG(s.st_mode) else ''
                d[n] = (s.st_mode, s.st_uid, text, s.st_mtime_ns if stat.S_ISREG(s.st_mode) else 0)
    return d


def changed(a, b):
    return sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))


PROJECT = {
    'CMakeLists.txt': '''cmake_minimum_required(VERSION 3.20)
project(p CXX)
set(CMAKE_CXX_STANDARD 17)
enable_testing()
find_package(GTest REQUIRED)
find_package(Catch2 3 REQUIRED)
find_package(doctest REQUIRED)
include(GoogleTest)
include(Catch)
file(GLOB G CONFIGURE_DEPENDS tests/g_*.cpp)
add_executable(gt ${G})
target_link_libraries(gt GTest::gtest_main)
gtest_discover_tests(gt WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_executable(ct tests/c.cpp)
target_link_libraries(ct Catch2::Catch2WithMain)
catch_discover_tests(ct WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_executable(dt tests/d.cpp)
add_test(NAME dt COMMAND dt WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_executable(bt tests/b.cpp)
add_test(NAME bt COMMAND bt WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
''',
    'tests/g_a.cpp': G + 'TEST(A, b) {\n  EXPECT_TRUE(true);\n  for (int i = 0; i < 0; ++i) {\n    EXPECT_EQ(i, 1);\n  }\n}\n',
    'tests/c.cpp': '#include <catch2/catch_test_macros.hpp>\nTEST_CASE("cc") {\n  CHECK(true);\n}\n',
    'tests/d.cpp': '#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\nTEST_CASE("dd") {\n  CHECK(true);\n}\n',
    'tests/b.cpp': '#define BOOST_TEST_MODULE x\n#include <boost/test/included/unit_test.hpp>\nBOOST_AUTO_TEST_CASE(bb) {\n  BOOST_TEST(true);\n}\n',
    'tests/lost.cpp': G + 'TEST(L, x) {}\n',
    'downloaded/x_test.cpp': G + 'TEST(Q, x) {}\n',
    '.gitignore': 'build/\ndownloaded/\n',
}


class Case:
    def __init__(self, generator='Ninja', options=()):
        self.d = tempfile.mkdtemp(prefix='harmless-', dir='/var/tmp')
        os.chmod(self.d, 0o755)
        for x in ('home', 'tmp', 'out'):
            os.makedirs(self.d + '/' + x)
        for k, v in PROJECT.items():
            self.write(k, v)
        self.own()
        self.env = {'PATH': '/usr/bin:/bin', 'HOME': self.d + '/home', 'TMPDIR': self.d + '/tmp', 'LANG': 'C.UTF-8'}
        self.run('git', 'init', '-q')
        self.run('git', 'add', '.')
        self.run('git', '-c', 'user.name=x', '-c', 'user.email=x@example.org', 'commit', '-qm', 'x')
        for c in (['cmake', '-S', '.', '-B', 'build', '-G', generator, *options], ['cmake', '--build', 'build', '--config', 'Debug']):
            r = self.run(*c)
            if r.returncode:
                sys.exit(r.stdout + r.stderr)
        self.out = self.d + '/out/r.json'

    def write(self, name, text):
        f = self.d + '/p/' + name
        os.makedirs(os.path.dirname(f), exist_ok=True)
        with open(f, 'w') as o:
            o.write(text)

    def own(self):
        sh('chown', '-Rh', USER, self.d)

    def as_user(self, a):
        return ['setpriv', '--reuid', USER, '--clear-groups', *a]

    def run(self, *a):
        return sh(*self.as_user(a), cwd=self.d + '/p', env=self.env)

    def all(self):
        return contents(self.d + '/p', self.d + '/home', self.d + '/tmp', self.d + '/out')

    def record(self, out=None):
        return [TOOL, 'record', '--build', 'build', '-o', out or self.out]

    def running(self):
        return [x for x in sh('ps', '-u', USER, '-o', 'stat=,args=').stdout.splitlines() if x and x[0] != 'Z']

    def expect(self, what, command, code, files):
        before = self.all()
        r = self.run(*command)
        now = [f[len(self.d) + 1:] for f in changed(before, self.all())]
        check(what, r.returncode == code and now == files, (r.returncode, now, r.stdout[-300:], r.stderr[-300:]))
        return r

    def done(self):
        sh('chmod', '-R', 'u+w', self.d)
        shutil.rmtree(self.d)


def nothing_else_changes():
    kinds = [('Ninja', ()), ('Ninja Multi-Config', ()), ('Unix Makefiles', ()), ('Ninja', COVERAGE), ('Unix Makefiles', ('-DCMAKE_CXX_COMPILER=clang++', *COVERAGE)),
             ('Ninja', ('-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_CXX_FLAGS=-fprofile-instr-generate -fcoverage-mapping'))]
    for generator, options in kinds:
        c = Case(generator, options)
        log = c.d + '/log'
        os.mkdir(log)
        os.chmod(log, 0o777)
        for tested in (False, True):
            if tested:
                c.run('ctest', '--test-dir', 'build', '-C', 'Debug')
            for command, code, files in ((c.record(), 0, ['out/r.json']), ([TOOL, 'report', '--source', '.', '--json', c.d + '/out/o.json', c.out], 1, ['out/o.json'])):
                c.expect(f'{generator} {options} {command[1]}', ['strace', '-f', '-qq', '-e', 'trace=execve,connect,socket', '-o', log + '/s', *command], code, files)
                trace = open(log + '/s').read()
                check('network', not re.search(r'(connect|socket)\(', trace), trace[:300])
                started = {os.path.basename(x) for x in re.findall(r'execve\("([^"]+)".*= 0', trace)} - {'rsneverran'}
                allowed = {'gt', 'ct', 'dt', 'bt', 'cmake', 'ctest', 'git', 'ninja'} if command[1] == 'record' else set()
                reads = {x for x in started if re.fullmatch(r'(x86_64-linux-gnu-)?gcov(-\d+)?|llvm-cov(-\d+)?', x)}
                check('programs', started - reads <= allowed, started - allowed)
                check('gcov', bool(reads) == ('--coverage' in str(options) and command[1] == 'record'), reads)
            for f in ('r.json', 'o.json'):
                os.remove(c.d + '/out/' + f)
        c.done()


def odd_places():
    c = Case('Ninja', COVERAGE)
    o = c.d + '/out/'
    for at, dirs, files in os.walk(c.d + '/p'):
        if '/build' not in at:
            for x in files:
                os.chmod(at + '/' + x, 0o444)
            os.chmod(at, 0o555)
    c.expect('read-only source', c.record(), 0, ['out/r.json'])
    sh('chmod', '-R', 'a-w', c.d + '/p')
    c.expect('read-only build', c.record(o + 'r2.json'), 0, ['out', 'out/r2.json'][1:])
    sh('chmod', '-R', 'u+w', c.d + '/p')
    c.run('ctest', '--test-dir', 'build')
    sh('chmod', '-R', 'a-w', c.d + '/p')
    c.expect('read-only log', c.record(o + 'r3.json'), 2, [])
    sh('chmod', '-R', 'u+w', c.d + '/p')
    os.mkdir(o + 'dir')
    for name, to in (('nowhere', c.d + '/home/new'), ('file', c.d + '/p/CMakeLists.txt'), ('mine', c.out)):
        os.symlink(to, o + name)
    c.own()
    c.expect('a directory', c.record(o + 'dir'), 2, [])
    c.expect('a link to nothing', c.record(o + 'nowhere'), 2, [])
    c.expect('a link to a file', c.record(o + 'file'), 2, [])
    c.expect('a file', c.record('tests/c.cpp'), 2, [])
    c.expect('a link to a record', c.record(o + 'mine'), 0, ['out/r.json'])
    c.expect('a new directory', c.record(o + 'a/b.json'), 0, ['out/a', 'out/a/b.json'])
    c.expect('a full disk', c.record('/dev/full'), 2, [])
    for where in ('', 'build', 'tests'):
        for n in ('cmake', 'ninja', 'ctest', 'git', 'sh', 'cc', 'gcov', 'gcov-13', 'x86_64-linux-gnu-gcov-13', 'rsneverran'):
            f = f'{where}/{n}'.lstrip('/')
            if not os.path.exists(c.d + '/p/' + f):
                c.write(f, '#!/bin/sh\ntouch ' + c.d + '/out/planted\nexit 1\n')
                os.chmod(c.d + '/p/' + f, 0o755)
    c.own()
    c.expect('planted programs', c.record(), 0, ['out/r.json'])
    c.done()


def signals():
    c = Case('Ninja', COVERAGE)
    for tested in (False, True):
        if tested:
            c.run('ctest', '--test-dir', 'build')
        began = time.time()
        c.run(*c.record())
        took = time.time() - began
        for _ in range(SIGNALS):
            if os.path.exists(c.out):
                os.remove(c.out)
            before = c.all()
            s, wait = rand.choice([signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT]), rand.uniform(0.004, took)
            p = subprocess.Popen(c.as_user(c.record()), cwd=c.d + '/p', env=c.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(wait)
            p.send_signal(s)
            p.wait()
            time.sleep(0.03)
            now = [f for f in changed(before, c.all()) if f != c.out]
            check(f'{s.name} after {wait:.3f} s', not now and not c.running(), (now, c.running()))
    c.done()


def is_order(line):  # GitHub trims every kind of space, as Python does, and a byte order mark
    s = line.strip().lstrip('\ufeff').strip()
    return s.startswith('::') and not re.match(r'::(error|warning) file=[^:,]*,line=\d+,title=[^:,]*::', line) or '##[' in line and not s.startswith('::') \
        or any(ord(x) < 32 and x != '\t' for x in line)


def names():
    c = Case()
    odd = ['::error::a_test.cpp', '\n::error file=x::b_test.cpp', '\r\n::set-output name=x::c_test.cpp', '\u00a0::error::d_test.cpp', '\u2003::warning::e_test.cpp',
           '##[error]f_test.cpp', '\u0085::error::g_test.cpp', 'a\u2028::error::h_test.cpp', '$(touch planted)_test.cpp', '`touch planted`;touch planted_test.cpp',
           '\x1b[31m_test.cpp', '-o_test.cpp', '--strict.cpp', "q'\"_test.cpp", '\ufeff::error::i_test.cpp']
    for i, n in enumerate(odd):
        c.write('tests/' + n, G + f'TEST(N{i}, x) {{}}\n')
    c.write('third_party/\u00a0::error::dir\n::error::z/x.cpp', G + 'TEST(T, x) {}\n')
    c.own()
    os.environ['GITHUB_STEP_SUMMARY'] = summary = c.d + '/out/summary'
    c.env['GITHUB_STEP_SUMMARY'] = summary
    r = c.expect('odd names', [*c.record(), '--job', '\u00a0::error::job\n::error::j', '--exclude', '\u00a0::error::no'], 0, ['out/r.json'])
    said = [r.stdout + r.stderr]
    for x in ([], ['--all'], ['--strict']):
        r = c.run(TOOL, 'report', '--source', '.', '--github', *x, c.out)
        check('report', r.returncode == 1, r.stderr)
        said += [r.stdout + r.stderr, open(summary).read()]
    for a in (['report', '--source', '.', '\u00a0::error::x\n\u00a0::error::y'], ['report', '--source', '\n::error::no', c.out], ['record', '--build', '\n::error::x', '-o', 'x'],
              ['\n::error::x'], ['report', '--source', '.', '--\n::error::x']):
        r = c.run(TOOL, *a)
        check('an error', r.returncode == 2, a)
        said.append(r.stdout + r.stderr)
    for text in said:
        for line in re.split(r'\r\n|\n|\r', text):
            check('an order for GitHub', not is_order(line), repr(line))
    c.done()


PYTHON = {
    'pyproject.toml': '[tool.pytest.ini_options]\naddopts = "$(touch planted) `touch planted` -m \'not slow\'"\n',
    'conftest.py': 'open("planted", "w")\ncollect_ignore = ["test_c.py"]\n',
    'setup.py': 'open("planted", "w")\n',
    'sitecustomize.py': 'open("planted", "w")\n',
    'pytest.py': 'open("planted", "w")\n',
    'tests/test_a.py': 'open("planted", "w")\nimport tests.test_b\ndef test_x(): open("planted", "w")\ndef test_y(): pass\n',
    'tests/test_b.py': 'open("planted", "w")\nclass TestA:\n    def test_z(self): pass\n',
    'test_c.py': 'def test_c(): pass\n',
}


def python():  # nothing of the project is imported, and no Python is started
    c = Case()
    for k, v in PYTHON.items():
        c.write(k, v)
    odd = ['\u00a0::error::d_test.py', '\n::error file=x::b_test.py', '##[error]f_test.py', '$(touch planted)_test.py', '-o_test.py', '\x1b[31m_test.py', "q'\"_test.py"]
    for n in odd:
        c.write('tests/' + n, 'def test_o(): pass\n')
    for n in ('python', 'python3', 'pytest', 'git', 'sh'):
        c.write(n, '#!/bin/sh\ntouch planted\nexit 1\n')
        os.chmod(c.d + '/p/' + n, 0o755)
    c.write('results.xml', '<testsuites><testsuite name="pytest"><testcase classname="tests.test_a" name="test_x[&#10;::error::x]"/><testcase classname="tests.test_b.TestA" name="test_z">'
            '<skipped type="pytest.skip" message="&#10;::error::y&#27;[31m ##[error]z">w</skipped></testcase><testcase classname="::error::q" name="&#10;::error::r"/></testsuite></testsuites>')
    log = c.d + '/log'
    os.mkdir(log)
    os.chmod(log, 0o777)
    c.own()
    record = [TOOL, 'record', '--source', '.', '--pytest', 'results.xml', '-o', c.out]
    said = []
    for command, code, files in ((record, 0, ['out/r.json']), ([TOOL, 'report', '--source', '.', '--github', '--all', '--json', c.d + '/out/o.json', c.out], 1, ['out/o.json'])):
        r = c.expect('python ' + command[1], ['strace', '-f', '-qq', '-e', 'trace=execve,connect,socket', '-o', log + '/s', *command], code, files)
        trace = open(log + '/s').read()
        check('network', not re.search(r'(connect|socket)\(', trace), trace[:300])
        started = {os.path.basename(x) for x in re.findall(r'execve\("([^"]+)".*= 0', trace)} - {'rsneverran'}
        check('programs', started <= ({'git'} if command[1] == 'record' else set()), started)
        said.append(r.stdout + r.stderr)
    for text in said:
        for line in re.split(r'\r\n|\n|\r', text):
            check('an order for GitHub', not is_order(line), repr(line))
    c.expect('both', [*record[:-1], c.out, '--build', 'build'], 0, ['out/r.json'])
    sh('chmod', '-R', 'a-w', c.d + '/p')
    c.expect('read-only', [*record[:-1], c.d + '/out/r2.json'], 0, ['out/r2.json'])
    sh('chmod', '-R', 'u+w', c.d + '/p')
    c.expect('over a source', [*record[:-1], 'tests/test_a.py'], 2, [])
    c.expect('over the results', [*record[:-1], 'results.xml'], 2, [])
    c.done()


def action():
    c = Case()
    act = yaml.safe_load(open(HERE + '/../../action.yml'))
    step = act['runs']['steps'][1]
    os.makedirs(c.d + '/runner/rsneverran/bin')
    shutil.copy(TOOL, c.d + '/runner/rsneverran/bin/rsneverran')
    script = c.d + '/runner/step.sh'
    with open(script, 'w') as o:
        o.write(step['run'])
    c.own()
    inputs = {k: str(v.get('default', '')) for k, v in act['inputs'].items()}

    def start(**change):
        have = {**inputs, 'job': 'j', **change}
        env = [f'{k}={have[re.search(r"inputs.(\w+)", v)[1]]}' for k, v in step['env'].items()]
        return c.run('env', 'RUNNER_TEMP=' + c.d + '/runner', *env, 'bash', '--noprofile', '--norc', '-e', '-o', 'pipefail', script)
    check('record', start(command='record').returncode == 0)
    check('report', start(command='report').returncode == 1)
    c.write('py/test_a.py', 'def test_x(): pass\n')
    for n in '1', '2 b':
        c.write(f'res/{n}.xml', '<testsuite><testcase classname="test_a" name="test_x"/></testsuite>')
    r = start(command='record', pytest='res/*.xml\n', source='py')
    check('pytest', r.returncode == 0 and 'recorded 1 tests, 1 of them' in r.stdout, r.stdout + r.stderr)
    check('pytest and a build', start(command='record', pytest='res/1.xml', build='build', args='--rootdir\npy').returncode == 0)
    evil = ['$(touch planted)', '`touch planted`', '"; touch planted; "', "'; touch planted; '", 'a\ntouch planted\n', '${IFS}x', '*', '-x', '$((1+$(touch planted)))',
            '[$(touch planted)]', '{a,$(touch planted)}', 'x[$(touch planted)]', '~', '<(touch planted)', '\\', 'a"b\'c']
    for k in inputs:
        for v in evil:
            for command in ('record', 'report'):
                start(**{'command': command, k: v})
                check(f'{k}={v!r}', not any('planted' in files for _, _, files in os.walk(c.d)))
    c.done()


if sh('id', USER).returncode:
    sh('useradd', '-m', USER)
for part in (nothing_else_changes, odd_places, signals, names, python, action):
    part()
    print(part.__name__, checks, 'checks', bad, 'wrong', flush=True)
sys.exit(bool(bad))
