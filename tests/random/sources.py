#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random source files with tests between comments, strings and directives. They are compiled, and what the
# program lists is compared with what record finds.
#   python3 sources.py path/to/rsneverran FIRST_SEED SECONDS
import random,os,sys,json,subprocess,shutil,re,time
TOOL=os.path.abspath(sys.argv[1]);seed=int(sys.argv[2]);limit=float(sys.argv[3]);W='/tmp/sr%s'%os.getpid();os.makedirs(W+'/s')
t0=time.time();bad=done=nb=tot=0
def gen(r,fr,idx):
    n=0;o=[];real=[]
    NL='\n'
    def cont(): return r.choice(['','','','\\\n',' \\\n '])
    def gap(): return r.choice(['',' ','\n','/* x */','/* TEST(No, a) {} */',' // TEST(No, b) {}\n','\t','/*\n*/',' \\\n','  // y \\\n TEST(No, c) {}\n','/* " */',"/* ' */",' // "\n'])
    def body(): return r.choice(['{}','{ int a = 1; (void)a; }','try {} catch (...) {}','{ const char* s = "TEST(No, d) {}"; (void)s; }','{ char c = \'"\'; (void)c; }','{ auto s = R"(TEST(No, e) {} " )"; (void)s; }','\n#if 1\n{}\n#else\n{ }\n#endif\n','{\n#ifdef NOPE\n } TEST(No, f) { \n#endif\n}','try /* } */ { } catch (int) { }','{ auto x = 1\'0\'0; (void)x; }','{ struct A { int b = 0; } a; (void)a; }','\n#define ZZ 1\n{}'])
    def strs():  # catch name
        nonlocal n;n+=1
        base='n%d'%n
        k=r.randrange(9)
        if k==0: return '"%s a, b (c)"'%base,base+' a, b (c)'
        if k==1: return '"%s" "x"'%base,base+'x'
        if k==2: return '"%s"%s"y z"'%(base,gap()),base+'y z'
        if k==3: return 'R"(%s "q" \\n)"'%base,base+' "q" \\n'
        if k==4: return '"%s \\"q\\" \\\\ \\\'"'%base,base+' "q" \\ \''
        if k==5: return 'R"ab(%s )" )a" x)ab"'%base,base+' )" )a" x'
        if k==6: return '"%s // no"'%base,base+' // no'
        if k==7: return '"%s /* no"'%base,base+' /* no'
        return '"%s"'%base,base
    noise=['int v%d = 0;','// TEST(No, g) {}','/* TEST(No, h) {}\n TEST_CASE("no") {} */','const char* s%d = "TEST(No, i) {}";','const char* s%d = "a\\"TEST(No, j) {}";','const char* s%d = R"(\nTEST(No, k) {}\n)";','const char* s%d = R"x(\n)" TEST_CASE("no") {} \n)x";',"char c%d = '\\'';","char c%d = '\"';",'#define Q%d \'"\' /* TEST(No, l) {}\n TEST(No, m) {} */','#define M%d(x) TEST(No, x) \\\n {}','#if 0\nTEST(No, n) {}\nTEST_CASE("no %d") {}\n#endif','#ifdef NOPE\n#  if 1\nTEST(No, o) {}\n#  else\n it\'s "bad\n#  endif\n#endif','auto l%d = LR"(TEST(No, p) {})";','auto u%d = u8"TEST(No, q) {}";','namespace x%d {}','int d%d = 1\'000\'000;','int h%d = 0xAB\'CD;','#define E%d "a" // " \n','#include <vector> /* TEST(No, r) {} */','const char* z%d = "\\\nTEST(No, s) {}";','struct K%d { int TEST_CASES(int); };','int e%d = \'a\' + \'\\\\\';','#define S%d(a, ...) #a /* \n */ "x"','static int TESTS%d() { return 0; }','#if 1 // TEST(No, t)\n#endif', 'int g%d = 5; // \\\nTEST(No, u) {}','#undef NOPE%d','int w%d = 3 /* a */ / 2; // * /','const char* j%d = "a" /* " */ "b";','#if defined(X) && \\\n  0\nTEST(No, v) {}\n#elif 0\nTEST(No, w) {}\n#endif']
    for _ in range(r.randint(25,60)):
        if r.random()<.5:
            x=r.choice(noise);x=('\n' if o and not o[-1].endswith('\n') and '#' in x else '')+x;o.append(x.replace('%d',str(len(o)*100+idx)));o.append('\n');continue
        guard=r.random()<.12
        if guard and o and not o[-1].endswith('\n'): o.append('\n')
        if guard: o.append(r.choice(['#if 1','#ifndef NOPE','#if 0\n#else','# if defined(__cplusplus)','#if 0\nTEST(No, x) {}\n#elif 1'])+'\n')
        if fr=='g':
            n+=1;a='S%d'%(n%5);b='T%d'%n
            m=r.choice(['TEST']*4+['GTEST_TEST'])
            o.append(m+gap()+'('+gap()+a+gap()+','+gap()+b+gap()+')'+gap()+body());real.append(a+'.'+b)
        else:
            s,v=strs();m=r.choice(['TEST_CASE']*4+['CATCH_TEST_CASE' if 0 else 'TEST_CASE','SCENARIO','TEST_CASE_METHOD'])
            tag=r.choice(['','',', "[x]"',', "[x]" "[y]"',','+gap()+'"[z]"'+gap()])
            if m=='TEST_CASE_METHOD': o.append(m+gap()+'(Fix'+gap()+','+gap()+s+gap()+tag+')'+gap()+body())
            else: o.append(m+gap()+'('+gap()+s+gap()+tag+')'+gap()+body())
            if m=='SCENARIO': v='Scenario: '+v
            real.append(v)
        o.append(r.choice(['\n','\n','\n',' ']) if not o[-1].rstrip(' ').endswith('\n') and not guard else '\n')
        if guard: o.append('#endif\n')
    t={'g':'#include <gtest/gtest.h>\n','c':'#include <catch2/catch_test_macros.hpp>\nstruct Fix {};\n'}[fr]+''.join(o)+'\n'
    if r.random()<.3: t=t.replace('\n','\r\n')
    return t,real
BL={}
for fr in 'gc':
    os.makedirs(W+'/pre',exist_ok=True)
while time.time()-t0<limit and bad<5:
    r=random.Random(seed);seed+=1;fr=r.choice('gc');K=4
    S=W+'/s';shutil.rmtree(W+'/b',ignore_errors=True);want={}
    names=[]
    for i in range(K):
        t,real=gen(r,fr,i)
        if fr=='g': t=re.sub(r'\bS(\d)\b',r'S%d\1'%(i+1),t);real=[re.sub(r'^S(\d)',r'S%d\1'%(i+1),x) for x in real]
        else: t=re.sub(r'(?<!\w)n(\d+)',r'f%dn\1'%i,t);real=[re.sub(r'(?<!\w)n(\d+)',r'f%dn\1'%i,x) for x in real]
        open(S+'/t%d.cpp'%i,'w',newline='').write(t)
        ok=subprocess.run(['g++','-std=c++17','-w','-fsyntax-only',S+'/t%d.cpp'%i],capture_output=True,text=True)
        if ok.returncode: nb+=1;(print(seed-1,i,ok.stderr[:500]) if nb<3 else 0);open(S+'/t%d.cpp'%i,'w').write('');continue
        names.append('t%d.cpp'%i);want['t%d.cpp'%i]=sorted(real)
    if not names: continue
    open(S+'/CMakeLists.txt','w').write('cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nset(CMAKE_CXX_FLAGS "-w -O0")\nenable_testing()\n'+{'g':'find_package(GTest REQUIRED)\n','c':'find_package(Catch2 3 REQUIRED)\n'}[fr]+'add_executable(t %s)\ntarget_link_libraries(t %s)\nadd_test(NAME t COMMAND t)\n'%(' '.join(names),{'g':'GTest::gtest_main','c':'Catch2::Catch2WithMain'}[fr]))
    x=subprocess.run('cmake -S s -B b -G Ninja && cmake --build b -j1',shell=True,cwd=W,capture_output=True,text=True)
    if x.returncode: nb+=1;print(seed-1,'build',x.stdout[-600:]);continue
    if fr=='c':
        l=subprocess.run([W+'/b/t','--list-tests','--reporter','xml'],capture_output=True,text=True).stdout;c=l.count('<TestCase>')
    else: l=subprocess.run([W+'/b/t','--gtest_list_tests'],capture_output=True,text=True).stdout;c=sum(z.startswith('  ') for z in l.split('\n'))
    x=subprocess.run([TOOL,'record','--build','b','-o','r.json'],cwd=W,capture_output=True,text=True)
    T=json.load(open(W+'/r.json'))['tests'];done+=1
    got={f:sorted(t['name'] for t in T if t['file']==f and t['state']=='runs') for f in names}
    dead=[t for t in T if t['state']!='runs' and t['state']!='compiled-out' and t['framework']!='unknown framework']
    tot+=c
    if got!=want or c!=sum(map(len,want.values())) or dead:
        bad+=1;print(seed-1,fr,'listed by the program',c)
        for f in names:
            if got[f]!=want[f]: print('  ',f,'too many',[x for x in got[f] if x not in want[f]],'missing',[x for x in want[f] if x not in got[f]])
        for t in dead[:4]: print('  ',t)
print('programs',done,'tests',tot,'not compiled',nb,'bad',bad);shutil.rmtree(W)
