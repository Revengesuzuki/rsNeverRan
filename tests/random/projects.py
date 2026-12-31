#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random projects, built with Ninja, Ninja Multi-Config and Makefiles. What "ctest -V" runs is compared with the
# record, and the cause of every other test with the one the project was made for. Needs ccache.
#   python3 projects.py path/to/rsneverran FIRST_SEED LAST_SEED SECONDS [odd]     odd: spaces and the like in names
import random,os,sys,json,subprocess,shutil,re,time
TOOL=sys.argv[1];ODD='odd' in sys.argv;W=('/tmp/pj x+y(1)é %s' if ODD else '/tmp/pj%s')%os.getpid()
GENS=['Ninja','Unix Makefiles','Ninja Multi-Config']
env=dict(os.environ,CCACHE_DIR='/tmp/ccache%s'%os.getpid(),CCACHE_BASEDIR=W,CCACHE_NOHASHDIR='1',CCACHE_SLOPPINESS='pch_defines,time_macros,include_file_mtime,include_file_ctime')
def sh(a,cwd=None,t=600):
    x=subprocess.run(a,cwd=cwd,capture_output=True,text=True,env=env,timeout=t,errors='replace');return x.returncode,x.stdout+x.stderr
bad=0;stat={};t0=time.time();limit=float(sys.argv[4]) if len(sys.argv)>4 else 1e9;done=0;skipped=0
for seed in range(int(sys.argv[2]),int(sys.argv[3])):
    if time.time()-t0>limit: break
    r=random.Random(seed);S=W+'/s';shutil.rmtree(W,ignore_errors=True);os.makedirs(S)
    exp={};n=0;fr=r.choice(['gtest','gtest','catch','doctest'])
    def test(kind=None):
        global n;n+=1
        nm='T%d'%n
        if fr=='gtest':
            k=r.choice(['p','p','f','P','ty','off']);k=kind or k
            pr='{ std::puts("RAN S.%s"); }'%nm
            s={'p':'TEST(S, %s) %s\n'%(nm,pr),'f':'struct S%d : testing::Test {};\nTEST_F(S%d, %s) { std::puts("RAN S%d.%s"); }\n'%(n,n,nm,n,nm),
               'P':'struct S%d : testing::TestWithParam<int> {};\nTEST_P(S%d, %s) { std::puts("RAN S%d.%s"); }\nINSTANTIATE_TEST_SUITE_P(I%d, S%d, testing::Values(1,2));\n'%(n,n,nm,n,nm,n,n),
               'ty':'template<class T> struct S%d : testing::Test {};\nusing Ty%d = testing::Types<int,char>;\nTYPED_TEST_SUITE(S%d, Ty%d);\nTYPED_TEST(S%d, %s) { std::puts("RAN S%d.%s"); }\n'%(n,n,n,n,n,nm,n,nm),
               'off':'TEST(S, DISABLED_%s) %s\n'%(nm,pr.replace(nm,'DISABLED_'+nm))}[k]
            name=('S.' if k in('p','off') else 'S%d.'%n)+('DISABLED_' if k=='off' else '')+nm
            return s,name,'switched-off' if k=='off' else None
        off=r.random()<.12
        if fr=='catch': return 'TEST_CASE("case %d"%s) { std::puts("RAN case %d"); }\n'%(n,', "[.]"' if off else r.choice(['',', "[x]"']),n),'case %d'%n,'switched-off' if off else None
        return 'TEST_CASE("case %d"%s) { std::puts("RAN case %d"); }\n'%(n,' * doctest::skip()' if off else '',n),'case %d'%n,'switched-off' if off else None
    H={'gtest':'#include <gtest/gtest.h>\n','catch':'#include <catch2/catch_test_macros.hpp>\n','doctest':'#include <doctest/doctest.h>\n'}[fr]+'#include <cstdio>\n'
    def body(p,cause=None,k=None,hdr=True):
        t=H if hdr else ''
        for _ in range(k or r.randint(1,3)):
            s,name,c=test()
            g=r.random()
            if g<.1: t+=r.choice(['#if 0\n','#ifdef NOPE\n','#if defined(NOPE) && 1\n'])+s+'#endif\n';c='compiled-out'
            elif g<.2: t+='#if 1\n'+s+'#endif\n'
            else: t+=r.choice(['','// TEST(No, No) {}\n','/*\n TEST_CASE("no") {} */ '])+s
            exp[p,name]=(cause if cause in('no-build-file','target-not-built','condition-false','commented-out','directory-not-added') else (c or cause))
            last[p]=exp[p,name]
        f=S+'/'+p;os.makedirs(os.path.dirname(f),exist_ok=True)
        open(f,'w').write(t.replace('\n',r.choice(['\n']*5+['\r\n'])))
    last={}
    fid=0
    def fn(d,ext=None):
        global fid;fid+=1
        return (d+'/' if d else '')+r.choice(['net','io','a+b','x-y','deep/z','p.q']+['é','sp ace','a$b','q(1)','c,d']*ODD)+'_%d_test.'%fid+(ext or r.choice(['cpp','cpp','cc','cxx','CPP']))
    main={'gtest':'GTest::gtest_main','catch':'Catch2::Catch2WithMain','doctest':'mainlib'}[fr];lib={'gtest':'GTest::gtest','catch':'Catch2::Catch2','doctest':'doctest::doctest'}[fr]
    disc={'gtest':'gtest_discover_tests','catch':'catch_discover_tests','doctest':'doctest_discover_tests'}[fr]
    def q(p,d): 
        p=p[len(d)+1:] if d else p
        return '"%s"'%p.replace('$','\\$') if ODD or r.random()<.3 else p
    tid=0
    def target(d):
        global tid;tid+=1;T='t%d'%tid;o=''
        st=r.choices(['run','noctest','excluded','filter'],[8,1,1,1])[0]
        if fr!='gtest' and st=='filter': st='run'
        c={'run':None,'noctest':'not-in-ctest','excluded':'target-not-built','filter':'not-in-ctest'}[st]
        ex='EXCLUDE_FROM_ALL ' if st=='excluded' else ''
        src=[]
        for _ in range(r.randint(1,3)): p=fn(d);body(p,c);src.append(q(p,d))
        libs=[]
        z=r.random()
        if z<.2:  # static library: the linker drops the objects
            p=fn(d);body(p,'target-not-built' if False else 'not-linked');o+='add_library(l%d STATIC %s)\ntarget_link_libraries(l%d %s)\n'%(tid,q(p,d),tid,lib);libs.append('l%d'%tid)
            if st=='excluded': exp.update({k:'not-linked-ex' for k in exp if k[0]==p and exp[k]=='not-linked'})
        elif z<.3:
            p=fn(d);body(p,c);o+='add_library(o%d OBJECT %s%s)\ntarget_link_libraries(o%d %s)\n'%(tid,'EXCLUDE_FROM_ALL ' if ex else '',q(p,d),tid,lib);src.append('$<TARGET_OBJECTS:o%d>'%tid)
        elif z<.4 and fr=='gtest':
            p=fn(d);body(p,c);o+='add_library(h%d SHARED %s%s)\ntarget_link_libraries(h%d %s)\n'%(tid,'EXCLUDE_FROM_ALL ' if ex else '',q(p,d),tid,lib);libs.append('-Wl,--no-as-needed h%d'%tid)
        elif z<.5:
            inc=(d+'/' if d else '')+'part%d.inc'%tid;body(inc,c,hdr=False)
            p=(d+'/' if d else '')+'incl_%d_test.cpp'%tid;open(S+'/'+p,'w').write(H+'#include "part%d.inc"\n'%tid);src.append(q(p,d))
        o+='add_executable(%s %s%s)\ntarget_link_libraries(%s %s %s %s)\n'%(T,ex,r.choice([' ','\n  ']).join(src),T,' '.join(libs),lib,main)
        if r.random()<.15: o+='set_target_properties(%s PROPERTIES UNITY_BUILD ON)\n'%T
        if r.random()<.15 and '.dir' not in o and 'OUTPUT_NAME' not in o: o+='set_target_properties(%s PROPERTIES VERSION 1.2)\n'%T
        if r.random()<.15: o+='add_library(al%d INTERFACE)\ntarget_compile_definitions(al%d INTERFACE FOO=1)\ntarget_link_libraries(%s al%d)\n'%(tid,tid,T,tid)
        if r.random()<.15: o+='set_target_properties(%s PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF CXX_VISIBILITY_PRESET hidden)\n'%T
        if r.random()<.15: o+='target_precompile_headers(%s PRIVATE <vector>)\n'%T
        if r.random()<.15: o+='set_target_properties(%s PROPERTIES OUTPUT_NAME "%s")\n'%(T,r.choice(['my.'+T,'a b '+T,'x+'+T]))
        if r.random()<.1: o+='set_target_properties(%s PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")\n'%T
        if st=='run':
            k=r.random()
            if k<.4: o+=disc+'(%s%s)\n'%(T,r.choice(['',' TEST_PREFIX pre.','']))
            elif k<.6: o+='add_test(NAME %s COMMAND %s)\n'%(T,T)
            elif k<.65 and 'OUTPUT_' not in o: o+='add_test(%s %s)\n'%(T,T)
            elif k<.7: o+='add_test(NAME %s COMMAND ${CMAKE_COMMAND} -E chdir / $<TARGET_FILE:%s>)\nset_tests_properties(%s PROPERTIES WORKING_DIRECTORY /tmp)\n'%(T,T,T)
            elif k<.75: o+='add_test(NAME %s COMMAND sh -c "cd / && \'$<TARGET_FILE:%s>\' 2>&1 | cat")\n'%(T,T)
            elif k<.8: o+='add_test(NAME %s COMMAND sh -c "cd \'$<TARGET_FILE_DIR:%s>\' && \'./$<TARGET_FILE_NAME:%s>\'")\n'%(T,T,T)
            elif k<.85 and fr=='gtest': o+=disc+'(%s DISCOVERY_MODE PRE_TEST)\n'%T
            elif k<.9 and fr=='gtest': o+='add_test(NAME %s COMMAND %s)\nset_tests_properties(%s PROPERTIES ENVIRONMENT "GTEST_FILTER=*;GTEST_COLOR=no")\n'%(T,T,T)
            elif k<.9: o+='add_test(NAME %s COMMAND %s)\n'%(T,T)
            else: o+='add_test(NAME %s COMMAND ${CMAKE_COMMAND} -E env X=1 $<TARGET_FILE:%s>)\n'%(T,T)
        if st=='filter': o+='add_test(NAME %s COMMAND %s --gtest_filter=No.Such)\n'%(T,T)
        return o
    def dir(d,depth):
        o='';
        for _ in range(r.randint(1,2)):
            k=r.random()
            o+=target(d) if k<.75 else ''
            if .75<k<.83: body(fn(d),'no-build-file')
            if .83<k<.9: p=fn(d);body(p,'commented-out');o+='#add_executable(gone%d %s)\n'%(fid,'"'+(p[len(d)+1:] if d else p)+'"')
            if .9<k: p=fn(d);body(p,'condition-false');o+='if(WIN32 AND NOT UNIX)\n  add_executable(w%d %s)\nendif()\n'%(fid,q(p,d))
        if depth<2 and r.random()<.6:
            global fid2;fid2+=1;s=r.choice(['sub','a b','.hid','x+y','v1.2','deep/er']+['ü b','q(2)']*ODD)+str(fid2);D=(d+'/' if d else '')+s
            sub=dir(D,depth+1);os.makedirs(S+'/'+D,exist_ok=True);open(S+'/'+D+'/CMakeLists.txt','w').write(sub)
            z=r.random()
            if z<.12:   # nothing in there is built, and CTest is not told either
                for key in exp:
                    if key[0].startswith(D+'/') and exp[key] not in('no-build-file','commented-out','condition-false','directory-not-added'): exp[key]='target-not-built'
                o+='add_subdirectory("%s" EXCLUDE_FROM_ALL)\n'%s
                sub=re.sub(r'(?m)^(add_test|gtest_disc|catch_disc|doctest_disc|set_tests_prop).*\n','',sub);open(S+'/'+D+'/CMakeLists.txt','w').write(sub)
                for a,_,fs in os.walk(S+'/'+D):
                    for f in fs:
                        if f=='CMakeLists.txt': t=open(a+'/'+f).read();open(a+'/'+f,'w').write(re.sub(r'(?m)^(add_test|gtest_disc|catch_disc|doctest_disc|set_tests_prop).*\n','',t))
            elif z<.24:
                for key in exp:
                    if key[0].startswith(D+'/'): 
                        if exp[key] not in('no-build-file','commented-out'): exp[key]='directory-not-added'
                o+=r.choice(['','# add_subdirectory(%s)\n'%s])
            else: o+='add_subdirectory("%s")\n'%s
        return o
    fid2=0;dead={}
    below=r.random()<.3
    if below: S0=S;S=S+'/cpp';os.makedirs(S)
    b=dir('',0)
    pk={'gtest':'find_package(GTest REQUIRED)\ninclude(GoogleTest)\n','catch':'find_package(Catch2 3 REQUIRED)\ninclude(Catch)\n','doctest':'find_package(doctest REQUIRED)\ninclude(doctest)\nfile(WRITE ${CMAKE_BINARY_DIR}/m.cpp "#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\\n#include <doctest/doctest.h>\\n")\nadd_library(mainlib OBJECT ${CMAKE_BINARY_DIR}/m.cpp)\ntarget_link_libraries(mainlib doctest::doctest)\n'}[fr]
    open(S+'/CMakeLists.txt','w').write('cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nset(CMAKE_LINK_DEPENDS_USE_LINKER OFF)\nset(CMAKE_CXX_SOURCE_FILE_EXTENSIONS ${CMAKE_CXX_SOURCE_FILE_EXTENSIONS} CPP)\nenable_testing()\n'+pk+b)
    if not exp: continue
    outs=[];inside=r.random()<.3;insrc=r.random()<.15
    if below:
        exp={('cpp/'+a,n):c for (a,n),c in exp.items()}
    alltxt=''.join(open(os.path.join(a,f)).read() for a,_,b_ in os.walk(S) for f in b_ if f=='CMakeLists.txt')
    for i,g in enumerate(GENS):
        B=S+'/out' if inside else W+'/b%d'%i
        if inside: shutil.rmtree(B,ignore_errors=True)
        R0=S0 if below else S
        c,o=sh(['cmake','-S',S,'-B',B,'-G',g,'-DCMAKE_BUILD_TYPE=Debug','-DCMAKE_CXX_COMPILER_LAUNCHER=ccache','-DCMAKE_CXX_FLAGS_DEBUG=-O0'])
        if c==0: c,o=sh(['cmake','--build',B,'--config','Debug','-j2'])
        if c: print(seed,g,'does not build',o[-600:]);skipped+=1;break
        c,o=sh([TOOL,'record','--build',B,'--source',R0,'--job','j','-o',W+'/r.json'])
        if c and 'no configuration has been built' in o and not set(exp.values())-{'no-build-file','condition-false','commented-out','target-not-built','not-linked-ex','directory-not-added'}: skipped+=1;break
        if c: print(seed,g,'record',c,o);bad+=1;break
        c,rep=sh([TOOL,'report','--source',R0,'--json',W+'/o%d.json'%i,W+'/r.json'])
        _,ct=sh(['ctest','-V','-C','Debug'],B);ran=set(re.findall(r'^\d+: RAN (.*)$',ct,re.M))
        R=json.load(open(W+'/r.json'));got={(t['file'],t['name']):t['state'] for t in R['tests']}
        O={(e['file'],e['name']):e['cause'] for e in json.load(open(W+'/o%d.json'%i))['not_seen']}
        if set(got)!=set(exp): bad+=1;print(seed,g,'scan differs',set(got)^set(exp))
        for k in got:
            if (got[k]=='runs')!=(k[1] in ran): bad+=1;print(seed,g,'WRONG',k,got[k],k[1] in ran)
            e=exp.get(k)
            stat[e,O.get(k)]=stat.get((e,O.get(k)),0)+1
            if e!=O.get(k) and e!='not-linked-ex' and (e,O.get(k))!=('switched-off','not-linked') and not(O.get(k)=='unclear' and (e=='not-in-ctest' and 'No tests were found' in ct or e=='not-linked' and ' lists no tests at all' in rep)): bad+=1;print(seed,g,'cause',k,'expected',e,'got',O.get(k))
        outs.append((O,R['notes'] if 0 else 0))
        if g==GENS[-1]: done+=1
    if len(outs)==3 and not(outs[0]==outs[1]==outs[2]): bad+=1;print(seed,'generators differ')
    if '-k' in sys.argv: sys.exit()
    if bad>12: break
print(stat,'projects',done,'bad',bad,'skipped',skipped);shutil.rmtree(W,ignore_errors=True);shutil.rmtree(env['CCACHE_DIR'],ignore_errors=True)
