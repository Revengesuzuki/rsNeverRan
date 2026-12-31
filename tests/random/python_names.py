# SPDX-License-Identifier: GPL-3.0-or-later
# Every def and class outside of functions in many Python files, compared with what Python's own ast finds.
#   python3 python_names.py path/to/librsnr.a DIRECTORY...     for example /usr/lib/python3
import ast,sys,subprocess,os,tempfile,warnings
warnings.simplefilter('ignore')
HERE=os.path.dirname(os.path.abspath(__file__))
T=tempfile.mkdtemp();subprocess.run(['g++','-std=c++20','-O2','-I'+HERE+'/../../src',HERE+'/python_names.cpp',sys.argv[1],'-o',T+'/d'],check=True)
fs=[]
for r in sys.argv[2:]:
    for d,_,f in os.walk(r): fs+= [os.path.join(d,x) for x in f if x.endswith('.py')]
want={}
for p in fs:
    try: src=open(p,'rb').read(); t=ast.parse(src)
    except Exception: continue
    if b'coding' in src[:200] and b'utf' not in src[:200].lower(): continue
    o=[]
    def walk(b,ins):
        for s in b:
            if isinstance(s,ast.ClassDef): o.append((s.lineno,1,ins,s.name)); walk(s.body,len(o)-1)
            elif isinstance(s,(ast.FunctionDef,ast.AsyncFunctionDef)): o.append((s.lineno,0,ins,s.name))
            else:
                for k in ('body','handlers','orelse','finalbody','cases'):
                    for x in ([getattr(s,k)] if isinstance(getattr(s,k,None),list) else []):
                        if k in('handlers','cases'):
                            for h in x: walk(h.body,ins)
                        else: walk(x,ins)
    walk(t.body,-1); want[p]=o
r=subprocess.run([T+'/d'],input='\n'.join(want)+'\n',capture_output=True,text=True,errors='replace').stdout
got={}
for l in r.split('\n'):
    if l.startswith('@'): cur=got[l[1:]]=[]
    elif l: a=l.split(' ',3); cur.append((int(a[0]),int(a[1]),int(a[2]),a[3]))
bad=[p for p in want if got.get(p)!=want[p]]
print('files',len(want),'names',sum(map(len,want.values())),'bad',len(bad))
for p in bad[:5]: print(p,next(((a,b) for a,b in zip(got.get(p,[]),want[p]) if a!=b),(len(got.get(p,[])),len(want[p]))))
