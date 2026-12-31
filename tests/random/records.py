#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# One to five random records and an allow file, compared with a second implementation of the rules.
#   python3 records.py path/to/rsneverran FIRST_SEED LAST_SEED
import random,os,sys,json,subprocess,shutil,re
TOOL=sys.argv[1];W='/tmp/mg%s'%os.getpid()
def fnv(b):
    h=1469598103934665603
    for c in b:
        if c==13: continue
        h=((h^c)*1099511628211)&(2**64-1)
    return '%016x'%h
ST=['runs','skipped','off','not-in-ctest','not-linked','compiled-out','unclear','not-built','not-compiled']
PY=['runs','skipped','off','replaced','class-not-collected','not-selected','not-read','left-out','other-name']
CA={'skipped':'skipped','off':'switched-off','not-in-ctest':'not-in-ctest','not-linked':'not-linked','compiled-out':'compiled-out','unclear':'unclear','not-built':'target-not-built','replaced':'replaced','class-not-collected':'class-not-collected','not-selected':'not-selected','not-read':'file-not-collected','left-out':'left-out'}
HARD={'no-build-file','commented-out','directory-not-added','target-not-built','not-in-ctest','not-linked','replaced','class-not-collected','not-selected','file-not-collected'}
SOFT={'left-out','skipped','condition-false','other-build-system','compiled-out'}
FW=['GoogleTest']*6+['Catch2','doctest','Boost.Test','unknown framework']
def wild(p,s): return re.fullmatch(''.join('.*' if c=='*' else '.' if c=='?' else re.escape(c) for c in p),s,re.S) is not None
bad=0
for seed in range(int(sys.argv[2]),int(sys.argv[3])):
    r=random.Random(seed);shutil.rmtree(W,ignore_errors=True);S=W+'/s';os.makedirs(S)
    files={};inside={}
    kinds={}
    for i in range(r.randint(1,6)):
        d=r.choice(['','a/','a b/','a/b/','x-y/']);p=d+'f%d_test.%s'%(i,r.choice(['cpp','cc']))
        n=r.randint(1,5);body='#include <gtest/gtest.h>\n'+''.join('TEST(S%d, T%d) {}\n'%(i,k) for k in range(n))
        at=n+3;m=r.randint(0,4);body+='TEST(S%d, Checks) {\n'%i+''.join('  EXPECT_EQ(a%d, "|,::%%")%s\n'%(k,r.choice([';','; EXPECT_TRUE(b);']))for k in range(m))+'}\n'
        for k in range(m): inside[p,at+k]='S%d.Checks'%i
        if r.random()<.2: body=body.replace('\n','\r\n')
        os.makedirs(S+'/'+d,exist_ok=True);open(S+'/'+p,'w',newline='').write(body)
        L=[(k+2,'S%d.T%d'%(i,k)) for k in range(n)]
        if r.random()<.3: L+=[(L[-1][0],'S%d.Same'%i)]
        if r.random()<.1: L+=[(9,'na me %d # x'%i)]
        files[p]=(fnv(body.encode()),L);kinds[p]=r.choice(['none','comment','cond','other','notadded'])
    py=set()
    if r.random()<.4:
        for i in range(r.randint(1,3)):
            p=r.choice(['','a/','py/'])+'test_%d.py'%i;n=r.randint(1,4);body=''.join('def test_%d(): pass\n'%k for k in range(n))
            os.makedirs(S+'/'+os.path.dirname(p),exist_ok=True);open(S+'/'+p,'w').write(body)
            files[p]=(fnv(body.encode()),[(k+1,'test_%d'%k) for k in range(n)]);kinds[p]='none';py.add(p)
    cm='project(p)\n';mk='';na=''
    for p,k in kinds.items():
        if ' ' in p and k!='none': kinds[p]='none'; continue
        if k=='comment': cm+='# add_executable(t %s)\n'%p
        if k=='cond': cm+='if(X)\n add_executable(t %s)\nendif()\n'%p
        if k=='other': mk+='SRC += %s\n'%p
        if k=='notadded': na+='add_executable(u ../%s)\n'%p
    open(S+'/CMakeLists.txt','w').write(cm)
    if mk: open(S+'/Makefile','w').write(mk)
    if na: os.makedirs(S+'/zz');open(S+'/zz/CMakeLists.txt','w').write(na)
    fw={(p,l,k):r.choice(FW) for p,(h,L) in files.items() for k,(l,_) in enumerate(L)}
    recs=[];covers=[];nr=r.randint(1,5);w=[r.random()+.01 for _ in ST]
    if r.random()<.5: w[0]=0
    for j in range(nr):
        T=[]
        for p,(h,L) in sorted(files.items()):
            whole=r.choices(ST,w)[0] if r.random()<.5 else None
            for k,(l,n) in enumerate(L):
                f=fw[p,l,k]
                if f!='unknown framework' and r.random()<.1: f='unknown framework'
                s=whole or r.choices(ST,w)[0]
                if f=='unknown framework': s='unclear'
                if p in py: f='pytest';s=whole if whole in PY else r.choices(PY,w)[0]
                T.append(dict(file=p,line=l,name=n,framework=f,state=s,evidence='e%d'%j))
        recs.append(T)
        C={}
        if inside and r.random()<.6:
            for (p,l) in inside:
                if r.random()<.8: C.setdefault(p,dict(reached=[],missed=[]))[r.choice(['reached','missed','missed'])].append(l)
            covers.append(C)
        json.dump(dict(format=1,**(dict(checks=C) if covers and covers[-1] is C else {}),tool='rsNeverRan x',pytest=bool(py),job=r.choice(['','job%d'%j,'same']),system='',ctest=True,notes=[],skipped=[],cmake=['CMakeLists.txt'],adds=[],targets=[],files={p:h for p,(h,_) in files.items()},tests=T),open(W+'/r%d.json'%j,'w'))
    # expected
    exp={};unk=0;seen=allowed=0;rules=[];txt=''
    allnames=[(p,n) for p,(h,L) in files.items() for _,n in L]
    if r.random()<.6:
        for _ in range(r.randint(0,5)):
            p,n=r.choice(allnames+[('gone.cpp','X.Y')]);
            fp=r.choice([p.replace(' ','?'),p.replace(' ','?'),'*','*.cc',p.split('/')[-1],'*/'+p.split('/')[-1],'f?_test.*'])
            np=r.choice([None,None,n.split(' #')[0],n.split('.')[0]+'.*','*T1','?0.T?','*'])
            txt+=r.choice(['','\n','# c\n','  # c\r\n'])+r.choice(['',' '])+fp+('' if np is None else r.choice([' ','  ','\t'])+np)+r.choice([' # why','  #why','\t# why # not'])+r.choice(['\n','\r\n'])
            rules.append([fp,np or '*',txt.count('\n'),False])
        open(W+'/allow','w',newline='').write(txt)
    strict=r.random()<.3;any_c=False
    for i in range(len(recs[0])):
        c=[T[i] for T in recs]
        known=[t for t in c if t['framework']!='unknown framework']
        if not known: unk+=1;continue
        order=PY if c[0]['file'] in py else ST
        b=min(order.index(t['state']) for t in known)
        st=order[b]
        if st=='other-name': unk+=1;continue
        any_c|=order is PY or b<ST.index('not-built')
        if st=='runs': seen+=1;continue
        hit=False
        for R in rules:
            if wild(R[0],c[0]['file']) and wild(R[1],c[0]['name']): R[3]=hit=True
        if hit: allowed+=1;continue
        cause=CA.get(st) or {'none':'no-build-file','comment':'commented-out','cond':'condition-false','other':'other-build-system','notadded':'directory-not-added'}[kinds[c[0]['file']]]
        exp[(c[0]['file'],c[0]['line'],c[0]['name'])]=cause
    yes={(p,l) for C in covers for p in C for l in C[p]['reached']};all_=yes|{(p,l) for C in covers for p in C for l in C[p]['missed']}
    lost=set();fine=0
    for (p,l) in all_-yes:
        hit=False
        for R in rules:
            if wild(R[0],p) and wild(R[1],inside[p,l]): R[3]=hit=True
        if hit: fine+=1
        else: lost.add((p,l))
    find=lambda c:c in HARD or(strict and c in SOFT)
    code=2 if not seen and not allowed and not any_c else 1 if any(map(find,exp.values())) or (strict and lost) else 2 if 'unclear' in exp.values() else 0
    a=[TOOL,'report','--source',S,'--json',W+'/o.json','--github','--all']+(['--strict'] if strict else [])+(['--allow',W+'/allow'] if txt else [])+[W+'/r%d.json'%j for j in range(nr)]
    x=subprocess.run(a,capture_output=True,text=True)
    try:
        o=json.load(open(W+'/o.json'));got={(e['file'],e['line'],e['name']):e['cause'] for e in o['not_seen']}
        stale=sorted(int(re.search(r'allow:(\d+) matches',n)[1]) for n in o['notes'] if 'matches nothing' in n)
        c=o.get('checks');told=c and ({(e['file'],e['line']) for e in c['not_reached'] if e['test']==inside[e['file'],e['line']]},c['lines'],c['allowed'],len(c['not_reached']),len(c['jobs']))
        A=(told,got,x.returncode,o['seen'],o['allowed'],o['findings'],stale,o['in_source']);E=((lost,len(all_),fine,len(lost),len(covers)) if covers else None,exp,code,seen,allowed,sum(map(find,exp.values())),sorted(R[2] for R in rules if not R[3]),len(recs[0])-unk)
    except Exception as e: A=str(e)+x.stderr;E=0
    if A!=E:
        bad+=1
        if bad<4: print(seed,'\n got',A,'\n exp',E,'\n',txt)
print('bad',bad);shutil.rmtree(W,ignore_errors=True)
