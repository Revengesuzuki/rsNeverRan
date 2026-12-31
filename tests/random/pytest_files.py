# SPDX-License-Identifier: GPL-3.0-or-later
# Which files pytest leaves out: random directories with testpaths, norecursedirs, python_files, --ignore and
# collect_ignore. What pytest collects is compared with the record.
#   python3 pytest_files.py path/to/rsneverran SEED COUNT     needs pytest
import json,os,random,shutil,subprocess,sys,tempfile
R=os.path.abspath(sys.argv[1]);T=tempfile.mkdtemp();W=T+'/w';seed=int(sys.argv[2]);N=int(sys.argv[3]);bad=0;st={}
D=['tests','test','lib','lib/tests','build','data','tests/unit','tests/old','src/pkg','dist','x.egg','venvs','tests/a b']
F=['test_a.py','test_b.py','b_test.py','test_a_py2.py','check_c.py','tests.py']
for s in range(seed,seed+N):
    r=random.Random(s);shutil.rmtree(W,1);os.makedirs(W);files=[]
    for d in ['']+r.sample(D,r.randint(1,6)):
        os.makedirs(W+'/'+d,exist_ok=True)
        for f in r.sample(F,r.randint(1,3)): p=(d+'/'+f).lstrip('/');files.append(p);open(W+'/'+p,'w').write('def test_x(): pass\n')
    o=['[pytest]']
    dirs=lambda n:[r.choice(sorted({os.path.dirname(f) for f in files}-{''}) or ['q']) for _ in range(n)]
    q=lambda x:"'%s'"%x if ' ' in x else x
    if r.random()<.5: o.append('testpaths = '+' '.join(q(r.choice([d,d+'/','./'+d,d.split('/')[0]+'*' if ' ' not in d else d])) for d in dirs(r.randint(1,2))))
    if r.random()<.4: o.append('norecursedirs = '+' '.join(q(r.choice([d,os.path.basename(d),os.path.basename(d)[:2]+'*','*/'+os.path.basename(d)])) for d in dirs(r.randint(1,2))))
    if r.random()<.4: o.append('python_files = '+' '.join(q(r.choice(['test_*.py','*.py','check_*.py','tests/*.py','lib/*/test_*.py','tests.py'])) for _ in range(r.randint(1,2))))
    a=[]
    for _ in range(r.choice([0,0,1,2])):
        x=r.choice(files+dirs(2));a.append(r.choice(['--ignore='+x,'--ignore '+q(x),'--ignore-glob='+r.choice(['*_py2.py','tests/*','*/old','*/'+os.path.basename(x)]),'--ignore=./'+x]))
    a=[q(z) if '=' in z else z for z in a]
    if a: o.append('addopts = '+' '.join(a))
    open(W+'/pytest.ini','w').write('\n'.join(o)+'\n')
    cs=[]
    for d in sorted({os.path.dirname(f) for f in files}):
        if r.random()<.25:
            inside=[os.path.relpath(f,d or '.') for f in files if f.startswith(d and d+'/')]
            i=r.choice(inside);pick=r.choice([i,i.split('/')[0]]);v=r.choice(['"%s"'%pick,"os.path.join(H, '%s')"%pick,'f"{H}/%s"'%pick])
            g=r.choice(['*_py2.py','test_b*','*/check_c.py'])
            t='import os\nH=os.path.dirname(__file__)\n'+r.choice(['collect_ignore = [%s]\n'%v,'collect_ignore = []\ncollect_ignore.append(%s)\n'%v,'collect_ignore_glob = ["%s"]\n'%g])
            open(W+'/'+d+'/conftest.py','w').write(t);cs.append((d,t))
    x=subprocess.run([sys.executable,'-m','pytest','-q','-p','no:cacheprovider','--import-mode=importlib','--junitxml='+T+'/r.xml'],cwd=W,capture_output=True,text=True)
    if x.returncode not in (0,): st['rc%d'%x.returncode]=st.get('rc%d'%x.returncode,0)+1;continue
    y=subprocess.run([R,'record','--pytest',T+'/r.xml','--source',W,'--include','build','--include','dist','--rootdir','.','-o',T+'/o.json'],capture_output=True,text=True)
    if y.returncode: bad+=1;print(s,y.stderr);continue
    x=subprocess.run([sys.executable,'-m','pytest','-q','--co','-p','no:cacheprovider','--import-mode=importlib'],cwd=W,capture_output=True,text=True).stdout
    ran={l.split('::')[0] for l in x.splitlines() if '::' in l}
    got={}
    for t in json.load(open(T+'/o.json'))['tests']: got[t['file']]=(t['state'],t['evidence']);st[t['state']]=st.get(t['state'],0)+1
    for f in files:
        # With files in a/ pytest makes a module "a" of the directory and finds nothing in a.py. That one is lost indeed.
        if any(x.startswith(f[:-3]+'/') for x in files): continue
        k=got.get(f,('none',''))
        if (f in ran)!=(k[0]=='runs') or (f not in ran and k[0] not in ('left-out','other-name')) or k[0]=='none':
            bad+=1
            if bad<9: print(s,f,f in ran,k,o,cs)
print('bad',bad,st)
shutil.rmtree(T)
sys.exit(bad>0)
