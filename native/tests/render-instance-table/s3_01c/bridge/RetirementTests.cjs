'use strict';
const assert=require('node:assert/strict');
const {run,difference,mode}=require('./ExpressionTests.cjs');
const watch=process.argv.includes('--observe');
const cases=['cycle','expand','slot-retired','lease-retired','post-close','old-lease','clean-once',
    'busy-shrink','busy-dispose','partial-change','partial-throw','trusted-throw',
    'member-throw','member-get','member-proxy','member-self','local-throw','local-get',
    'explicit','explicit-throw','explicit-shadow','model-self','model-throw','model-proxy',
    'slot-get','slot-throw','reentry','table-proxy','next-slot','batch-changed','disabled'];
const dec=[10,9,8,7,6,5,4,3,2,1], second=[20,19,18,17,16,15,14,13,12,11];
const thirds=[30,29,28,27,26,25,24,23,22,21];
const good=['cycle','expand','clean-once'];
function simulate(x,name){
    const {manager:g,setPhase,Model,root,Component,node,call,summary,error}=x;
    const full=name==='cycle'||name==='expand';
    const close=/^(local|explicit|busy-dispose|post-close|clean-once)/.test(name);
    const busy=name.startsWith('busy');
    const owners=[],born=[],events=[],snapshots=[],seen=[];
    let caught=false,first,entered=0;
    x.setCtor(m=>{born.push(m);x.label(m,m.id)});
    function take(){
        const m=root.createModel(Model);
        assert.equal(m,born[m.id-1]);m.node=node;m.transform=node;
        const o=new Component(node,m);o.onLoad();o.onEnable();return o;
    }
    setPhase('allocate');
    const count=full?30:close?3:20;
    for(let i=0;i<count;i++)owners.push(take());
    const p=root._modelPools.get(Model);
    assert.deepEqual(owners.map(o=>o._model.id),dec.concat(second,thirds).slice(0,count));
    setPhase('return');
    const returned=full?29:close?1:14;
    for(let i=0;i<returned;i++)owners[i].onDestroy();
    const list=p._freePool;
    const original=Array.from(list.slice(0,p._nextAvail+1),m=>m.id);
    const retire=close?[1,2,3,4,5,6,7,10]:[18,17]; // 14 free => retire 2
    const start=close?0:12;
    const expected=full?dec.concat(second,thirds.slice(0,9)):close?retire:dec.concat([20,19,18,17]);
    assert.deepEqual(original,expected);
    if(x.version!=='old')assert(summary().active);
    function snap(label){
        snapshots.push({label,active:summary().active,cursor:p._nextAvail,length:list.length,
            handle:p._poolHandle,manager:g._pools.length,seen:seen.slice()});
    }
    snap('ready');
    function observation(k,m){
        const rec=[k,m?.id,p._nextAvail,list.length,p._poolHandle,g._pools.length];
        events.push(rec);call('callback',...rec);
    }
    function unknown(k,m){
        const z=summary();
        if(!first)first={k,index:z.events.length,active:z.active,live:z.live};
        call('unknown',k,m?.id);
    }
    const at=(o,key,get)=>Object.defineProperty(o,key,{configurable:true,get});
    const idle=full?[]:retire.map(n=>born[n-1]);
    function special(){
        const m=this;
        assert.equal(arguments.length,0);assert(idle.includes(m));unknown('override',m);
        seen.push(m.id);observation('model',m);
        if(name.endsWith('throw'))throw error;
        if(name==='reentry')owners[returned].onDisable();
    }
    x.setDestroy(m=>{
        seen.push(m.id);observation('pinned',m);
        if(seen.length!==1)return;
        if(name==='trusted-throw')throw error;
        if(name==='partial-change'||name==='partial-throw')idle[1].destroy=special;
        if(name==='next-slot')at(list,start+1,()=>{unknown('next',idle[1]);return idle[1]});
        if(name==='batch-changed'){
            const fn=p._dtor;
            at(p,'_dtor',()=>{unknown('new-dtor');return fn});
        }
    });
    if(full){
        const groups=[[15,14,13,12,11,30,29,28,27,26,25,24,23,22],[18,17,16],[19],[20]];
        const sizes=[15,12,11,10];
        for(let i=0;i<groups.length;i++){
            setPhase('shrink-'+i);
            const offset=seen.length;
            g.update(i===0?5.125:5);
            assert.deepEqual(seen.slice(offset),groups[i]);
            assert.equal(list.length,sizes[i]);assert.equal(p._nextAvail+1,sizes[i]);
            assert.deepEqual(Array.from(list,m=>m.id),expected.slice(0,sizes[i]));
            snap('after-'+i);
        }
        setPhase('no-op');g.update(5);snap('floor');assert.equal(seen.length,19);
        assert.equal(owners[29]._model,born[20]);assert.equal(born[20]._attached,x.s);
        x.setDestroy(null);
        for(let i=0;i<3;i++){
            setPhase('again-'+i);const o=take();assert.equal(o._model,born[0]);o.onDestroy();snap('return-'+i);
        }
        if(name==='expand'){
            setPhase('expand');
            const more=Array.from({length:11},take);
            assert.deepEqual(more.map(o=>o._model.id),[1,2,3,4,5,6,7,8,9,10,40]);
            for(const o of more)o.onDestroy();
            assert.equal(p._nextAvail,19);assert.equal(list.length,20);snap('grow');
        }
    }else{
        const fn=function(m){
            assert.equal(this,close?undefined:p);assert.equal(arguments.length,1);
            assert.equal(m,idle[seen.length]);unknown('dtor',m);seen.push(m.id);
            observation(close?'local':'member',m);
            if(name.endsWith('throw'))throw error;
            return 123; // ignored by Pool
        };
        if(name==='member-throw'||name==='local-throw')p._dtor=fn;
        if(name==='member-get'||name==='local-get'||name==='member-self'){
            at(p,'_dtor',function(){
                assert.equal(this,p);unknown('lookup');
                if(name==='member-self')Object.defineProperty(this,'_dtor',{value:fn,configurable:true});
                return fn;
            });
        }
        if(name==='member-proxy')p._dtor=new Proxy(fn,{apply(t,r,a){unknown('apply',a[0]);return Reflect.apply(t,r,a)}});
        if(name==='model-self')at(idle[0],'destroy',function(){unknown('self',this);delete this.destroy;return special});
        if(name==='model-throw'||name==='reentry'||busy)idle[0].destroy=special;
        if(name==='model-proxy')idle[0].destroy=new Proxy(special,{apply(t,r,a){unknown('proxy',r);return Reflect.apply(t,r,a)}});
        if(name==='slot-get'||name==='slot-throw')at(list,start,()=>{
            unknown('slot');if(name==='slot-throw')throw error;return idle[0]
        });
        if(name==='explicit-shadow')at(p,'_dtor',()=>{throw Error('unexpected fallback lookup')});
        if(name==='disabled')x.stop('already-off');
        function act(){
            let result;
            if(name.startsWith('explicit'))result=p.destroy(fn);
            else if(close)result=p.destroy();
            else if(name==='table-proxy'){
                const alias=new Proxy(p,{get(t,k,r){unknown('pool-'+String(k));return Reflect.get(t,k,r)}});
                result=Reflect.apply(x.Pool.prototype.tryShrink,alias,[]);
            }else result=p.tryShrink();
            assert.equal(result,undefined);
        }
        setPhase('retire');
        try{
            if(busy){
                x.listen(k=>{if(k==='mesh-init'&&entered++===0)act()});
                owners[returned].mesh=x.meshValue;
                assert.equal(entered,1);
            }else act();
        }catch(e){assert.equal(e,error);caught=true;call('same-object')}
        assert.equal(caught,name.endsWith('throw'));
        snap('after');
        if(caught){
            assert.equal(p._nextAvail,original.length-1);assert.equal(list.length,10+(close?0:4));
            assert.equal(p._poolHandle,0);assert.equal(g._pools[0],p);
        }else{
            assert.equal(p._nextAvail,close?-1:11);assert.equal(list.length,close?0:12);
            assert.equal(p._poolHandle,close?-1:0);
        }
        assert.deepEqual(seen.slice(0,retire.length),caught?retire.slice(0,name==='slot-throw'?0:name==='partial-throw'?2:1):retire);
        if(name.startsWith('explicit'))assert.equal(summary().calls.filter(e=>e[0]==='warn'&&e[1]===14100).length,1);
        assert(!events.slice(0,retire.length).some(e=>e[2]!==original.length-1||e[4]!==0));
        x.setDestroy(null);
        if(['slot-retired','lease-retired','post-close','old-lease'].includes(name)){
            setPhase('stale');
            if(name==='slot-retired'){list[11]=idle[0];const o=take();assert.equal(o._model,idle[0])}
            else if(name==='post-close'){
                const fresh=take();assert.equal(fresh._model.id,20);
            }else{
                const old=owners[0];old._model=name==='lease-retired'?idle[0]:born[9];
                old.onEnable();
            }
            snap('stale');
        }
    }
    setPhase('U');
    const marker={},u=new x.Pool(()=>marker,1);
    assert.equal(u.alloc(),marker);u.free(marker);assert.equal(u.alloc(),marker);call('U');
    const audit=x.removals.map(r=>[r.kind,r.p===p]);
    if(watch&&close&&!caught)assert.deepEqual(audit,[['remove',true],['commit',true]]);
    return {...summary(),audit,seen,caught,snapshots,first,observed:events};
}
let failures=0;
for(const name of cases){
    const t={mode,name};
    try{
        for(const v of ['old','r6','r7','r8','r9','r10'])t[v]=run(v,name,null,x=>simulate(x,name));
        for(const v of ['r6','r7','r8','r9','r10']){
            const projection=z=>z.snapshots.map(({active,...f})=>f);
            assert.deepEqual(projection(t[v]),projection(t.old));
            assert.equal(difference(t.old,t[v]),null);
            assert.deepEqual(t[v].audit,t.old.audit);
        }
        const z=t.r10;
        const stop=z.events.findIndex(e=>e.key==='stop'),cancel=z.events.findIndex(e=>e.key==='cancel');
        t.order={stop,cancel,first:z.first};
        assert.deepEqual(z.extra,[]);assert(!z.live);
        assert.equal(z.finish.length,z.issue.length);
        assert.equal(z.accepted.length+z.cancels,z.issue.length);
        if(good.includes(name))assert(z.active&&z.snapshots.every(s=>s.active));
        else{
            assert(!z.active&&stop>=0,'lost stop');
            if(z.first)assert(stop<z.first.index&&!z.first.active,'unknown before stop');
            else assert(['slot-retired','lease-retired','post-close','old-lease','trusted-throw','disabled'].includes(name),'missed unknown');
            if(name.startsWith('busy'))assert(cancel>stop&&cancel<z.first.index&&z.cancels===1);
            if(name.startsWith('explicit'))assert(stop<z.events.findIndex(e=>e.args[0]==='warn'));
            assert(!z.events.some(e=>e.phase==='stale'&&['issue','private','accepted'].includes(e.key)));
            assert(!z.events.slice(stop).some(e=>['issue','private','accepted','inspect','ownership'].includes(e.key)));
        }
        t.pass=true;
    }catch(e){t.first=e.message;t.pass=false;failures++;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(t));
}
console.log(JSON.stringify({mode,total:cases.length,failures}));
if(failures)process.exitCode=1;
