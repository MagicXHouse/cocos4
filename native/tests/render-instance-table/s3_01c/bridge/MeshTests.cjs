'use strict';
// Each case has an isolated VM, fresh constructors, one scene and one model bank.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const cases=[
    'cursor-get','cursor-set','cursor-throw','shadow-list','proxy-list','swap-first','swap-take','swap-put',
    'slot-get','slot-set','inherited-set','construct-swap','bulk','grow','refill','ctor-proxy','replace-bank',
    'bank-get','bank-set','return-ctor','replace-init','refill-ctor','refill-slot',
    'weights','watch','changed','changed-delete','changed-throw','changed-recursive','mesh-override',
    'changes-watch','changes-changed','morph-get','morph-proxy','morph-prev','morph-source',
    'mesh-struct','model-init','light-replace','weights-throw','watch-delete','mesh-throw','mesh-method-init',
    'mesh-control'
];
const good=new Set(['grow','refill','mesh-control']);
const identityOnly=new Set(['swap-first','swap-take','swap-put','construct-swap','replace-bank']);
const oldGap=new Set(['cursor-get','cursor-set','cursor-throw','shadow-list','proxy-list','slot-get','slot-set',
    'inherited-set','refill-slot','weights','watch','changed','changed-delete','changed-throw','changed-recursive',
    'changes-watch','changes-changed','morph-get','morph-proxy','morph-prev','morph-source','mesh-struct','light-replace',
    'weights-throw','watch-delete']);
function exercise(x,name) {
    const {root,Model,node,Component,manager,meshValue:mesh,setPhase,summary,call,events}=x;
    let target,seen=0,fail=false,p;
    function foreign(label,...args){seen++;call('unknown',label,...args)}
    function override(o,k,fn){
        const prev=o[k];
        Object.defineProperty(o,k,{configurable:true,value:function(...a){
            foreign(k,this===o,a.length);assert.equal(this,o);return fn?fn(prev,a):Reflect.apply(prev,this,a);
        }});
    }
    function prop(o,k,get,set){Object.defineProperty(o,k,{configurable:true,get,set})}
    function take(ctor=Model) {
        const model=root.createModel(ctor);
        model.node=node;model.transform=node;
        const c=new Component(node,model);c.onLoad();c.onEnable();return c;
    }
    x.setCtor((m,pool)=>{
        x.label(m,m.id);
        if(name==='swap-first'&&m.id===10)pool._freePool=pool._freePool.concat(m);
        if(name==='construct-swap'&&m.id===11){
            pool._freePool=pool._freePool.slice();pool._freePool[0]=m;
        }
        if(name==='refill-slot'&&m.id===11){
            let slot;prop(pool._freePool,0,()=>slot,v=>{foreign('ctor-slot',v===m);slot=v});
        }
    });
    const map=root._modelPools;
    function alteredBank(key){
        const prev=map[key];
        Object.defineProperty(map,key,{value:function(...args){
            foreign('bank-'+key,this===map,args.length);return Reflect.apply(prev,this,args);
        }});
    }
    setPhase('setup');
    if(name==='replace-bank')root._modelPools=new map.constructor();
    if(name==='bank-get'||name==='bank-set')alteredBank(name.slice(5));
    let ctor=Model;
    if(name==='ctor-proxy')ctor=new Proxy(Model,{
        construct(t,a){foreign('construct',a.length);return new t()},
        get(t,k){foreign('probe',String(k));return Reflect.get(t,k)}
    });
    const first=take(ctor),m=first._model;
    p=manager._pools[0];target=first;
    const owners=[first];
    const many=['inherited-set','grow','refill','refill-ctor','refill-slot','construct-swap'].includes(name);
    if(many)for(let i=1;i<10;i++)owners.push(take());
    if(['grow','inherited-set'].includes(name)){
        for(let i=10;i<20;i++)owners.push(take());
        for(const c of owners.slice(0,10))c.onDestroy();
        target=owners[10];
    }
    const before=summary().active;
    setPhase('fault');
    let list=p._freePool;
    function write(k){return function(v){foreign(k,v===target._model);Object.defineProperty(this,10,{configurable:true,writable:true,value:v})}}
    if(name.startsWith('cursor-')){
        let n=p._nextAvail;
        prop(p,'_nextAvail',()=>{if(name!=='cursor-set')foreign('n-read',n);if(name==='cursor-throw')throw x.error;return n},
            v=>{if(name==='cursor-set')foreign('n-write',v);n=v});
    }
    if(name==='shadow-list')prop(p,'_freePool',()=>{foreign('shadow');return list});
    if(name==='proxy-list')p._freePool=new Proxy(list,{
        get(t,k){foreign('proxy-get',String(k));return Reflect.get(t,k)},
        set(t,k,v){foreign('proxy-set',String(k),v===m);return Reflect.set(t,k,v)}
    });
    if(name==='swap-take'||name==='swap-put')p._freePool=list.slice();
    if(name==='slot-get'){const v=list[8];prop(list,8,()=>{foreign('read-slot');return v})}
    if(name==='slot-set')prop(list,9,undefined,v=>{foreign('write-slot',v===m);Object.defineProperty(list,9,{value:v})});
    if(name==='inherited-set')prop(Object.getPrototypeOf(list),10,undefined,write('inherited'));
    if(name==='return-ctor')prop(m,'constructor',()=>{foreign('constructor');return Model});
    if(name==='refill-ctor'){const saved=p._ctor;p._ctor=function(){foreign('refill-factory');return saved()}}
    if(name==='replace-init')override(list[8],'initialize');
    function change(key) {
        const orig=first[key];
        if(name.endsWith('delete')){
            prop(first,key,function(){foreign('self-delete',this===first);delete first[key];return orig;});return;
        }
        override(first,key,(old,a)=>{
            assert.equal(a.length,key==='_onMeshChanged'?1:0);
            if(a.length)assert.equal(a[0],null);
            if(name.endsWith('throw'))throw x.error;
            if(name==='changed-recursive')first.onDisable();
            return Reflect.apply(old,first,a);
        });
    }
    if(name==='weights'||name==='weights-throw')change('_initSubMeshShapesWeights');
    if(name==='watch'||name==='watch-delete')change('_watchMorphInMesh');
    if(name.startsWith('changed'))change('_onMeshChanged');
    if(name==='mesh-override'||name==='mesh-throw')override(mesh,'initialize',()=>{if(name.endsWith('throw'))throw x.error});
    if(name==='mesh-method-init')prop(mesh,'initialize',()=>{foreign('mesh-init-get');return ()=>call('new-init')});
    if(name==='morph-get')prop(mesh.info,'morph',()=>{foreign('morph');return null});
    if(name==='morph-proxy')mesh.info=new Proxy(mesh.info,{get(t,k){foreign('info',String(k));return Reflect.get(t,k)}});
    if(name==='morph-prev')first._morphInstance={destroy(){foreign('prior-morph')}};
    if(name==='morph-source'){
        mesh.info.morph={subMeshMorphs:[]};
        prop(mesh,'morphRendering',()=>{foreign('rendering');return null});
    }
    if(name==='mesh-struct')override(mesh,'getStruct');
    x.listen(key=>{
        if(name==='changes-watch' && key==='weights')change('_watchMorphInMesh');
        if(name==='changes-changed' && key==='watch')change('_onMeshChanged');
        if(name==='model-init' && key==='destroy')override(m,'initialize');
        if(name==='light-replace' && key==='cast')change('_updateReceiveShadow');
    });
    try{
        if(name==='bulk') {
            const a=[m];prop(a,0,()=>{foreign('bulk-read');return m});p.freeArray(a);
        }else if(['slot-get','swap-take','refill','refill-ctor','refill-slot','replace-init','construct-swap'].includes(name))take();
        else if(cases.indexOf(name)>=cases.indexOf('weights'))first.mesh=mesh;
        else target.onDestroy();
    }catch(e){assert.equal(e,x.error);fail=true;call('original-exception')}
    if(name==='inherited-set')delete Object.getPrototypeOf(list)[10];
    if(name==='grow'){assert.equal(list.length,11);assert.equal(list[10].id,20)}
    if(name==='refill'){assert.equal(list.length,10);assert.equal(list[9].id,20);assert.equal(p._nextAvail,8)}
    const normal=summary().active;
    setPhase('U');
    const u=new x.Pool(()=>x.error,1);const item=u.alloc();assert.equal(item,x.error);u.free(item);call('U');
    return {...summary(),seen,before,normal,fail};
}
function inspect(name,z) {
    const at=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
    const stop=z.events.findIndex(e=>e.key==='stop');
    const first=z.events[at];
    return {at,stop,first,exposed:!!first?.active,after:z.events.slice(stop+1).filter(e=>
        ['issue','private','inspect','ownership'].includes(e.key)).length};
}
let failures=0;
for(const name of cases){
    const r={name,mode};
    try{
        for(const v of ['old','r5','r8','r9','r10'])r[v]=run(v,name,null,x=>exercise(x,name));
        const z=r.r10;
        r.v5=inspect(name,r.r5);r.v10=inspect(name,z);
        r.delta=difference(r.old,z);r.delta5=difference(r.old,r.r5);
        assert.equal(r.delta,null,'old business sequence');assert.equal(r.delta5,null);
        assert.equal(z.fail,name.endsWith('throw'));assert.deepEqual(z.extra,[]);assert(!z.live);
        assert.equal(z.finish.length,z.issue.length);assert.equal(z.cancels+z.accepted.length,z.issue.length);
        if(good.has(name)){
            assert(z.active&&z.before);assert.equal(z.cancels,0);
            if(name==='mesh-control'){
                assert.deepEqual(z.accepted,[0,1]);
                const seq=z.calls.map(c=>c[0]);
                let i=-1;
                for(const k of ['mesh-init','weights','watch','changed','destroy','init','bounds','world','lighting','params','remove','add','cast','receive','probe','reflect','dir']){
                    i=seq.indexOf(k,i+1);assert(i>=0,k);
                }
            }
        }else{
            assert(!z.active&&r.v10.stop>=0,'unknown path left active');
            assert.equal(r.v10.after,0);
            if(!identityOnly.has(name)){
                assert(z.seen>0,'missed injection');assert(r.v10.stop<r.v10.at,'late stop before '+r.v10.first.args);
            }
            if(oldGap.has(name))assert(r.v5.exposed,'r5 activation gap did not reproduce');
        }
        r.pass=true;
    }catch(e){r.pass=false;r.first=e.message;failures++;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(r));
}
console.log(JSON.stringify({mode,total:cases.length,failures}));
if(failures)process.exitCode=1;
