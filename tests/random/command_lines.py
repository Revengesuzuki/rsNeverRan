#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random command lines in CTest, some behind env, cmake -E env or sh -c. What runs is compared with the record.
#   python3 command_lines.py path/to/rsneverran gtest|catch|doctest|boost FIRST_SEED SECONDS
import random,os,sys,json,subprocess,shutil,re,time
TOOL=sys.argv[1];FR=sys.argv[2];seed0=int(sys.argv[3]);limit=float(sys.argv[4]);W='/tmp/cl%s_%s'%(FR,os.getpid());S=W+'/s';B=W+'/b'
os.makedirs(S);P='std::puts("RAN %s");'
T={}
if FR=='gtest':
    N=['A.One','A.Two','B.One','B.DISABLED_Off','AB.Two','DISABLED_C.x','C1.one_two'];T={n:n for n in N}
    src='#include <gtest/gtest.h>\n#include <cstdio>\n'+''.join('TEST(%s, %s) { %s }\n'%(*n.split('.'),P%n) for n in N)
    L='GTest::gtest_main';pk='find_package(GTest REQUIRED)'
    def flt(r): return r.choice(['','-',':'])*(r.random()<.2)+r.choice([':','-',':-','']).join(r.choice(N+['*','A*','*.One','?.*','*_*','C?.*','a.one','*DIS*','No.Such','B.','A.One*'])for _ in range(r.randint(1,3)))
    def args(r):
        a=[]
        for _ in range(r.choice([0,1,1,2,3])):
            a.append(r.choice([lambda:'--gtest_filter='+flt(r)]*5+[lambda:r.choice(['--gtest_also_run_disabled_tests','--gtest_also_run_disabled_tests=0','--gtest_shuffle','--gtest_color=no','--gtest_brief=1','--gtest_repeat=2','--gtest_repeat=0','--gtest_repeat=1','--gtest_break_on_failure=0','--gtest-filter=A.*','--gtest_fail_fast','--gtest_random_seed=3','--gtest_list_tests=0','--gtest_filtre=x','-x','name','--gtest_list_tests','--gtest_throw_on_failure','--gtest_print_utf8=0','--gtest_print_time','--gtest_death_test_style=fast','--gtest_output=','--gtest_flagfile='+W+'/ff%d'%r.randrange(4),'--','--help','--gtest_filter'])])())
        return a
    def en(r): return {k:v for k,v in [('GTEST_FILTER',flt(r)),('GTEST_ALSO_RUN_DISABLED_TESTS',r.choice('01')),('GTEST_TOTAL_SHARDS','3'),('GTEST_SHARD_INDEX',r.choice('0123')),('GTEST_REPEAT',r.choice('012')),('X','a=b')] if r.random()<.15}
    for i,t in enumerate(['--gtest_filter=A.*\n','\n--gtest_also_run_disabled_tests\n--gtest_filter=B.*:DIS*','--gtest_filter=C*\nbad\n','--gtest_color=no\n--gtest-x\n']): open(W+'/ff%d'%i,'w').write(t)
elif FR=='catch':
    C=[('one','[x]'),('two','[x][y]'),('one, two','[y]'),('hid','[.][x]'),('a [b] c',''),('star*',''),('back\\\\slash','[z]'),('Upper Case','[x]'),('bench','[!benchmark]'),('may','[!mayfail]'),('"q"'.replace('"','\\"'),'')]
    N=[re.sub(r'\\(.)',r'\1',a) for a,_ in C]
    src='#include <catch2/catch_test_macros.hpp>\n#include <cstdio>\n'+''.join('TEST_CASE("%s"%s) { %s }\n'%(a,', "%s"'%b if b else '',P%a) for a,b in C);L='Catch2::Catch2WithMain';pk='find_package(Catch2 3 REQUIRED)'
    esc=lambda n:re.sub(r'([\\,\[\]"])',r'\\\1',n)
    def spec(r): return r.choice(['','','~','exclude:'])+r.choice([esc(r.choice(N)),r.choice(N),'[x]','[y]','[x][y]','~[x]','*','one*','*two','*e*','[.]','[x],[z]','"one"','nothing','upper case','[none]','[!benchmark]','one,two','a \\[b\\] c','[.x]','*, *'])
    def args(r):
        a=[]
        for _ in range(r.choice([0,1,1,1,2,3])):
            a+=r.choice([lambda:[spec(r)]]*5+[lambda:r.choice([['-r','compact'],['--reporter=compact'],['--order','lex'],['--order=decl'],['--rng-seed','3'],['-a'],['-s'],['-#'],['--warn','NoAssertions'],['-d','yes'],['--colour-mode','none'],['-v','quiet'],['--list-tags'],['--list-tests'],['-h'],['-?'],['-f',W+'/ff%d'%r.randrange(2)],['--shard-count','2','--order','decl'],['--shard-count','2','--shard-index','1','--order','decl'],['-x','2'],['-b'],['-c','sec'],['--allow-running-no-tests'],['--skip-benchmarks'],['-i'],['--benchmark-samples','1'],['--min-duration','1'],['--verbosity=quiet'],['--no-such'],['--use-colour','no'],['-sr','compact'],['-r:compact'],['-bax','3'],['-so',W+'/oo'],['--order:lex'],['-ed','no'],['-av','high'],['-p','c:x'],['-g','0'],['[#t]'],['-o',W+'/oo']])])()
        return a
    def en(r): return {}
    for i,t in enumerate(['one\n[y]\n','"one, two"\n\n[z]']): open(W+'/ff%d'%i,'w').write(t)
elif FR=='doctest':
    C=[('one','s1',''),('two','s1',''),('one, two','s2',''),('skip','s2',' * doctest::skip()'),('star*x',None,''),('Upper Case',None,''),('back\\\\s',None,''),('q "q"'.replace('"','\\"'),'s 3','')]
    N=[re.sub(r'\\(.)',r'\1',a) for a,_,_ in C]
    src='#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN\n#include <doctest/doctest.h>\n#include <cstdio>\n'+''.join(('TEST_SUITE("%s") {\n'%s if s else '')+'TEST_CASE("%s"%s) { %s }\n'%(a,d,P%a)+('}\n' if s else '') for a,s,d in C);L='doctest::doctest';pk='find_package(doctest REQUIRED)'
    def val(r): return ','.join(r.choice([r.choice(N),r.choice(N).replace(',','\\,'),'*','one*','*w*','ONE','s1','s?','s 3','*t.cpp','none','"one, two"']) for _ in range(r.choice([1,1,2])))
    def args(r):
        a=[]
        for _ in range(r.choice([0,1,1,2,3])):
            a.append(r.choice([lambda:'-%s%s=%s'%(r.choice(['','-','-dt-','dt-']),r.choice(['tc','test-case','tce','test-case-exclude','ts','tse','sf','sfe','test-suite']),val(r))]*4+[lambda:r.choice(['-no-run','--dt-no-run','-nr=true','--no-run=false','-nr=0','--help=1','-?','-h=0','-v=0','--list-test-cases=0','-ltc=1','--count=0','-c=1','--exit=1','-e','-npf','-nl=1','-m','--minimal','-q=1','--out='+W+'/o','-o='+W+'/o','-r=xml','--reporters=junit','-r=console,xml','-sce=y','--subcase=zz','-scfl=0','--abort-after=1','-f=0','-l=0','--first=x','-l=99','-f=3 ','--rand-seed=1','-ob=file','-ob=suite','-ob=none','--no-skip=no','-nsk','-ndl','-fc=1','-gfl','-npn','-nv','--no-colors','--dt-','--','-','-tc','-tc=','-ts=','--test-case= one','-tc=*,','-tc=,one','-lts','-lts=1','-lr=0','--dt-list-test-cases']),lambda:r.choice(['-cs=true','--case-sensitive','-ns','--no-skip=1','-ns=0','-ob=name','-f=2','-l=3','--first=2','--last=1','-c','-ltc','-nr','--no-run=0','-h','-v','--version','-s','-d','-nc=1','x','-q','-lr','--exit','-rs=3','-ob=rand','-tc=one -ts=s1','-sc=x','-aa=1','--count','-nt'])])())
        return a
    def en(r): return {}
else:
    src='''#define BOOST_TEST_MODULE m
#include <boost/test/included/unit_test.hpp>
#include <cstdio>
namespace u=boost::unit_test;
BOOST_AUTO_TEST_CASE(one) { %s }
BOOST_AUTO_TEST_CASE(off, *u::disabled()) { %s }
BOOST_AUTO_TEST_SUITE(s)
BOOST_AUTO_TEST_CASE(one) { %s }
BOOST_AUTO_TEST_CASE(two, *u::depends_on("one")) { %s }
BOOST_AUTO_TEST_SUITE(in)
BOOST_AUTO_TEST_CASE(deep, *u::depends_on("w/a")) { %s }
BOOST_AUTO_TEST_CASE(off, *u::disabled()) { %s }
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE(w, *u::disabled())
BOOST_AUTO_TEST_CASE(a) { %s }
BOOST_AUTO_TEST_CASE(b, *u::enabled()) { %s }
BOOST_AUTO_TEST_SUITE_END()
'''
    N=['one','off','s/one','s/two','s/in/deep','s/in/off','w/a','w/b'];src=src%tuple(P%n for n in N);L='Boost::headers';pk='find_package(Boost REQUIRED)'
    def flt(r): return ':'.join(r.choice(N+['s','s/in','*','s/*','*/one','w','on*','*n*','s/one,two','one,off','/','s/in/*','none','*/*','w,s','*e'])for _ in range(r.choice([1,1,2])))
    def args(r):
        a=[]
        for _ in range(r.choice([0,1,1,2])):
            f=flt(r);a+=r.choice([lambda:['--run_test='+f],lambda:['--run_test',f],lambda:['-t',f],lambda:['-t'+f],lambda:['--run='+f],lambda:['--run',f],lambda:['--r='+f],lambda:['--r',f],lambda:['--ru='+f],lambda:['--run_test='+r.choice(['!','+'])+f],lambda:['--run_test=@lab'],lambda:['-t='+f],lambda:['-t',f,'-t',flt(r)],lambda:['--run_test',f,'--run_test='+flt(r)],lambda:['--run-test='+f],lambda:['-run_test='+f],lambda:['/run_test='+f],lambda:[f],lambda:r.choice([['--build_info'],['-i'],['--auto_start_dbg=no'],['-s'],['-s','no'],['--show_progress'],['-p'],['--log_sink='+W+'/sink'],['--log_format=XML'],['-f','XML'],['-o','XML'],['--output_format=JUNIT'],['--random=3'],['--random','7'],['--result_code=no'],['-c','no'],['--detect_memory_leaks=0'],['--detect_fp_exceptions=yes'],['--use_alt_stack=no'],['-b','no'],['--break_exec_path=x'],['--save_pattern=no'],['--list_labels'],['--list_l'],['--list'],['--li=DOT'],['--he'],['--h'],['-h'],['-?'],['--ver'],['--v'],['--help=run_test'],['--usage'],['--help','x'],['--unknown=1'],['--list_content=no'],['--list_labels=no'],['--help=no'],['--version=no'],['-V'],['--wait_for_debugger=no'],['--color_output'],['-x','no'],['-x=yes']]),lambda:r.choice([['--log_level=all'],['--log_level','all'],['--log_l=all'],['--report_l','no'],['-l','all'],['--random'],['--report_level=no'],['--list_content'],['--list_content=HRF'],['--help'],['--','--run_test=one'],['--catch_system_errors=no'],['-r','no'],['--color_output=no'],['--version'],['-x']])])()
        return a
    def en(r): return {'BOOST_TEST_RUN_FILTERS':flt(r)} if r.random()<.2 else {}
open(S+'/t.cpp','w').write(src);open(S+'/CMakeLists.txt','w').write('cmake_minimum_required(VERSION 3.20)\nproject(p CXX)\nset(CMAKE_CXX_STANDARD 17)\nenable_testing()\n%s\nadd_executable(t t.cpp)\ntarget_link_libraries(t %s)\nadd_test(NAME t COMMAND t)\n'%(pk,L))
subprocess.run('cmake -S s -B b -G Ninja && cmake --build b',shell=True,cwd=W,check=True,capture_output=True)
exe=os.path.realpath(B+'/t');cmake=shutil.which('cmake')
def shq(a): 
    return "'"+a.replace("'","'\\''")+"'"
bad=n=0;t0=time.time();seed=seed0;runs=0
while time.time()-t0<limit and bad<8:
    r=random.Random(seed);seed+=1
    ents=[];c_args={};c_env={}
    for _ in range(r.choice([1,1,1,2])):
        a=args(r);e=en(r);cmd=[exe]+a;pe={}
        k=r.random()
        ea=['%s=%s'%x for x in e.items()]
        if k<.4: pe=e
        elif k<.5: cmd=[cmake,'-E','env']+(['--unset=GTEST_FILTER'] if r.random()<.3 else [])+ea+cmd
        elif k<.6: cmd=['env']+(['-u','GTEST_REPEAT'] if r.random()<.3 else [])+ea+cmd
        elif k<.65: cmd=['timeout','20','env']+ea+cmd
        else:
            def dq(x): return '"'+re.sub(r'([\\"$`])',r'\\\1',x)+'"'
            def w(x): return r.choice([shq,dq,(lambda y:re.sub(r'([^\w@%+=:,./-])',r'\\\1',y) or "''")])(x)
            line=' '.join([k_+'='+w(v) for k_,v in e.items()]+[w(exe) if r.random()<.5 else exe]+[w(x) for x in a])
            line=r.choice(['%s','cd / && %s','%s 2>/dev/null','%s > /dev/stdout 2>&1','(%s)','true; %s | cat','if true; then %s; fi','%s || true','! %s','{ %s; }','if %s; then :; fi','time -p %s' if 0 else 'true && ! { %s; }'])%line
            cmd=[r.choice(['sh','bash','/bin/sh']),r.choice(['-c','-c','-ec']),line]
        c_args[id(cmd)]=a;c_env[id(cmd)]=e;ents.append((cmd,pe))
    txt=''
    for i,(c,pe) in enumerate(ents):
        txt+='add_test(x%d %s)\n'%(i,' '.join('[==['+x+']==]' for x in c))
        if pe: txt+='set_tests_properties(x%d PROPERTIES ENVIRONMENT "%s")\n'%(i,';'.join('%s=%s'%x for x in pe.items()))
    if ';' in ''.join(''.join(c) for c,_ in ents) and any(';' in v for _,p in ents for v in p.values()): continue
    open(B+'/CTestTestfile.cmake','w').write(txt)
    really=set();failed=0
    for c,pe in ents:
        z=subprocess.run(c,cwd=B,env={**os.environ,**pe},capture_output=True,stdin=subprocess.DEVNULL,timeout=60);o=z.stdout.decode(errors='replace')
        q=set(re.findall(r'RAN (.*)$',o,re.M));really|=q
        if (z.returncode or c[-2:-1] in(['-c'],['-ec'])) and not q and (z.returncode or subprocess.run([exe]+c_args.get(id(c),[]),cwd=B,env={**os.environ,**pe,**c_env.get(id(c),{})},capture_output=True,stdin=subprocess.DEVNULL).returncode): failed=1  # CTest shows that itself
        if FR=='catch' and '--warn' in c_args.get(id(c),[]) and {'-a','-x'}&set(c_args[id(c)]): failed=1  # the tests have no check, so it stops after the first ones
    x=subprocess.run([TOOL,'record','--build',B,'-o',W+'/r.json'],capture_output=True,text=True);n+=1;runs+=bool(really)
    if x.returncode: print(seed-1,ents,x.stdout+x.stderr);bad+=1;continue
    if 'could not be resolved' in x.stdout: continue
    got={t['name'] for t in json.load(open(W+'/r.json'))['tests'] if t['state']=='runs'}
    if failed and not really-got: continue
    if got!=really: bad+=1;print(seed-1,ents,'\n   recorded only',sorted(got-really),'ran only',sorted(really-got))
    elif really and len(ents)==1 and 'selects no test' in x.stdout: bad+=1;print(seed-1,ents,'NOTE',x.stdout)
print(FR,'lines',n,'with tests',runs,'bad',bad);shutil.rmtree(W)
