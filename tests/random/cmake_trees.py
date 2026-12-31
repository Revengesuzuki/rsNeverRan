#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Random trees of CMake files. CMake itself says which sources are used, once with every option off and
# once on. A source that is used with the options on must not be a finding.
#   python3 cmake_trees.py path/to/rsneverran FIRST_SEED LAST_SEED [odd]     odd: spaces and the like in names
# "listed" lines are no errors: nothing uses the file, but it is only listed.
import random,os,sys,json,subprocess,shutil,re
TOOL=sys.argv[1]; seeds=range(int(sys.argv[2]),int(sys.argv[3])); W='/tmp/cm%s'%os.getpid();ODD='odd' in sys.argv
def fnv(b):
    h=1469598103934665603
    for c in b:
        if c==13: continue
        h=((h^c)*1099511628211)&(2**64-1)
    return '%016x'%h
SRC=b'#include <gtest/gtest.h>\nTEST(A, B) {}\n'
WORDS='alpha beta gamma delta net io core util db parse render audio'.split()
class G:
    def __init__(s,r): s.r=r; s.files={}; s.srcs=set(); s.opts=[]; s.n=0; s.helpers=set()
    def opt(s):
        if not s.opts or s.r.random()<.4: s.opts.append('OPT_%d'%len(s.opts))
        return s.r.choice(s.opts)
    def src(s,d,kind=''):
        s.n+=1; r=s.r
        n='%s_%d%s'%(r.choice(WORDS),s.n,r.choice(['_test','_tests','Test','','']));e=r.choice(['cpp']*5+['cc','cxx','CPP','C'])
        if ODD and r.random()<.3 and kind!='plain': n=r.choice(['a ','é','(x)','b,','$','ü-','~','@','x&'])+n+r.choice(['','(1)',' b','é']); e=r.choice(['cpp']*5+['cc','cxx','CPP','C'])
        p=(d+'/' if d else '')+n+'.'+e; s.srcs.add(p); return n,e
    def ind(s,t,k=1): return ''.join('  '*k+l+'\n' if l else '\n' for l in t.rstrip('\n').split('\n'))
    def cond(s,t):
        r=s.r;o=s.opt(); c=r.choice(['if(%s)','if (%s)','IF(%s)','if(%s AND TRUE)','if(\n  %s)','if(DEFINED CACHE{%s} AND ${%s})' ])
        c=c.replace('%s',o)
        k=r.random()
        if k<.6: return c+'\n'+s.ind(t)+r.choice(['endif()','ENDIF()','endif(%s)'%o])+'\n'
        if k<.8: return 'if(NOT %s)\n  message(STATUS off)\nelse()\n'%o+s.ind(t)+'endif()\n'
        return 'if(NEVER_%s)\nelseif(%s)\n'%(o,o)+s.ind(t)+'endif()\n'
    def target(s): s.n+=1; return 'tgt%d'%s.n
    def use(s,d,names):  # names: list of written words
        r=s.r;t=s.target();k=r.randrange(7); q=[('"%s"'%x.replace('$','\\$') if r.random()<.3 or ODD else x) for x in names]
        pre='${CMAKE_CURRENT_SOURCE_DIR}/' if r.random()<.2 else ''
        q=[(x if x[0]=='"' else pre+x) for x in q]
        if k==0: return 'add_executable(%s %s)\n'%(t,' '.join(q))
        if k==1: return 'add_library(%s STATIC\n%s)\n'%(t,''.join('  %s%s\n'%(x,r.choice(['','  # a note'])) for x in q))
        if k==2: return 'set(SRC_%s\n%s)\nadd_executable(%s ${SRC_%s})\n'%(t,''.join('  %s\n'%x for x in q),t,t)
        if k==3: return 'add_executable(%s dummy.cpp)\ntarget_sources(%s PRIVATE %s)\n'%(t,t,' '.join(q))
        if k==4: return 'list(APPEND L_%s %s)\nadd_library(%s OBJECT ${L_%s})\n'%(t,'\n  '.join(q),t,t)
        if k==5: s.helpers.add('my_test'); return 'my_test(%s SOURCES %s)\n'%(t,' '.join(q))
        s.helpers.add('each_test'); return 'each_test(%s)\n'%' '.join(q)
    def piece(s,d,depth):
        r=s.r;k=r.randrange(17)
        if k<=3: return s.use(d,['%s.%s'%s.src(d) for _ in range(r.randint(1,3))])
        if k==4: return s.cond(s.use(d,['%s.%s'%s.src(d) for _ in range(r.randint(1,2))]))
        if k==5: s.src(d); return ''   # forgotten
        if k==6:
            u=s.use(d,['%s.%s'%s.src(d)]); return r.choice([''.join('# '+l+'\n' for l in u.rstrip('\n').split('\n')),'#[[\n'+u+']]\n','#[==[ '+u+' ]] ]==]\n'])
        if k==7:  # loop over names
            e=r.choice(['cpp','cc']);suf=r.choice(['_test','','_unit_test']);ns=[]
            for _ in range(r.randint(1,3)):
                s.n+=1;n='%s%d'%(r.choice(WORDS),s.n);ns.append(n);s.srcs.add((d+'/' if d else '')+n+suf+'.'+e)
            t=s.target()
            if r.random()<.5: return 'foreach(name %s)\n  add_executable(%s_${name} ${name}%s.%s)\nendforeach()\n'%(' '.join(ns),t,suf,e)
            return 'set(NAMES_%s %s)\nforeach(n IN LISTS NAMES_%s)\n  add_executable(%s_${n} "${n}%s.%s")\nendforeach()\n'%(t,'\n  '.join(ns),t,t,suf,e)
        if k==8:  # glob in a directory of its own
            sub='g%d'%s.n; s.n+=1; D=(d+'/' if d else '')+sub
            for _ in range(r.randint(1,3)): s.src(D+('/deep' if r.random()<.3 else ''))
            t=s.target(); rec=r.choice(['GLOB','GLOB_RECURSE']); pat=' '.join(r.choice(['','${CMAKE_CURRENT_SOURCE_DIR}/'])+sub+'/*.'+x for x in r.sample(['cpp','cc','cxx','CPP','C'],r.randint(1,5)))
            u='file(%s G_%s %s%s)\nif(G_%s)\nadd_executable(%s ${G_%s})\nendif()\n'%(rec,t,r.choice(['','CONFIGURE_DEPENDS ']),pat,t,t,t)
            return s.cond(u) if r.random()<.5 else u
        if k in(9,10,11,12) and depth<3:
            ks=[]
            for _ in range(r.randint(1,2)):
                s.n+=1; sub=r.choice(['%s','%s-x','%s.d','.%s','sub/%s']+(['a %s','%sé','(%s)','%s b','%s,c','é/%s x'] if ODD else []))%('%s%d'%(r.choice(WORDS),s.n)); ks.append(sub if not ODD else '"%s"'%sub); s.dir((d+'/' if d else '')+sub,depth+1)
            m=r.randrange(7)
            if m==0: u=''.join('add_subdirectory(%s)\n'%x for x in ks)
            elif m==1: u='foreach(d %s)\n  add_subdirectory("${d}")\nendforeach()\n'%' '.join(ks)
            elif m==2: u='set(DIRS_%d %s)\nforeach(x ${DIRS_%d})\n  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/${x}")\nendforeach()\n'%(s.n,'\n'.join(ks),s.n)
            elif m==3: u=''.join('add_subdirectory( "%s" "b%d_%d" )\n'%(x.strip('"'),s.n,i) for i,x in enumerate(ks))
            elif m==4: s.helpers.add('add_dirs'); u='add_dirs(%s)\n'%' '.join(ks)
            elif m==5: u=''.join('set(D%d %s)\nadd_subdirectory("${D%d}")\n'%(s.n,x,s.n) for x in ks)
            else: u=''.join('add_subdirectory(%s)\n'%x for x in ks)
            z=r.random()
            if z<.5: return u
            if z<.8: return s.cond(u)
            if z<.9: return ''.join('# '+l+'\n' for l in u.rstrip('\n').split('\n'))
            return ''
        if k==13:
            n='inc%d.cmake'%s.n; s.n+=1; s.files[(d+'/' if d else '')+n]=s.use(d,['%s.%s'%s.src(d)])
            u='include(%s)\n'%r.choice([n,'${CMAKE_CURRENT_LIST_DIR}/'+n]); return s.cond(u) if r.random()<.5 else u
        if k==14: return r.choice(['message(STATUS "a # b \\" ( c")\n','set(X "[[")\n','set(Y a\\;b\\ c)\n','set(Z [=[ add_subdirectory(nowhere) ]=])\n','# set(X y)\n','\n'])
        if k==15:
            n,e=s.src(d,'plain'); s.helpers.add('stem_test'); return 'stem_test(%s %s)\n'%(n,e)
        if k==16:
            n,e=s.src(d+'/x%d'%s.n if d else 'x%d'%s.n); return s.use(d,['x%d/%s.%s'%(s.n-1,n,e)])
        return ''
    def dir(s,d,depth):
        t=''.join(s.piece(d,depth) for _ in range(s.r.randint(1,6)))
        if s.r.random()<.1: t=t.replace('\n','\r\n')
        s.files[(d+'/' if d else '')+'CMakeLists.txt']=t
HELP={'my_test':'function(my_test name)\n  cmake_parse_arguments(A "" "" "SOURCES" ${ARGN})\n  add_executable(${name} ${A_SOURCES})\nendfunction()\n',
'each_test':'macro(each_test)\n  foreach(f ${ARGN})\n    get_filename_component(w "${f}" NAME)\n    string(MAKE_C_IDENTIFIER x_${w} w)\n    add_executable(${w} "${f}")\n  endforeach()\nendmacro()\n',
'stem_test':'function(stem_test name ext)\n  add_executable(s_${name} ${name}.${ext})\nendfunction()\n',
'add_dirs':'function(add_dirs)\n  foreach(d ${ARGN})\n    add_subdirectory("${d}")\n  endforeach()\nendfunction()\n'}
LOG='''macro(add_executable n)
  set(__a ${ARGN})
  foreach(__f ${__a})
    get_filename_component(__p "${__f}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    file(APPEND "${CMAKE_BINARY_DIR}/used" "${__p}\\n")
  endforeach()
endmacro()
macro(add_library n)
  add_executable(${n} ${ARGN})
endmacro()
macro(target_sources n)
  add_executable(${n} ${ARGN})
endmacro()
'''
def cfg(S,B,on,opts):
    shutil.rmtree(B,ignore_errors=True)
    r=subprocess.run(['cmake','-G','Unix Makefiles','-DCMAKE_PROJECT_INCLUDE='+W+'/log.cmake','-S',S,'-B',B]+['-D%s=%s'%(o,on) for o in opts],capture_output=True,text=True)
    if r.returncode: return None,r.stderr
    used=set(open(B+'/used').read().split('\n')) if os.path.exists(B+'/used') else set()
    m=open(B+'/CMakeFiles/Makefile.cmake').read(); m=m[m.index('CMAKE_MAKEFILE_DEPENDS'):]; m=m[:m.index(')\n')]
    read=[x[len(S)+1:] for x in re.findall('"(.*)"',m) if x.startswith(S+'/')]
    return {u[len(S)+1:] for u in used if u.startswith(S+'/')},read
stat={};bad=0;skip=0
for seed in seeds:
    r=random.Random(seed);g=G(r);g.dir('',0)
    S,B=W+'/s',W+'/b';shutil.rmtree(W,ignore_errors=True);os.makedirs(S)
    open(W+'/log.cmake','w').write(LOG)
    h=''.join(HELP[x] for x in sorted(g.helpers)); own=r.random()<.5
    head='cmake_minimum_required(VERSION 3.20)\nproject(p NONE)\n'+''.join('option(%s "" OFF)\n'%o for o in g.opts)
    if own and h: g.files['cmake/helpers.cmake']=h; head+='include(cmake/helpers.cmake)\n'
    else: head+=h
    g.files['CMakeLists.txt']=head+g.files['CMakeLists.txt']
    for p,t in g.files.items(): os.makedirs(os.path.dirname(S+'/'+p),exist_ok=True);open(S+'/'+p,'w',newline='').write(t)
    for p in g.srcs: os.makedirs(os.path.dirname(S+'/'+p),exist_ok=True);open(S+'/'+p,'wb').write(SRC)
    off,read=cfg(S,B,'OFF',g.opts)
    if off is None: skip+=1; print(seed,'cmake:',read[:200]) if skip<4 else 0; continue
    on,_=cfg(S,B,'ON',g.opts)
    if on is None: skip+=1; continue
    rec={'format':1,'tool':'rsNeverRan x','job':'j','system':'x','ctest':True,'targets':[],'cmake':read,'adds':[],'notes':[],'skipped':[],'files':{p:fnv(SRC) for p in g.srcs},
      'tests':[{'file':p,'line':2,'name':'A.B','framework':'GoogleTest','state':'runs' if p in off else 'not-compiled','evidence':''} for p in sorted(g.srcs)]}
    json.dump(rec,open(W+'/r.json','w'))
    x=subprocess.run([TOOL,'report','--source',S,'--json',W+'/o.json',W+'/r.json'],capture_output=True,text=True)
    if x.returncode not in(0,1,2) : print(seed,'CRASH',x.returncode,x.stderr);bad+=1;continue
    try:o={e['file']:e for e in json.load(open(W+'/o.json'))['not_seen']}
    except Exception as e: print(seed,'no json',x.stdout,x.stderr);bad+=1;continue
    for p in sorted(g.srcs-off):
        c=o[p]['cause'];t='on' if p in on else 'never';stat[t,c]=stat.get((t,c),0)+1
        if t=='on' and o[p]['finding']: bad+=1;print(seed,'FALSE ALARM',p,c,o[p]['evidence'])
        if t=='never' and not o[p]['finding'] and not any('add_subdirectory(${' in z or 'add_subdirectory("${' in z for z in g.files.values()): print(seed,'listed',p,c,o[p]['evidence'])
print(stat,'bad',bad,'skipped',skip);shutil.rmtree(W,ignore_errors=True)
