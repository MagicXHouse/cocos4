'use strict';
// Scope check: original model route versus arbitrary user method calls before pin.
const {run,mode,difference}=require('./ExpressionTests.cjs');
const assert=require('node:assert/strict');
function scenario(v,name){
    let body=0,unknown=0,preRoot;
    return run(v,'boot-root',null,x=>{
        assert.equal(body,1);
        if(name.startsWith('root'))assert.equal(preRoot,x.root);
        return {...x.summary(),unknown};
    },(f,error)=>{
        f.launch=(owner,Model,Pool,Cache,Recycle)=>{
            ++body;preRoot=owner;
            const hit=(...a)=>{++unknown;f.business('unknown',...a);};
            if(name.startsWith('target')){
                const Type={targetP:Pool,targetC:Cache,targetR:Recycle}[name];
                const New=new Proxy(function(){},{
                    get(t,k){assert.equal(k,'prototype');hit(k);return Type.prototype;},
                    getPrototypeOf(){throw error;}
                });
                const item=Reflect.construct(Type,Type===Cache?[3]:[()=>1,3],New);
                assert.equal(Object.getPrototypeOf(item),Type.prototype);
                assert.equal(item._poolHandle,0);return;
            }
            const prop=name.endsWith('alloc')?'alloc':'free';
            const original=Pool.prototype[prop];
            owner._ctor();f.started=true;
            let target;
            Pool.prototype[prop]=function(...args){
                assert.equal(this,owner._modelPools.get(Model));
                assert.equal(args.length,prop==='alloc'?0:1);
                if(prop==='free')assert.equal(args[0],target);
                hit(prop);return Reflect.apply(original,this,args);
            };
            target=owner.createModel(Model);assert.equal(target.id,10);
            if(prop==='free')assert.equal(owner.destroyModel(target),undefined);
            Pool.prototype[prop]=original;
        };
    });
}
let failed=0;
for(const name of ['root-alloc','root-free','targetP','targetC','targetR']){
    const a={name,mode};
    try{
        for(const v of ['old','r9','r10']){
            const z=a[v]=scenario(v,name);assert.equal(z.unknown,1);
            assert.equal(difference(a.old,z),null);
        }
        const z=a.r10;
        const stop=z.events.findIndex(e=>e.key==='stop');
        const hit=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
        a.timing={stop,hit};
        assert(stop>=0&&stop<hit);
        assert.deepEqual(z.extra,[]);assert.deepEqual(z.issue,[]);
        assert(!z.events.slice(stop).some(e=>['private','ownership','accepted','inspect'].includes(e.key)));
        a.pass=true;
    }catch(e){console.error(name,e.stack);a.pass=false;failed++;}
    console.log(JSON.stringify(a));
}
if(failed)process.exitCode=1;
