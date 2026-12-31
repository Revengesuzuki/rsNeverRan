# SPDX-License-Identifier: GPL-3.0-or-later
# Random settings files, read by pytest itself and by readPytestSettings().
#   python3 pytest_settings.py path/to/librsnr.a SEED COUNT     needs pytest 9 and Python 3.11
import os,pathlib,random,shlex,shutil,subprocess,sys,tempfile
from _pytest.config import findpaths
K=['python_files','python_classes','python_functions','testpaths','norecursedirs','addopts','markers','filterwarnings','minversion']
D=dict(python_files=["test_*.py","*_test.py"],python_classes=["Test"],python_functions=["test"],testpaths=[],norecursedirs=["*.egg",".*","_darcs","build","CVS","dist","node_modules","venv","{arch}"],addopts=[])
W=['a','tests','b c','x#y',"it's",'-m','not slow','--ignore=q','test_*.py','é','a\\b','[x]','k=v','p:q','"d"']
HERE=os.path.dirname(os.path.abspath(__file__))
T=tempfile.mkdtemp();subprocess.run(['g++','-std=c++20','-O2','-I'+HERE+'/../../src',HERE+'/pytest_settings.cpp',sys.argv[1],'-o',T+'/d'],check=True)
r=random.Random(int(sys.argv[2]));bad=n=0
def tq(w):
    if "'" not in w and r.random()<.5: return "'"+w+"'"
    return '"'+w.replace('\\','\\\\').replace('"','\\"')+'"'
def ini(sec):
    o=[]
    if r.random()<.4: o+=['[other]','python_files = no.py','  more','']
    if r.random()<.2: o+=['# c','; d','']
    o.append('['+sec+']'+r.choice(['','  ',' # x']))
    for k in r.sample(K,r.randint(0,6)):
        ws=[shlex.quote(r.choice(W)) for _ in range(r.randint(0,4))]
        if r.random()<.5: o.append(k+r.choice(['=',' = ',' =','= ',': '])+' '.join(ws))
        else: o+= [k+' ='+r.choice(['',' '+' '.join(ws[:1])])]+[r.choice(['  ','\t','    '])+w for w in (ws[1:] if ws else [])]
        if r.random()<.2: o.append(r.choice(['','# note = 1','   # indented','; x']))
    if r.random()<.3: o+=['[zz]','testpaths = zz']
    return r.choice(['\n','\r\n']).join(o)+r.choice(['','\n'])
def toml(sec,native):
    o=[]
    if r.random()<.4: o+=['[project]','name = "x"','python_files = ["no"]','d = """','[tool.pytest.ini_options]x','"""','l = [1, 2, # c ]','  "]"]']
    hdr=r.random()<.8 or not sec
    if hdr and sec: o.append('['+sec+']'+r.choice(['',' # x']))
    for k in r.sample(K[:6],r.randint(0,5)):
        ws=[r.choice(W) for _ in range(r.randint(0,4))]
        pre='' if hdr else sec+'.'
        q=r.choice([k,'"'+k+'"'])
        if not native and r.random()<.4: v=tq(' '.join(shlex.quote(w) for w in ws))
        elif not native and r.random()<.2: v='"""\n'+'\n'.join('  '+w for w in ws if '\\' not in w and '"' not in w and "'" not in w)+'\n"""'
        else: v=r.choice(['[%s]','[\n  %s\n]','[ %s , ]' if ws else '[%s]']).replace('%s',r.choice([', ',',\n # c "x\n  ',','] ).join(tq(w) for w in ws))
        o.append(pre+q+r.choice([' = ','=','  =  '])+v+r.choice(['',' # c']))
    if r.random()<.3: o+=['[tool.other]','testpaths = ["zz"]']
    return '\n'.join(o)+'\n'
cases=[]
for i in range(int(sys.argv[3])):
    d=pathlib.Path(T+'/c%d'%i);d.mkdir(exist_ok=True)
    f=r.choice(['pytest.ini','.pytest.ini','tox.ini','setup.cfg','pyproject.toml','pyproject.toml','pytest.toml'])
    t=ini('tool:pytest' if f=='setup.cfg' else 'pytest') if f.endswith(('ini','cfg')) else toml('pytest',1) if f=='pytest.toml' else toml(*r.choice([('tool.pytest.ini_options',0),('tool.pytest',1)]))
    (d/f).write_bytes(t.encode());cases.append(d/f)
out=subprocess.run([T+'/d']+[str(c) for c in cases],capture_output=True).stdout.decode().split('\3')[:-1]
for c,l in zip(cases,out):
    try: got=findpaths.load_config_dict_from_file(c)
    except Exception as e: continue
    n+=1
    p=l.split('\x01');mine=[x.split('\x02')[:-1] for x in p[1:]];found=p[0]=='1'
    if (got is not None)!=found: bad+=1;print('FOUND',c,got,found) if bad<8 else 0;continue
    if got is None: continue
    for k,m in zip(K[:6],mine):
        v=got.get(k); v=getattr(v,'value',v)
        if v is None: w=D[k]
        elif isinstance(v,list): w=v
        else:
            try: w=shlex.split(v)
            except ValueError: continue
        if w!=m: bad+=1;print(c,k,repr(v)[:200],m) if bad<8 else 0
print('cases',n,'bad',bad)
shutil.rmtree(T)
sys.exit(bad>0)
