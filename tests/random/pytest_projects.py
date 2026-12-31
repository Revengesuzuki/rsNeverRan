# SPDX-License-Identifier: GPL-3.0-or-later
# Random Python projects are run by pytest, and each test writes down that it ran. The record must say the same.
#   python3 pytest_projects.py path/to/rsneverran SEED COUNT     needs pytest
import ast,json,os,random,shutil,subprocess,sys,tempfile
P=os.path.abspath(sys.argv[1]);seed=int(sys.argv[2]);count=int(sys.argv[3])
T=tempfile.mkdtemp();bad=0;tests=0;states={};branches=0;both=0
HEAD="import os,sys,unittest,pytest\ndef _ran(n):\n    with open(os.environ['LOG'],'a') as f: f.write(os.path.abspath(__file__)+':'+str(n)+'\\n')\n"
NAMES=['test_a','test_b','test_c','testd','test_é','check_e','test']
CLASSES=['TestA','TestB','FooTests','Base','Test','Mixin']
class File:
    def __init__(s,r,path,others,marks): s.r=r;s.path=path;s.l=HEAD.split('\n')[:-1];s.others=others;s.classes=[];s.defs=[];s.marks=marks;s.functions=[];s.imported=False
    def add(s,x): s.l.append(x)
    def noise(s,i):
        r=s.r
        if r.random()<.15: s.add(i+r.choice(['# def test_comment(): pass','x = """\ndef test_string(): pass\n"""','y = (1,\n  2)','z = "a" \\\n  "b"','']))
        s.l='\n'.join(s.l).split('\n')
    def function(s,i,inclass,ut):
        r=s.r;n=r.choice(NAMES);s.noise(i)
        params=''
        if not ut and r.random()<.12: s.add(i+"@pytest.mark.parametrize('p', ['a.b', 'x::y', '[1]'])");params='p'
        if r.random()<.12: s.add(i+'@pytest.mark.'+r.choice(s.marks))
        if r.random()<.05: s.add(i+"@pytest.mark.skip(reason='no <time> & \"money\"')")
        elif r.random()<.05: s.add(i+"@pytest.mark.xfail(reason='maybe'"+r.choice([', run=False',''])+')')
        elif not ut and r.random()<.04: s.add(i+'@pytest.fixture')
        static=inclass and not ut and r.random()<.08
        if static: s.add(i+'@staticmethod')
        args=', '.join((['self'] if inclass and not static else [])+([params] if params else []))
        s.add(f'{i}def {n}({args}):');line=len(s.l);s.defs.append((line,n))
        skip=r.random()<.12
        if skip: s.add(i+f'    if True: pytest.skip("reason {line}")')
        s.add(i+f'    _ran({line})')
        if r.random()<.1: s.add(i+'    def test_inner(): pass')
        if r.random()<.05: s.add(i+'    assert 0')
        return n
    def cls(s,i,depth):
        r=s.r;n=r.choice(CLASSES);base='';ut=False;s.noise(i)
        q=r.random()
        if q<.2: base='unittest.TestCase';ut=True
        elif q<.5 and s.classes and depth==0: base,ut=r.choice(s.classes)
        elif q<.65 and s.others and depth==0:
            o=r.choice(s.others)
            if o.classes:
                base,ut=r.choice(o.classes);m=o.path.split('/')[-1][:-3]
                if any(m==x[0] for x in s.classes): m=None
                w=r.randrange(3);b=base
                if w==0: s.add(f'from {m} import {b}')
                elif w==1: s.add(f'from {m} import {b} as Base{len(s.l)}');base=f'Base{len(s.l)}'
                else: s.add(f'import {m} as mod{len(s.l)}');base=f'mod{len(s.l)}.{b}'
                if w==0: s.classes.append((b,ut));
        if base==n and r.random()<.7: base='';ut=False
        nested=depth==0 and r.random()<.08;j=i
        if nested: s.add(i+'if '+r.choice(['True','False','sys.platform == "win32"'])+':');i+='    '
        s.add(f'{i}class {n}({base}):' if base else f'{i}class {n}:')
        s.add(i+'    x = 1')
        if not ut and r.random()<.1: s.add(i+'    def __init__(self): pass')
        if r.random()<.05: s.add(i+'    __test__ = False')
        if r.random()<.05: s.add(i+'    pytestmark = pytest.mark.'+r.choice(s.marks))
        for _ in range(r.randrange(4)): s.function(i+'    ',True,ut)
        if depth<2 and r.random()<.15: s.cls(i+'    ',depth+1)
        if depth==0 and not nested:
            s.classes=[c for c in s.classes if c[0]!=n]+[(n,ut)]
            if r.random()<.06: s.add(f'del {n}');s.classes=[c for c in s.classes if c[0]!=n]
    def make(s):
        r=s.r
        if r.random()<.04: s.add("pytest.skip('whole file', allow_module_level=True)")
        if r.random()<.02: s.add('import no_such_module')
        if r.random()<.04: s.add('__test__ = False')
        if s.others and r.random()<.12:
            o=r.choice(s.others);m=o.path.split('/')[-1][:-3]
            s.add(f'from {m} import *')
        for _ in range(r.randrange(1,6)):
            if r.random()<.5: s.function('',False,False)
            elif r.random()<.15:
                s.add('if sys.platform == "win32":');s.function('    ',False,False);s.add('else:');s.function('    ',False,False)
            else: s.cls('',0)
        return '\n'.join(s.l)+'\n'
for k in range(count):
    r=random.Random(seed+k);d=f'{T}/p';shutil.rmtree(d,ignore_errors=True);os.makedirs(d)
    top=r.choice(['','','py/','a.b/']);os.makedirs(d+'/'+top,exist_ok=True)
    marks=['slow','net'];opt=[];dirs=['tests/','tests/unit/','src/','docs/x/','build/','tests/data/','']
    s={}
    if r.random()<.3: s['python_files']=r.choice(['test_*.py *_test.py','*.py','[a-t]*_test.py check_*.py','tests/*.py'])
    if r.random()<.2: s['python_classes']=r.choice(['Test* *Tests','Foo','*'])
    if r.random()<.2: s['python_functions']=r.choice(['test_*','check_* test','*_a'])
    if r.random()<.3: s['testpaths']=r.choice(['tests','tests/unit src','./tests/','*s'])
    if r.random()<.15: s['norecursedirs']=r.choice(['data','docs build','x .*'])
    add=[]
    if r.random()<.2: add+=['-m',"not slow"]
    if r.random()<.1: add+=['--ignore=tests/data']
    if add: s['addopts']=' '.join(f"'{x}'" if ' ' in x else x for x in add)
    s['markers']=None
    kind=r.choice(['pytest.ini','.pytest.ini','tox.ini','setup.cfg','pyproject.toml','pyproject.toml'])
    if kind.endswith('.toml'):
        t='[project]\nname = "x" # y\n[tool.pytest.ini_options]\n'
        for a,b in s.items():
            if b is None: t+='markers = [\n  "slow: a", # c\n  \'net\',\n]\n'
            elif a!='addopts' and r.random()<.5: t+=f'{a} = [ '+', '.join(json.dumps(x) for x in b.split())+' ]\n'
            else: t+=f'{a} = {json.dumps(b)}\n'
    else:
        t='[other]\ntestpaths = nothing\n'+('[tool:pytest]\n' if kind=='setup.cfg' else '[pytest]\n')
        for a,b in s.items(): t+='markers =\n  slow: a\n  # c\n  net\n' if b is None else f'{a} = {b}\n' if r.random()<.6 or a=='addopts' else a+' =\n'+''.join('    '+x+'\n' for x in b.split())
    open(d+'/'+top+kind,'w').write(t)
    files=[];used=set()
    for n in range(r.randrange(2,8)):
        where=r.choice(dirs);b=r.choice(['test_%d','%d_test','check_%d','base_%d','test_%d'])%n
        if b[0].isdigit(): b='m'+b
        os.makedirs(d+'/'+top+where,exist_ok=True)
        f=File(r,top+where+b+'.py',list(files),marks);src=f.make();open(d+'/'+f.path,'w').write(src);files.append(f)
    if r.random()<.1: open(d+'/'+top+'conftest.py','w').write('collect_ignore = ["%s"]\n'%files[0].path[len(top):])
    log=d+'.log';open(log,'w').close();xml=d+'.xml'
    if os.path.exists(xml): os.remove(xml)
    args=[]
    if r.random()<.15: args+=['-k',r.choice(['test_a','not TestA','unit'])]
    if r.random()<.1: args+=['-m','slow']
    if r.random()<.15:
        x=r.choice(files).path[len(top):];args+=[x]
    if r.random()<.3: args+=['-o','junit_family='+r.choice(['xunit1','legacy'])]
    env=dict(os.environ,LOG=log,PYTHONDONTWRITEBYTECODE='1',PYTHONPATH=':'.join(sorted({d+'/'+os.path.dirname(f.path) for f in files})))
    q=subprocess.run([sys.executable,'-m','pytest','-q','-p','no:cacheprovider','--continue-on-collection-errors','--import-mode='+r.choice(['prepend','importlib']),'--junitxml='+xml]+args,cwd=d+'/'+top,env=env,capture_output=True,text=True)
    if q.returncode not in (0,1,5): print('seed',seed+k,'pytest',q.returncode,q.stdout[-600:],q.stderr[-600:]);continue
    ran={}
    for l in open(log,encoding='utf-8'):
        a,b=l.rstrip().rsplit(':',1);ran[(os.path.relpath(a,os.path.realpath(d)),int(b))]=1
    p=subprocess.run([P,'record','--source',d,'--pytest',xml,'-o',d+'.json'],capture_output=True,text=True)
    if p.returncode:
        if ' has no test in it' in p.stderr or (not ran and ('none of the' in p.stderr or 'and ran no test' in p.stderr)): continue
        print('seed',seed+k,p.stderr);bad+=1;continue
    j=json.load(open(d+'.json'));got={(t['file'],t['line']):t for t in j['tests']};tests+=len(got)
    for t in got.values(): states[t['state']]=states.get(t['state'],0)+1
    wrong=[('ran, but '+(got[x]['state']+': '+got[x]['evidence'] if x in got else 'not listed'),x) for x in ran if got.get(x,{}).get('state')!='runs']
    wrong+=[('did not run',x) for x,t in got.items() if t['state']=='runs' and x not in ran]
    # In if and else, or in an if and an import, the same name stands for two tests, and the result does not say which one ran.
    def name(x): return open(d+'/'+x[0],encoding='utf-8').read().split('\n')[x[1]-1].split('def ')[1].split('(')[0]
    def branch(x): return any(isinstance(n,ast.If) and n.col_offset==0 and n.lineno<x[1]<=n.end_lineno for n in ast.parse(open(d+'/'+x[0],encoding='utf-8').read()).body)
    either=[w for w in wrong if w[0]=='did not run' and (branch(w[1]) or any(x!=w[1] and name(x)==name(w[1]) and branch(x) for x in got))]
    branches+=len(either);wrong=[w for w in wrong if w not in either]
    if wrong: bad+=1;print('seed',seed+k,wrong[:4],p.stdout[-300:])
    # A second job with other tests. Whatever ran in one of the two is seen.
    recs=[d+'.json'];log2=d+'2.log';open(log2,'w').close();xml2=d+'2.xml'
    if os.path.exists(xml2): os.remove(xml2)
    subprocess.run([sys.executable,'-m','pytest','-q','-p','no:cacheprovider','--continue-on-collection-errors','--junitxml='+xml2,r.choice([f.path for f in files])[len(top):]],cwd=d+'/'+top,env=dict(env,LOG=log2),capture_output=True)
    if os.path.exists(xml2) and '<testcase' in open(xml2).read() and subprocess.run([P,'record','--source',d,'--pytest',xml2,'-o',d+'2.json'],capture_output=True).returncode==0:
        recs.append(d+'2.json')
        for l in open(log2,encoding='utf-8'): a,b=l.rstrip().rsplit(':',1);ran[(os.path.relpath(a,os.path.realpath(d)),int(b))]=1
    out=d+'report.json'
    if os.path.exists(out): os.remove(out)
    rep=subprocess.run([P,'report','--source',d,'--all','--github','--json',out]+r.sample(recs,len(recs)),capture_output=True,text=True)
    if rep.returncode not in (0,1) and any(t['state']!='other-name' for t in got.values()): bad+=1;print('seed',seed+k,'report',rep.returncode,rep.stdout[-400:],rep.stderr);continue
    if not os.path.exists(out): continue
    both+=len(recs)>1;lost={(t['file'],t['line']) for t in json.load(open(out))['not_seen']}
    if lost&set(ran): bad+=1;print('seed',seed+k,'reported, but ran',sorted(lost&set(ran))[:3])
print('projects',count,'with two jobs',both,'tests',tests,states,'in branches',branches,'bad',bad)
if bad==0: shutil.rmtree(T)
else: print(T)
sys.exit(bad>0)
