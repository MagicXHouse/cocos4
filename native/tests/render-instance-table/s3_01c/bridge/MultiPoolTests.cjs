'use strict';
// Three pools owned by the real ScalableContainerManager. P is created only
// through Root.createModel. U and V are ordinary, unrelated Pool instances.
// No extra handle lookup in the accessor tests, even in the observer run.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const watch=process.argv.includes('--observe');
const cases=[
    'first','middle','last','move-first','move-middle','repeat-U','repeat-P','repeat-manager','return-held',
    'tail-set','tail-throw','tail-reenter','remove-override','remove-get','remove-reenter',
    'action-tail','action-remove','tail-self-delete','own-handle','base-override'
];
function trial(x,name){
    const {manager:g,root,Model,Pool,Component,node,call,summary,setPhase,removals}=x;
    const pools={},held=[],frames=[],gone=[],labels=new Map();
    const id=p=>labels.get(p);
    const mover=name.startsWith('move-')||name==='repeat-U';
    const order=({middle:'UPV',last:'UVP','move-first':'UVP','move-middle':'UVP','repeat-U':'UVP'})[name]||'PUV';
    const index=({middle:1,last:2,'move-middle':1})[name]||0;
    const who=order[index];
    const expected=({PUV:['VU'],UPV:[null,'UV'],UVP:['PV','UP','UV']})[order][index];
    let p,tailValue=2,intercepted=false,firstEntry=false,unknown=0,thrown=false;
    function alien(label,...args){unknown++;call('unknown',label,...args)}
    function take(){
        const m=root.createModel(Model);m.node=node;m.transform=node;
        const c=new Component(node,m);c.onLoad();c.onEnable();return c;
    }
    function dtor(key){
        return obj=>{assert.equal(obj.key,key);gone.push(key+obj.i);call('dispose',key,obj.i)};
    }
    x.setCtor(m=>x.label(m,m.id));
    x.setDestroy(m=>gone.push('P'+m.id));
    for(const key of order){
        setPhase('create-'+key);
        if(key==='P'){
            for(let i=0;i<(mover?11:3);i++)held.push(take());
            p=pools.P=root._modelPools.get(Model);
            held[0].onDestroy();if(mover)held[1].onDestroy();
            gone.length=0;
        }else{
            let n=0;
            const u=pools[key]=new Pool(()=>({key,i:++n}),2,dtor(key));
            // 3 free, threshold 2. Retire only the extra item on shrink.
            u.free({key,i:3});
        }
        labels.set(pools[key],key);
        assert.equal(pools[key]._poolHandle,labels.size-1);
        assert.equal(g._pools[labels.size-1],pools[key]);
        assert.equal(Array.from(g._pools,id).join(''),order.slice(0,labels.size));
        for(const [i,q] of g._pools.entries())assert.equal(q._poolHandle,i);
    }
    const tail=g._pools[2],victim=pools[who],base=Object.getPrototypeOf(Pool.prototype);
    const ids=()=>Array.from(g._pools,id).join('');
    function check(stage,want){
        const handles={};
        for(const k of order){
            const pool=pools[k],d=Object.getOwnPropertyDescriptor(pool,'_poolHandle');
            const n='value' in d?d.value:pool===tail?tailValue:ownValue;
            handles[k]=n;
        }
        frames.push({stage,list:ids(),handles,active:summary().active,live:summary().live,
            retired:gone.slice(),cursor:p._nextAvail,length:p._freePool.length});
        if(want!==null){
            assert.equal(ids(),want);
            for(const k of order)assert.equal(handles[k],want.indexOf(k),stage+' handle '+k);
        }
    }
    let ownValue=0;
    check('registered',order);
    if(x.version!=='old')assert(summary().active);
    const original=g.removeContainer;
    const peek=()=>[p._nextAvail,p._freePool.length,ids()];
    const tailFault=['tail-set','tail-throw','tail-reenter','action-tail','tail-self-delete'].includes(name);
    if(tailFault)Object.defineProperty(tail,'_poolHandle',{configurable:true,
        get(){assert.equal(this,tail);alien('tail-read',...peek());return tailValue},
        set(v){assert.equal(this,tail);assert.equal(arguments.length,1);alien('tail-write',v,...peek());
            if(name==='tail-throw')throw x.error;
            if(name==='tail-reenter'&&!firstEntry){firstEntry=true;held[1].onDisable()}
            tailValue=v;
            if(name==='tail-self-delete')Object.defineProperty(this,'_poolHandle',{value:v,writable:true,configurable:true});
        }});
    if(name==='own-handle')Object.defineProperty(p,'_poolHandle',{configurable:true,
        get(){alien('own-read',...peek());return ownValue},set(v){alien('own-write',v);ownValue=v}});
    if(name.startsWith('remove-')||name==='action-remove'){
        function remove(obj){
            assert.equal(this,g);assert.equal(arguments.length,1);assert.equal(obj,p);
            alien('remove',...peek());
            if(name==='remove-reenter')held[1].onDisable();
            return Reflect.apply(original,this,arguments);
        }
        if(name==='remove-get')Object.defineProperty(g,'removeContainer',{get(){alien('lookup',...peek());return remove}});
        else g.removeContainer=remove;
    }
    if(name==='base-override'){
        const orig=base.destroy;
        base.destroy=function(){assert.equal(this,p);assert.equal(arguments.length,0);alien('super',...peek());return orig.call(this)};
    }
    function close(){
        const result=victim.destroy();
        assert.equal(result,undefined);call('return-void',who);
    }
    const inFlight=name.startsWith('action-');
    setPhase('dispose-'+who);
    try{
        if(inFlight){
            x.listen(k=>{if(k==='mesh-init'&&!intercepted){intercepted=true;close()}});
            held[1].mesh=x.meshValue;
        }else close();
    }catch(e){assert.equal(e,x.error);thrown=true;call('same-error')}
    assert.equal(thrown,name==='tail-throw');
    check('after',thrown?order:expected);
    const d=who==='P'?['P1','P2','P3','P4','P5','P6','P7','P10']:[who+1,who+2,who+3];
    if(!inFlight)assert.deepEqual(gone,d);
    if(who==='P')assert.equal(held[2]._model._attached,x.s);
    const normal=['first','middle','last','move-first','move-middle','repeat-U','repeat-P','repeat-manager','return-held'].includes(name);
    if(normal){
        if(name.startsWith('repeat')){
            setPhase('repeat');
            if(name==='repeat-manager')assert.equal(g.removeContainer(victim),undefined);
            else close();
            check('repeat',expected);
            assert.deepEqual(gone,d);
        }
        if(name==='return-held'){
            setPhase('late-return');
            for(const j of [1,2]){
                const model=held[j]._model;assert.equal(model._attached,x.s);
                held[j].onDestroy();assert.equal(model._attached,null);
                assert.equal(p._freePool[j-1],model);
            }
            check('returned',expected);
        }
        const start=gone.length;
        setPhase('tick');g.update(5);assert.equal(gone.length,start);
        g.update(.125);check('shrunk',expected);
        const retired=Array.from(expected,k=>k==='P'?'P9':k+3);
        assert.deepEqual(gone.slice(start),retired);
        if(mover){
            setPhase('reissue');
            const next=take();assert.equal(next._model.id,10);next.onDestroy();
            assert.equal(held[2]._model._attached,x.s);
        }
        for(const key of [...expected].reverse()){
            setPhase('close-'+key);
            const size=gone.length;
            pools[key].destroy();
            if(key!=='P')assert.deepEqual(gone.slice(size),[key+1,key+2]);
            else assert.deepEqual(gone.slice(size),['P11','P12','P13','P14','P15','P16','P17','P18','P19','P10']);
            check('closed-'+key,key===expected[1]?expected[0]:'');
        }
    }
    const audit=removals.map(r=>[r.kind,id(r.p)]);
    if(watch&&normal){
        // commit is the attempted, non-early-return branch. Check effective
        // removal separately by list snapshots because setters may throw.
        const expectedCalls=[['remove',who],['commit',who]];
        if(name.startsWith('repeat'))expectedCalls.push(['remove',who]);
        for(const k of [...expected].reverse())expectedCalls.push(['remove',k],['commit',k]);
        assert.deepEqual(audit,expectedCalls);
    }
    return {...summary(),frames,unknown,normal,audit,gone,inFlight,thrown};
}
let failures=0;
for(const name of cases){
    const r={name,mode};
    try{
        for(const v of ['old','r6','r7','r8','r9','r10'])r[v]=run(v,name,null,x=>trial(x,name));
        const z=r.r10;
        for(const v of ['r6','r7','r8','r9','r10']){
            const pick=z=>z.frames.map(({active,live,...business})=>business);
            assert.deepEqual(pick(r[v]),pick(r.old));
            assert.equal(difference(r.old,r[v]),null);
            assert.deepEqual(r[v].audit,r.old.audit);
        }
        const unknown=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
        const stop=z.events.findIndex(e=>e.key==='stop');
        const cancel=z.events.findIndex(e=>e.key==='cancel');
        r.order={unknown,stop,cancel,first:z.events[unknown],stopEvent:z.events[stop]};
        assert.deepEqual(z.extra,[]);assert(!z.live);
        assert.equal(z.cancels+z.accepted.length,z.issue.length);
        assert.equal(z.finish.length,z.issue.length);
        if(!z.normal){
            assert(unknown>=0,'unknown hook missed');
            assert(stop>=0&&stop<unknown,'unknown entry before stop');
            if(z.inFlight){
                assert(cancel>stop&&cancel<unknown&&z.cancels===1,'cancel too late');
                assert.deepEqual(z.accepted,[0,0,0,4]);
                assert.deepEqual(z.issue.map(a=>a.kind),[0,0,0,4,1]);
                assert(!z.events.slice(stop).some(e=>['issue','private','accepted','inspect'].includes(e.key)));
            }
        }else if(name==='return-held'){
            assert(z.frames[1].active);
            assert.deepEqual(z.accepted,[0,0,0,4],'closed pool granted a completed recycle');
        }else assert(z.frames.every(f=>f.active),'normal manager operation stopped at '+z.frames.find(f=>!f.active)?.stage);
        r.pass=true;
    }catch(e){r.first=e.message;failures++;r.pass=false;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(r));
}
console.log(JSON.stringify({mode,total:cases.length,failures}));
if(failures)process.exitCode=1;
