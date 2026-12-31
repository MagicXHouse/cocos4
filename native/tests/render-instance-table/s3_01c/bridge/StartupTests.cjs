'use strict';
const {run,mode,difference}=require('./ExpressionTests.cjs');
const assert=require('node:assert/strict');
const id=process.argv[3],sizes={none:[],first:[32],callback:[32,16],cache:[2],custom:[16],mixed:[32,16,16,2]};
const expected=sizes[id.split('-')[1]];
const rec={mode,name:id};
for(const v of ['old','r8','r9','r10']){
    rec[v]=run(v,id,null,x=>{
        const {root,Model,manager:g,node,Component}=x;
        const size=p=>p._freePool?.length??p.array?.length??p.data.length;
        const before=Array.from(g._pools,p=>[p._poolHandle,size(p)]);
        assert.deepEqual(before,expected.map((s,i)=>[i,s]));
        const initial=x.summary().active;
        x.setPhase('root-create');
        const m=root.createModel(Model);m.node=node;m.transform=node;
        assert.equal(m.id,10);
        const o=new Component(node,m);
        x.setPhase('load');o.onLoad();
        x.setPhase('attach');o.onEnable();
        assert.equal(m._attached,x.s);
        assert.equal(root._modelPools.get(Model),g._pools[expected.length]);
        const after=Array.from(g._pools,p=>[p._poolHandle,size(p)]);
        assert.deepEqual(after,[...before,[expected.length,10]]);
        return {...x.summary(),before,after,initial};
    });
}
try{
    for(const v of ['r8','r10']){
        const z=rec[v];
        assert.equal(difference(rec.old,z),null);
        assert.deepEqual(z.extra,[]);
        assert(z.initial && z.active,'normal module initialization disabled before authorized add');
        assert.deepEqual(z.accepted,[0]);assert.deepEqual(z.priv,['add']);
        assert.deepEqual(z.finish,[true]);assert.equal(z.cancels,0);
    }
    rec.pass=true;
}catch(e){rec.pass=false;rec.first=e.message;console.error('FIRST',id,e.stack);process.exitCode=1}
console.log(JSON.stringify(rec));
