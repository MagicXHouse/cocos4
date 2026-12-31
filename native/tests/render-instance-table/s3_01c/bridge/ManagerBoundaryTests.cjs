'use strict';
// Independent teardown oracle. Snapshots use the retained original lists and
// own descriptors. They never call the getter or proxy being investigated.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const cases=[
 'late-method','late-tail','late-reenter','self-late','late-base','u-late-base',
 'action-late-method','action-late-tail','lookup-throw','proto-get','list-get',
 'list-clone','list-proxy','tail-proxy','wrong-tail','slot-throw','after-tail',
 'closed-get','closed-nonempty','closed-cursor','closed-handle','closed-array',
 'closed-return','closed-explicit','closed-reenter','closing-reenter',
 'closed-warn-reenter','action-late-reenter',
 'tail-hole','wrong-target','readonly-handle','readonly-tail','readonly-slot',
 'locked-truncate','partial-throw','explicit','explicit-throw','throw-after-commit',
 'normal-end','normal-U','normal-repeat','normal-reenter-other'
];
const noHook=new Set(['list-clone','wrong-tail','closed-nonempty','closed-cursor','closed-array',
 'closed-handle','closed-return','closing-reenter','tail-hole','wrong-target',
 'readonly-handle','readonly-tail','readonly-slot','locked-truncate','partial-throw']);
function trial(x,name){
    const {Pool,Model,Component,node,manager:g,call,root,setPhase}=x;
    const list=g._pools;
    const gone=[],history=[],owners=[],events=x.events;
    let unknowns=0,other=false,hit=false,throwTag=null,count=0,ready=false;
    let P,U,V,exposed,seenList=list;
    const active=()=>x.summary().active;
    const own=(o,k)=>Object.getOwnPropertyDescriptor(o,k);
    const label=o=>o===P?'P':o===U?'U':o===V?'V':o===exposed?'proxy':'?';
    function order(){
        return Array.from({length:seenList.length},(_,i)=>{
            const d=own(seenList,i);
            return !d?'-':'value' in d?label(d.value):'get';
        }).join(',');
    }
    const handle=p=>{const d=own(p,'_poolHandle');return d&&'value' in d?d.value:'accessor'};
    function snapshot(stage){
        history.push({stage,order:order(),handles:[P,U,V].map(handle),
            retired:gone.slice(),length:P._freePool.length,cursor:P._nextAvail,attached:owners[1]._model?._attached===x.s});
    }
    function alien(kind,...args){
        unknowns++;
        call('unknown',kind,...args,order(),P._nextAvail,P._freePool.length,gone.length);
    }
    const get=(o,k,fn)=>Object.defineProperty(o,k,{configurable:true,get:fn});
    const bad=(o,k,kind)=>get(o,k,function(){const receiver=o===parent?(target==='u-late-base'?U:P):o===Object.getPrototypeOf(g)?g:o;
        assert.equal(this,receiver);assert(!arguments.length);alien(kind);throw x.error});
    const parent=Object.getPrototypeOf(Pool.prototype);
    const remove=g.removeContainer;
    const target=name.startsWith('action-')?name.slice(7):name;
    const late=()=>{
        if(target==='late-method')bad(g,'removeContainer','remove-lookup');
        if(target==='late-base'||target==='u-late-base')bad(parent,'destroy','base-lookup');
        if(target==='late-tail')Object.defineProperty(V,'_poolHandle',{set(i){
            assert.equal(this,V);assert.equal(i,0);assert.equal(arguments.length,1);alien('tail-write',i);throw x.error;
        }});
        if(target==='late-reenter'||target==='closed-reenter'){
            g.removeContainer=function(obj){
                assert.equal(this,g);assert.equal(arguments.length,1);assert.equal(obj,P);
                alien('reenter');owners[1].onDisable();return remove.call(this,obj);
            };
        }
        if(target==='self-late')bad(P,'_poolHandle','self-read');
        if(target==='normal-reenter-other') {
            assert.equal(U.destroy(),undefined);call('nested-U',order());
        }
    };
    function destroy(m) {
        assert.equal(m._attached,null);
        gone.push('P'+m.id);
        if(!ready)return;
        if(name==='partial-throw'&&m.id===3)throw x.error;
        if(name==='closing-reenter'&&m.id===2){
            assert(!other);other=true;
            const newModel=root.createModel(Model);
            call('during-retirement',newModel.id);
        }
        if(m.id===10)late();
    }
    setPhase('three');
    x.setCtor(m=>x.label(m,m.id));x.setDestroy(destroy);
    for(let i=0;i<3;++i){
        const m=root.createModel(Model);m.node=node;m.transform=node;
        const o=new Component(node,m);o.onLoad();o.onEnable();owners.push(o);
    }
    P=root._modelPools.get(Model);
    owners[0].onDestroy();gone.length=0;
    U=new Pool(()=>++count,2,function(i){
        assert.equal(arguments.length,1);assert.equal(this,undefined);gone.push('U'+i);
        if(i===2&&target==='u-late-base')late();
    });
    V=new Pool(()=>++count,2);
    assert.equal(order(),'P,U,V');
    assert.deepEqual([P,U,V].map(handle),[0,1,2]);
    assert.equal(P._nextAvail,7);
    assert.equal(P._freePool.length,10);
    if(x.version!=='old')assert(active());
    snapshot('begin');
    const closed=name.startsWith('closed-')||name==='normal-repeat';
    if(closed){
        setPhase('first-close');
        assert.equal(P.destroy(),undefined);assert.equal(order(),'V,U');assert.equal(handle(P),-1);
        assert.deepEqual(gone,['P1','P2','P3','P4','P5','P6','P7','P10']);
        if(x.version!=='old')assert(active());
        snapshot('already-closed');
    }
    if(name==='closed-get'||name==='lookup-throw')bad(g,'removeContainer','lookup');
    if(name==='proto-get')bad(Object.getPrototypeOf(g),'removeContainer','proto');
    if(name==='list-get')bad(g,'_pools','list');
    if(name==='list-clone')g._pools=seenList=list.slice();
    if(name==='list-proxy')g._pools=new Proxy(list,{
        get(t,k,r){alien('list-read',String(k));return Reflect.get(t,k,r)},
        set(t,k,v){alien('list-set',String(k),typeof v==='number'?v:label(v));return Reflect.set(t,k,v)}
    });
    if(name==='tail-proxy')list[2]=exposed=new Proxy(V,{
        set(t,k,v){alien('proxy-write',k,v);return Reflect.set(t,k,v)},
        get(t,k){alien('proxy-read',k);return Reflect.get(t,k)}
    });
    if(name==='wrong-tail')list[2]=U;
    if(name==='wrong-target')list[0]=V;
    if(name==='tail-hole')delete list[2];
    if(name==='slot-throw')bad(list,2,'tail-read');
    if(name==='after-tail')Object.defineProperty(list,0,{get(){alien('slot-read');return P},
        set(v){assert.equal(this,list);assert.equal(v,V);assert.equal(handle(V),0);alien('slot-set',handle(V));throw x.error}});
    if(name==='readonly-handle')Object.defineProperty(P,'_poolHandle',{writable:false});
    if(name==='readonly-tail')Object.defineProperty(V,'_poolHandle',{writable:false});
    if(name==='readonly-slot')Object.defineProperty(list,0,{writable:false});
    if(name==='locked-truncate')Object.defineProperty(list,2,{configurable:false});
    if(name==='closed-nonempty')P._freePool.push(null);
    if(name==='closed-cursor')P._nextAvail=0;
    if(name==='closed-handle')P._poolHandle=0;
    if(name==='closed-array')P._freePool=[];
    if(name==='closed-reenter')late();
    if(name==='throw-after-commit')g.removeContainer=function(obj){
        assert.equal(this,g);assert.equal(obj,P);assert.equal(arguments.length,1);
        alien('method');remove.call(this,obj);snapshot('committed');throw x.error;
    };
    const explicit=function(m){
        assert.equal(this,undefined);assert.equal(arguments.length,1);assert(m instanceof Model);
        gone.push('E'+m.id);alien('explicit',m.id);
        if(name==='explicit-throw')throw x.error;
    };
    const dispatch=()=>{
        hit=true;
        let result;
        if(name==='closed-return')result=owners[1].onDestroy();
        else if(name==='u-late-base'||name==='normal-U')result=U.destroy();
        else if(name.includes('explicit')||name==='closed-warn-reenter')result=P.destroy(explicit);
        else result=P.destroy();
        assert.equal(result,undefined);call('void-return');
    };
    const action=name.startsWith('action-');
    ready=true;
    setPhase('test');
    x.listen(k=>{
        if(k==='warn'&&name==='closed-warn-reenter'){
            alien('warn-reentry');owners[1].onDisable();
        }
        if(k==='mesh-init'&&action&&!hit)dispatch();
    });
    try{
        if(action)owners[1].mesh=x.meshValue;else dispatch();
    }catch(e){
        if(e===x.error)throwTag='same';
        else {assert.equal(e.name,'TypeError');throwTag='TypeError'}
        call('caught',throwTag);
    }
    assert(hit);snapshot('done');
    if(['readonly-slot','readonly-handle','readonly-tail','tail-hole','closed-cursor','locked-truncate'].includes(name))
        assert.equal(throwTag,'TypeError');
    if(name==='partial-throw'){
        assert.deepEqual(gone,['P1','P2','P3']);assert.equal(order(),'P,U,V');
        assert.equal(P._nextAvail,7);
    }
    if(name==='after-tail'||name==='readonly-slot')assert.equal(handle(V),0);
    if(name==='locked-truncate')assert.equal(order(),'V,U,V');
    if(name==='throw-after-commit')assert.equal(order(),'V,U');
    return {...x.summary(),history,unknowns,throwTag,action,audit:x.removals.map(o=>[o.kind,label(o.p)])};
}
let failures=0;
for(const name of cases){
    const a={name,mode};
    try{
        for(const v of ['old','r7','r8','r9','r10'])a[v]=run(v,name,null,x=>trial(x,name));
        const z=a.r10;
        for(const v of ['r7','r8','r9','r10']){
            assert.equal(difference(a.old,a[v]),null);
            assert.deepEqual(a[v].history,a.old.history);assert.deepEqual(a[v].audit,a.old.audit);
            assert.equal(a[v].throwTag,a.old.throwTag);
        }
        const unknown=z.events.findIndex(e=>e.key==='business'&&['unknown','warn'].includes(e.args[0]));
        const stop=z.events.findIndex(e=>e.key==='stop'),cancel=z.events.findIndex(e=>e.key==='cancel');
        a.order={unknown,stop,cancel,first:z.events[unknown]};
        assert(!z.live);assert.deepEqual(z.extra,[]);
        assert.equal(z.issue.length,z.finish.length);assert.equal(z.cancels+z.accepted.length,z.issue.length);
        if(name.startsWith('normal-')){
            assert(z.active);assert.deepEqual(z.accepted,[0,0,0,4]);
        }else{
            assert(!z.active&&stop>=0,'unsafe path active');
            if(!noHook.has(name))assert(unknown>=0,'missed hook');
            if(unknown>=0)assert(stop<unknown,'entered unknown before stop');
            assert.deepEqual(z.accepted,[0,0,0,4]);
            if(z.action||name==='closed-return'){
                assert.equal(z.cancels,1);assert(cancel>stop);
                if(z.action)assert(cancel<unknown);
            }
            assert(!z.events.slice(stop).some(e=>['private','accepted','issue','inspect'].includes(e.key)));
        }
        a.pass=true;
    }catch(e){a.pass=false;++failures;a.first=e.message;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(a));
}
console.log(JSON.stringify({mode,total:cases.length,failures}));
if(failures)process.exitCode=1;
