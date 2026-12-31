'use strict';
// One real package per VM, each with a fresh model bank. Numeric identities
// are assigned at construction. No proxy/getter on any normal pool or slot.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const dec=[10,9,8,7,6,5,4,3,2,1],second=[20,19,18,17,16,15,14,13,12,11];
const cases=[
    ['minimal',11,2,[9],10],['exact-only',11,2,[],9],['zero',20,0,[],30],['nine',20,9,[],2],['ten',20,10,[],1],
    ['eleven',20,11,[20],1],['twenty',20,20,second,1],
    ['partial',11,11,[9,8,7,6,5,4,3,2,1,20],10],
    ['destroy',3,1,[1,2,3,4,5,6,7,10],null],
    ['throw-shrink',20,11,[20],null],['throw-destroy',3,1,[1],null],
    ['replace-dtor',20,11,[20],1],
    ['throw-custom-shrink',11,2,[9],null],['throw-custom-destroy',3,1,[1],null]
];
function sample(x,entry) {
    const [name,n,free,retire,next]=entry;
    const {Model,root,node,manager,Component,call,setPhase,summary}=x;
    const states=[],retired=[],leases=[];
    let born=0;
    x.setCtor(m=>{x.label(m,m.id);born++;});
    function take() {
        const m=root.createModel(Model);
        leases.push(m.id);m.node=node;m.transform=node;
        const c=new Component(node,m);c.onLoad();c.onEnable();return c;
    }
    setPhase('preallocate');
    const owners=Array.from({length:n},take);
    assert.deepEqual(leases,dec.concat(second).slice(0,n));assert.equal(born,n>10?20:10);
    const p=root._modelPools.get(Model);
    function capture(tag){
        states.push({tag,live:summary().live,active:summary().active,cursor:p._nextAvail,
            length:p._freePool.length,manager:manager._pools.length,elapsed:manager._lastShrinkPassed,
            ids:Array.from(p._freePool.slice(0,p._nextAvail+1),m=>m.id),retired:retired.slice()});
    }
    capture('allocated');
    setPhase('return');
    for(const o of owners.slice(0,free))o.onDestroy();
    capture('returned');
    const ids=states[1].ids;
    const remaining=owners.slice(free).map(o=>o._model.id);
    assert.equal(ids.some(i=>remaining.includes(i)),false);
    assert.deepEqual(ids,(n===3?[1,2,3,4,5,6,7]:n===11?[11,12,13,14,15,16,17,18,19]:[]).concat(leases.slice(0,free)));
    if(x.version!=='old')assert(summary().active && summary().accepted.length===n+free);
    setPhase('exact');manager.update(2);manager.update(3);capture('exact');
    assert.deepEqual(states[2].ids,ids);assert.equal(manager._lastShrinkPassed,5);assert.deepEqual(retired,[]);if(x.version!=='old')assert(summary().active);
    const destroy=name.includes('destroy'),throws=name.startsWith('throw-');
    if(name.includes('custom')){
        p._dtor=function(m){
            assert.equal(this,destroy?undefined:p);assert.equal(arguments.length,1);
            call('unknown-dtor',m.id);retired.push(m.id);throw x.error;
        };
    }else if(throws||name==='replace-dtor'){
        const m=p._freePool[ids.indexOf(retire[0])];
        m.destroy=function(){assert.equal(this,m);assert.equal(arguments.length,0);
            call('unknown-dtor',this.id);retired.push(this.id);if(throws)throw x.error;};
    }
    x.setDestroy(m=>retired.push(m.id));
    setPhase(destroy?'destroy':'shrink');
    let same=false;
    try{if(destroy)p.destroy();else if(name!=='exact-only')manager.update(.125)}
    catch(err){assert.equal(err,x.error);same=true;call('same-error')}
    assert.equal(throws,same);assert.deepEqual(retired,retire);
    assert(!retired.some(id=>remaining.includes(id)));
    capture('after');
    const kept=throws?ids:ids.slice(0,ids.length-retire.length);
    assert.deepEqual(states[3].ids,kept);assert.equal(p._nextAvail,kept.length-1);
    assert.equal(p._freePool.length,throws||!retire.length?states[1].length:kept.length);
    assert.equal(manager._pools.length,destroy&&!throws?0:1);
    x.setDestroy(null);
    if(next!==null){
        setPhase('retake');const again=take();capture('retaken');assert.equal(again._model.id,next);
        setPhase('recycle');again.onDestroy();capture('recycled');
        assert.equal(p._freePool[p._nextAvail].id,next);
    }
    for(const owner of owners.slice(free))assert.equal(owner._model._attached,x.s);
    assert.deepEqual(owners.slice(free).map(o=>o._model.id),remaining);
    const z=summary();
    if(!z.active && x.version!=='old'){
        const i=z.events.findIndex(e=>e.key==='stop');
        assert(i>=0 && !z.events.slice(i).some(e=>['private','issue','ownership','inspect'].includes(e.key)));
    }
    return {...z,states,leases,same,remaining,retired};
}
let failures=0;
for(const row of cases){
    const name=row[0],r={name,mode};
    try {
        for(const v of ['old','r6','r7','r8','r9','r10'])r[v]=run(v,name,null,x=>sample(x,row));
        for(const v of ['r6','r7','r8','r9','r10']){
            assert.equal(difference(r.old,r[v]),null);
            const business=z=>z.states.map(({live,active,...s})=>s);
            assert.deepEqual(business(r[v]),business(r.old));
            r[v].stop=r[v].events.find(e=>e.key==='stop');
        }
        const u=r.r6;
        if(['minimal','eleven','twenty','partial'].includes(name))
            assert(!u.active && u.stop.phase==='retake','missing r6 stale cursor regression');
        if(name.startsWith('throw-')||name==='replace-dtor')
            assert(u.events.some(e=>e.active&&e.key==='business'&&e.args[0]==='unknown-dtor'),'missing r6 destructor fault');
        const z=r.r10,unknown=z.events.find(e=>e.key==='business'&&e.args[0]==='unknown-dtor');
        assert.equal(z.extra.length,0);assert(!z.live);
        if(unknown) {
            assert(!unknown.active,'unknown destructor ran before stop');
        }else if(name==='destroy'){
            assert(z.active);assert.equal(z.states[3].manager,0);assert.equal(z.states[3].ids.length,0);
        }else{
            assert(z.states.every(s=>s.active),'normal path stopped at '+z.stop?.phase);
            assert.deepEqual(z.accepted.slice(-2),[0,4]);
        }
        r.pass=true;
    }catch(e){r.pass=false;r.first=e.message;failures++;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(r));
}
console.log(JSON.stringify({mode,failures,total:cases.length}));
if(failures)process.exitCode=1;
