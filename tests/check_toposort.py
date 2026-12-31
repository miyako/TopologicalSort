import json, random, subprocess, struct, array, sys, time, os
import tempfile
D=tempfile.mkdtemp()+os.sep
EXE=os.path.abspath(sys.argv[1])
def run(exe,*a):
    return subprocess.run([EXE,*a],capture_output=True,text=True)
def has_cycle(n,edges):
    ind=[0]*n; adj=[[] for _ in range(n)]
    for u,v in edges: adj[u].append(v); ind[v]+=1
    q=[i for i in range(n) if not ind[i]]
    for u in q:
        for v in adj[u]:
            ind[v]-=1
            if not ind[v]: q.append(v)
    return len(q)!=n
def check(exe,n,edges,threads):
    open(D+'in','wb').write(array.array('i',[x for e in edges for x in e]).tobytes())
    r=run(exe,'sort','--format','int32','--input',D+'in','--output',D+'out','--nodes',str(n),'--levels',D+'lv','--threads',str(threads))
    assert r.returncode==0 and not r.stderr, r.stderr
    o=array.array('i'); o.frombytes(open(D+'out','rb').read())
    if json.loads(r.stdout)['acyclic']:
        assert not has_cycle(n,edges) and sorted(o)==list(range(n))
        pos={v:i for i,v in enumerate(o)}; assert all(pos[u]<pos[v] for u,v in edges)
        l=array.array('i'); l.frombytes(open(D+'lv','rb').read()); assert (n==0) or (l[0]==0 and l[-1]==n)
        lev={o[i]:k for k in range(len(l)-1) for i in range(l[k],l[k+1])}
        assert all(lev[u]<lev[v] for u,v in edges)
    else:
        assert has_cycle(n,edges); s=set(edges)
        assert all((o[i],o[(i+1)%len(o)]) in s for i in range(len(o))) and len(set(o))==len(o)
    return o.tobytes()
random.seed(1)
for t in range(600):
    n=random.randint(1,40); perm=list(range(n)); random.shuffle(perm)
    edges=[]
    for _ in range(random.randint(0,80)):
        a,b=random.randrange(n),random.randrange(n)
        if t%3 and a!=b: a,b=min(a,b),max(a,b); edges.append((perm[a],perm[b]))
        elif not t%3: edges.append((a,b))
    check('asan' if t<300 else 'toposort',n,edges,1+t%4)
check('asan',0,[],1); check('asan',5,[],4)
# wide levels, above the parallel threshold
n=30000; edges=[(random.randrange(10000),10000+random.randrange(10000)) for _ in range(100000)]+[(10000+random.randrange(10000),20000+random.randrange(10000)) for _ in range(100000)]
ref=check('toposort',n,edges,1)
for exe,th in [('toposort',4),('tsan',4),('tsan',8),('asan',3)]: assert check(exe,n,edges,th)==ref,(exe,th)
# JSON path
def js(text,exe='asan'):
    open(D+'in.json','w',encoding='utf-8').write(text)
    r=run(exe,'sort','--format','json','--input',D+'in.json','--output',D+'o.json')
    return r, (json.load(open(D+'o.json')) if r.returncode==0 else None)
r,o=js('\ufeff{"nodes":["lonely"],"edges":[["a","b/\\"é"],{"to":"c","from":"b/\\"é"},[1,"a"]]}')
assert o=={"order":["lonely",1,"a",'b/"é',"c"],"levels":[0,2,3,4,5]},o
r,o=js('{"edges":[["a","b"],["b","c"],["c","a"],["c","d"]]}'); assert json.loads(r.stdout)['acyclic'] is False and o['order'] in (["a","b","c"],["b","c","a"],["c","a","b"]),o
r,o=js('{"edges":[]}'); assert o=={"order":[],"levels":[0]},o
r,o=js('{"edges":[['+'],['.join(f'{i},{i+1}' for i in range(5000))+']]}'); assert o['order']==list(range(5001))
for bad in ['','[]','{"edges":[[1]]}','{"edges":[[1.5,2]]}','{"edges":[[1,null]]}','{"edges":[{"from":1}]}','{"edges":[[1,2]]}x','{"edges":[["a','{"edges":[["a\\']:
    r,_=js(bad); assert r.returncode==2 and json.loads(r.stderr)['error']['code']=='invalid_input',(bad,r.stderr)
assert run('asan','sort').returncode==2 and run('asan','--version').returncode==0
print('ALL PASS')
