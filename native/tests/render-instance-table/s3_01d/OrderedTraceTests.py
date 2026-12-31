"""Independent application of the agreed trace comparison rules, no GPU."""
from pathlib import Path
from copy import deepcopy
import json
import sys

def check(ok, message):
    if not ok:
        raise RuntimeError(message)

def log(**kw):
    print(json.dumps(kw, separators=(',', ':')))

source = Path(sys.argv[1]).read_text(encoding='utf8').splitlines()
ids = {}
for line in source:
    if line.startswith('ID '):
        _,name,*v=line.split()
        ids[name]=tuple(map(int,v))
check(tuple(ids)==tuple('AXCDE'), 'restored input')
life=91
t=ids['A'][1]
check(t!=0, 'table')
# Immutable independent registration history. X does not use the table.
authority={'A':(life,t,0,1,0,1),'C':(life,t,2,1,0,1),'D':(life,t,3,1,0,1),
           'E':(life,t,1,2,0,1),'X':(life,0,2**32-1,0,2**64-1,4)}
check(ids==authority,'published identity including reused slot')
line=next(l for l in source if l.startswith('C03-C05 '))
values=dict(part.split('=',1) for part in line.split()[1:])
check(values['old']=='SAXCDE' and values['restored']==values['old'] and values['dense']=='ADCEX','C03')
# Same-frame reference. Keep the two lists distinct even where equal.
old=[(a,authority[a]) for a in values['old'][1:]]
trial=[(a,ids[a]) for a in values['restored'][1:]]
def submit(shadow):
    return old,shadow==old
check(submit(trial)[0] is old and submit(trial)[1],'old only')
check(submit(trial[::-1])==(old,False),'old survives mismatch')
log(case='C03-C05',sky='S',dense=values['dense'],old=old,shadow=trial,submitted='old')

# C01 independent conventional query. Shadow and octree never enter the pilot.
def query(scene,graph,camera,mask,kind='plain',octree=False):
    target=kind=='plain' and not octree
    rows=[n for n,layer in [('A',1),('C',4),('B',2)] if (mask & layer)==layer]
    return (scene,7,graph,camera,kind,mask,octree),rows,target
for order in [('a','b'),('b','a')]:
    got={cam:query(life,3,cam,1 if cam=='a' else 2)[1] for cam in order}
    check(got=={'a':['A'],'b':['B']},'C01')
    log(case='C01',order=order,result=got)
check(query(life,3,'shadow',3,'shadow')[1:]==(['A','B'],False),'legacy shadow')
check(not query(life,3,'probe',3,'probe')[2] and not query(life,3,'oct',3,octree=True)[2],'legacy branches')
check(len({query(*args)[0] for args in [(91,3,'a',1),(92,3,'a',1),(91,4,'a',1),(91,3,'a',2)]})==4,'query keys')
for mask,want in [(3,[10,20]),(1,[10])]:
    names=query(91,4,'ab',mask)[1]
    upload=[{'A':10,'B':20}[name] for name in names]
    check(upload==want,'C02 X sequence')
    log(case='C02',ids=names,instanceX=upload,unlikeMaterialBatches=[[i] for i in names],ordinaryUBO='unverified')
for name,want in [('LOD-partial-mask-no-node-disabled','A'),('visFlags-and-zero-layer','ACE'),
                  ('outside-special-unbounded-and-tangent','ACE'),('late-parent-move','CE'),
                  ('camera-two','AXC'),('camera-one-again','CE')]:
    line=next(l for l in source if l.startswith(name+' '))
    check('old='+want+' ' in line and 'restored='+want+' ' in line,'C04 '+name)
    log(case='C04',input=name,visible=want)

# Node/queue test uses synthetic keys, not the executor or GPU commands.
# One scene/view definition, two valid consumers and one filtered consumer.
qkey=(91,7,3,'main',None,None,0,False,False,1)
queuekey=(0,None,11)
nodes=[(41,True),(43,False),(47,True)]
cache={};built={};draw=[];calls=0;builds=0
for node,valid in nodes:
    if qkey not in cache:
        calls+=1
        cache[qkey]=submit(trial)[0]
    if queuekey not in built:
        builds+=1
        opaque=[];blend=[];inst=[]
        for name,identity in cache[qkey]:
            if name=='A':
                opaque.extend([(0,0,2,7,name+'00'),(0,1,2,7,name+'01')])
            if name in 'XC':
                blend.append((1,2,4 if name=='X' else 8,6,name+'10'))
            if name in 'DE':
                inst.append((name,10 if name=='D' else 20))
        opaque.sort(key=lambda a:(a[1],a[2],a[3]))
        blend.sort(key=lambda a:(a[0],a[1],-a[2],a[3]))
        built[queuekey]=[a[4] for a in opaque]+[('inst',tuple(inst))]+[a[4] for a in blend]
    if valid:
        draw.extend((node,i,x) for i,x in enumerate(built[queuekey]))
queue=['A00','A01',('inst',(('D',10),('E',20))),'C10','X10']
expected=[old,queue,[(n,i,x) for n in (41,47) for i,x in enumerate(queue)]]
actual=[cache[qkey],built[queuekey],draw]
check((calls,builds)==(1,1) and expected==actual,'three-layer positive')
log(case='C05',query=qkey,queue=queuekey,queryCount=calls,buildCount=builds,actual=actual,
    validConsumers=[41,47],invalidConsumer=43,engineSubmission=False)

def first(a,b):
    for level in range(3):
        for i in range(max(len(a[level]),len(b[level]))):
            x=a[level][i:i+1]
            y=b[level][i:i+1]
            if x!=y:
                return [level,i,x,y]
    return None

check(first(expected,actual) is None,'exact')
def mutate(tag,level,i,edit):
    other=deepcopy(actual)
    edit(other[level])
    hit=first(expected,other)
    check(hit and hit[:2]==[level,i],tag)
    log(negative=tag,expectedFirst=[level,i],actualFirst=hit,submitted='old')
for i in range(3):
    mutate('missing',i,1,lambda a:a.pop(1))
    mutate('duplicate',i,2,lambda a:a.insert(2,a[1]))
    mutate('swap',i,0,lambda a:a.__setitem__(slice(0,2),a[1::-1]))
mutate('stale-B',0,4,lambda a:a.__setitem__(4,('E',(91,t,1,1,0,1))))
mutate('wrong-lifetime',0,0,lambda a:a.__setitem__(0,('A',(92,t,0,1,0,1))))
mutate('same-length-special-replacement',0,1,lambda a:a.__setitem__(1,('X',(91,0,2**32-1,0,2**64-2,4))))
mutate('wrong-pass',1,1,lambda a:a.__setitem__(1,'A02'))
mutate('wrong-instance-X',1,2,lambda a:a.__setitem__(2,('inst',(('D',20),('E',10)))))
mutate('second-consumer-missing',2,5,lambda a:a.__delitem__(slice(5,None)))
mutate('invalid-consumer',2,5,lambda a:a.insert(5,(43,0,'A00')))
mutate('double-submit',2,10,lambda a:a.extend(a[:5]))
log(result='PASS',negativeCount=17,scope='only published ids and geometry from C++; queue, consumption and C01/C02 synthetic')
