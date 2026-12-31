#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random projects in which a file belongs to several targets, files and tests share their names, and programs mix
# frameworks. They are recorded with --direct, --ctest-arg, --config, --include and --exclude, and what runs is
# compared with the record.
#   python3 targets.py path/to/rsneverran FIRST_SEED LAST_SEED SECONDS
import random,os,sys,json,subprocess,shutil,re,time
TOOL=os.path.abspath(sys.argv[1]);W='/tmp/tg%s'%os.getpid();limit=float(sys.argv[4]);t0=time.time()
env=dict(os.environ,CCACHE_DIR='/tmp/ccache%s'%os.getpid(),CCACHE_BASEDIR=W,CCACHE_NOHASHDIR='1')
def sh(a,cwd=None):
    x=subprocess.run(a,cwd=cwd,capture_output=True,text=True,env=env,timeout=600,errors='replace');return x.returncode,x.stdout+x.stderr
HEAD={'g':'#include <gtest/gtest.h>\n','c':'#include <catch2/catch_test_macros.hpp>\n','d':'#include <doctest/doctest.h>\n','b':'#include <boost/test/unit_test.hpp>\n'}
LIB={'g':'GTest::gtest','c':'Catch2::Catch2','d':'doctest::doctest','b':'Boost::headers'}
OWN={'gc':'#include <gtest/gtest.h>\n#include <catch2/catch_session.hpp>\nint main(int c, char** v) {\n  std::string a = c > 1 ? v[1] : "";\n  if (c > 1) { if (a.rfind("--gtest", 0) == 0) { testing::InitGoogleTest(&c, v); return RUN_ALL_TESTS(); } return Catch::Session().run(c, v); }\n  testing::InitGoogleTest(&c, v);\n  int r = RUN_ALL_TESTS();\n  return r + Catch::Session().run(c, v);\n}\n',
     'gd':'#define DOCTEST_CONFIG_IMPLEMENT\n#include <doctest/doctest.h>\n#include <gtest/gtest.h>\nint main(int c, char** v) {\n  std::string a = c > 1 ? v[1] : "";\n  if (a.rfind("--gtest", 0) == 0) { testing::InitGoogleTest(&c, v); return RUN_ALL_TESTS(); }\n  doctest::Context x(c, v);\n  int r = x.run();\n  if (x.shouldExit()) return r;\n  testing::InitGoogleTest(&c, v);\n  return r + RUN_ALL_TESTS();\n}\n'}
MAIN={'g':'#include <gtest/gtest.h>\nint main(int c, char** v) { testing::InitGoogleTest(&c, v); return RUN_ALL_TESTS(); }\n','c':'#include <catch2/catch_session.hpp>\nint main(int c, char** v) { return Catch::Session().run(c, v); }\n',
      'd':'#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n','b':'#define BOOST_TEST_MODULE m\n#include <boost/test/included/unit_test.hpp>\n'}
bad=done=skipped=runs=0
for seed in range(int(sys.argv[2]),int(sys.argv[3])):
    if time.time()-t0>limit or bad>8: break
    r=random.Random(seed);S=W+'/s';shutil.rmtree(W,ignore_errors=True);os.makedirs(S)
    files={};ids={}  # path -> framework; id -> (path, name)
    dirs=['','a/','b/','lib/a/','third_party/x/','third_party/y/','own/external/','skip/']
    for i in range(r.randint(3,8)):
        p=r.choice(dirs)+r.choice(['x','y','z'])+'_test.cpp'
        if p in files: continue
        fr=r.choice('ggggccddb');files[p]=fr;t=HEAD[fr]+'#include <cstdio>\n'
        used=set()
        for k in range(r.randint(1,3)):
            nm='N%d'%r.randint(1,5)
            while nm in used: nm+='x'
            used.add(nm);u='%d_%d'%(i,k);b='{ std::puts("RAN %s"); }\n'%u
            g=r.choice(['','','','#ifdef VAR1\n','#ifndef VAR1\n','#ifdef VAR2\n','#ifndef NDEBUG\n'])
            if fr=='g': s='TEST(S, %s) '%nm;name='S.'+nm
            elif fr=='b': s='BOOST_AUTO_TEST_CASE(%s) '%nm;name=nm
            else: s='TEST_CASE("%s") '%nm;name=nm
            t+=g+s+b+('#endif\n' if g else '');ids[u]=(p,name)
        os.makedirs(os.path.dirname(S+'/'+p),exist_ok=True);open(S+'/'+p,'w').write(t)
    for k,v in list(OWN.items())+list(MAIN.items()): open(S+'/main_%s.cpp'%k,'w').write(v)
    cm='cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nset(CMAKE_LINK_DEPENDS_USE_LINKER OFF)\nset(CMAKE_CXX_FLAGS "-O0 -w")\nset(CMAKE_CXX_FLAGS_DEBUG "")\nset(CMAKE_CXX_FLAGS_RELEASE -DNDEBUG)\nif(POLICY CMP0167)\n cmake_policy(SET CMP0167 NEW)\nendif()\n'
    cm+='find_package(GTest REQUIRED)\nfind_package(Catch2 3 REQUIRED)\nfind_package(doctest REQUIRED)\nfind_package(Boost REQUIRED)\ninclude(GoogleTest)\ninclude(Catch)\ninclude(doctest)\nenable_testing()\n'
    names=[];tests=0;direct=[]
    for i in range(r.randint(1,4)):
        T='t%d'%i;fr=r.choice(['g','g','c','d','b','gc','gd'])
        def pick(): return [p for p in files if files[p] in fr and r.random()<.6]
        src=pick();o=''
        def unique(ps):  # one name twice in one program is an error in GoogleTest, Catch2 and Boost.Test
            seen=set();v=[]
            for p in ps:
                n={(files[p],nm) for q_,nm in ids.values() if q_==p}
                if not n&seen: seen|=n;v.append(p)
            return v
        src=unique(src)
        if not src: continue
        lib=[p for p in src if r.random()<.2];src=[p for p in src if p not in lib]
        d=r.choice(['','','VAR1','VAR1;VAR2','VAR2'])
        L=' '.join(LIB[f] for f in fr)
        o+='add_executable(%s main_%s.cpp %s)\ntarget_link_libraries(%s %%s%s)\n'%(T,fr,' '.join(src),T,L)
        k=r.random();ln=''
        if lib:
            kind=r.choice(['STATIC','STATIC','OBJECT']+['SHARED']*(fr=='g'));o='add_library(l%d %s %s)\ntarget_link_libraries(l%d %s)\n'%(i,kind,' '.join(lib),i,L)+o
            if d: o+='target_compile_definitions(l%d PRIVATE "%s")\n'%(i,d)
            ln={'SHARED':'-Wl,--no-as-needed l%d -Wl,--as-needed '%i}.get(kind,'l%d '%i)
        o=o%ln
        if d: o+='target_compile_definitions(%s PRIVATE "%s")\n'%(T,d)
        if r.random()<.2: o+='set_target_properties(%s PROPERTIES OUTPUT_NAME %s RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>/%s)\n'%(T,'prog',T)
        how=r.choice(['add','add','disc','disc','none'])
        if how=='disc' and len(fr)==1 and fr in 'gcd': o+={'g':'gtest','c':'catch','d':'doctest'}[fr]+'_discover_tests(%s%s)\n'%(T,r.choice([' TEST_PREFIX %s.'%T,'']) );tests+=1
        elif how!='none':
            for j in range(r.randint(1,2)):
                n='%s_%d'%(T,j);a=''
                if j or r.random()<.2: a={'g':' --gtest_filter=S.N1*:S.N2','c':' N1','d':' -tc=N1*','b':' --run_test=N1'}.get(fr,'')
                o+='add_test(NAME %s COMMAND %s%s)\n'%(n,T,a);tests+=1
                l=r.choice(['','unit','slow'])
                if l: o+='set_tests_properties(%s PROPERTIES LABELS %s)\n'%(n,l)
        cm+=o;names.append(T)
        if r.random()<.25: direct.append(T)
    if not names: continue
    open(S+'/CMakeLists.txt','w').write(cm)
    gen=r.choice(['Ninja','Unix Makefiles','Ninja Multi-Config','Ninja Multi-Config']);B=W+'/b';multi=gen[-1]=='g'
    cfg=r.choice(['Debug','Release']);c,o=sh(['cmake','-S',S,'-B',B,'-G',gen,'-DCMAKE_BUILD_TYPE='+cfg,'-DCMAKE_CXX_COMPILER_LAUNCHER=ccache'])
    both=multi and r.random()<.5
    for x in ([{'Debug':'Release','Release':'Debug'}[cfg]] if both else [])+[cfg]:
        if c==0: c,o=sh(['cmake','--build',B,'--config',x,'-j2'])
    if c: print(seed,'does not build',o[-500:]);skipped+=1;continue
    ca=r.choice([[],[],['-L','unit'],['-LE','slow'],['-R','t[01]'],['-E','_1$']]) if tests else []
    a=[TOOL,'record','--build',B,'-o',W+'/r.json']
    for x in ca: a+=['--ctest-arg',x]
    if multi and (both or r.random()<.5): a+=['--config',cfg]
    gone={'third_party/x','third_party/y','own/external'}
    x=r.choice(['','','third_party','third_party/x','third_party/y'])
    if x: a+=['--include',x];gone={g for g in gone if not (g+'/').startswith(x+'/')}
    if r.random()<.4: a+=['--include',r.choice(['own/external','own/external/','./own/external'])];gone-={'own/external'}
    if r.random()<.4: a+=['--exclude',r.choice(['skip','skip/'])];gone|={'skip'}
    # the files of the programs, by target
    c,o=sh(['cmake','--build',B,'--config',cfg,'-j2']);exe={}
    for T in names:
        base=B+('/'+cfg if multi else '')
        for e in (base+'/'+T,B+'/'+cfg+'/'+T+'/prog'):
            if os.path.isfile(e): exe[T]=e
    ran=set()
    for T in direct:
        a+=['--direct',r.choice([os.path.relpath(exe[T],B)]+[os.path.basename(exe[T])]*(not exe[T].endswith('prog')))]
        ran|=set(re.findall(r'RAN (\w+)$',sh([exe[T]],B)[1],re.M))
    if tests:
        _,o=sh(['ctest','-V','-C',cfg]+ca,B);ran|=set(re.findall(r'^\d+: RAN (\w+)$',o,re.M))
    else:
        for T in names: ran|=set() # enable_testing() without tests: could not be checked
    c,o=sh(a)
    if c: print(seed,'record',c,o[-300:],a);bad+=1;continue
    R=json.load(open(W+'/r.json'));got={(t['file'],t['name']):t['state'] for t in R['tests']}
    want={k for k in ids.values() if not any(k[0].startswith(g+'/') for g in gone)}
    if set(got)!=want: bad+=1;print(seed,'scan differs',set(got)^want,a[4:])
    really={ids[u] for u in ran}
    for k in sorted(got):
        if (got[k]=='runs')!=(k in really): bad+=1;print(seed,gen,'WRONG',k,got[k],'ran' if k in really else 'did not run',a[6:])
    runs+=len(really);done+=1
    if '-k' in sys.argv: sys.exit()
print('projects',done,'tests that ran',runs,'bad',bad,'skipped',skipped);shutil.rmtree(W,ignore_errors=True);shutil.rmtree(env['CCACHE_DIR'],ignore_errors=True)
