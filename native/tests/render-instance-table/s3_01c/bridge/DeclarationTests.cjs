'use strict';
// Full program assembled after injecting lexical observation points immediately
// AFTER each original class. The assembler alone chooses where to install guards.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const kinds=['P','C','R'];
const required=['P-normal','C-normal','R-normal','mixed','C-nested','C-handle','P-add','R-throw','R-swap',
 'P-late','C-link','R-link','P-bad-list','C-destroy','R-destroy','P-destroy','P-proxy','C-proxy','R-proxy',
 'P-post','C-post','R-post','R-ctor-throw','P-alloc','P-free'];
const more=['P-use-alloc','P-use-free','P-restore-alloc','P-restore-free','P-proto','C-proto','R-proto',
 'P-target','C-target','R-target','P-reassign','C-reassign','R-reassign','P-duplicate','P-refill','P-reentry',
 'P-flight','C-flight','R-flight'];
function trial(name,version){
    const [want,op,method]=name.split('-');
    let firstReceiver, invokeFree;
    let stage='',last,escaped=false,created,ref;
    const records=[];
    const record=(...a)=>records.push(a);
    const hook=(f,token)=>{
        const unknown=(...a)=>f.business('unknown',...a);
        f.stage=(k,C,m,put)=>{
            stage+=k;
            record(k,m._pools.length);
            if(k==='M')return;
            const make=()=>k==='C'?new C(2):new C(()=>({}),2);
            const remove=v=>{assert.equal(v.destroy(),undefined);assert.equal(v._poolHandle,-1);};
            if(name==='mixed'){
                const obj=make();assert.equal(m._pools[obj._poolHandle],obj);
                if(k==='P')last=obj;
                if(k==='C'){assert.equal(obj._poolHandle,1);remove(last);assert.equal(obj._poolHandle,0);}
                if(k==='R')assert.equal(obj._poolHandle,1);
                record('moved',obj._poolHandle,m._pools.length);return;
            }
            if(k!==want)return;
            const base=Object.getPrototypeOf(C),parent=base.prototype,proto=C.prototype;
            const makeProxy=()=>Object.setPrototypeOf(C,new Proxy(base,{
                construct(t,args,target){
                    assert.equal(target,C);assert.equal(args.length,0);
                    unknown('super',k);if(op==='ctor')throw token;
                    return Reflect.construct(t,args,target);
                },
                getPrototypeOf(){assert.fail('controller walked unknown parent');}
            }));
            if(op==='flight')return;
            if(op==='link'){Object.setPrototypeOf(C,Object.create(base));return;}
            if(op==='proto'){Object.setPrototypeOf(proto,Object.create(parent));return;}
            if(op==='post'){makeProxy();ref=make;return;}
            if(op==='reassign'){put(class Alternate extends C {});return;}
            if(op==='alloc'||op==='free'||op==='use'||op==='restore'){
                const prop=method||op,fn=proto[prop];
                const tmp=method||op==='free'?make():null;
                const item=tmp&&prop==='free'?tmp.alloc():null;
                proto[prop]=function(...args){
                    assert(this instanceof C);assert.equal(args.length,prop==='free'?1:0);
                    if(tmp && !firstReceiver){assert.equal(this,tmp);firstReceiver=this;if(item)assert.equal(args[0],item);}
                    unknown(prop,args.length);return Reflect.apply(fn,this,args);
                };
                if(op==='free')invokeFree=()=>tmp.free(item);
                if(method){
                    if(item)assert.equal(tmp.free(item),undefined);else assert(tmp.alloc());
                    record('during',tmp._nextAvail);if(op==='restore')proto[prop]=fn;
                }
                return;
            }
            const add=m.addContainer;
            if(op==='late'){m.addContainer=function(v){assert.equal(this,m);unknown('add');return add.call(this,v)};return;}
            if(op==='normal'||op==='nested'||op==='duplicate'||op==='refill'||op==='reentry'){
                const v=op==='reentry'?new C(()=>{if(!last)last=make();return {}},2):make();
                assert.equal(v._poolHandle,0);
                if(op==='duplicate'){assert.equal(m.addContainer(v),undefined);assert.equal(m._pools.length,1);}
                if(op==='nested'||op==='refill'){
                    const z=make();remove(v);assert.equal(z._poolHandle,0);
                    if(op==='refill'){const y=make();assert.equal(y._poolHandle,1);remove(y);}
                    remove(z);
                }else{if(last)remove(last);remove(v);}
                assert.equal(m._pools.length,0);record('emptied');return;
            }
            if(op==='proxy'||op==='ctor')makeProxy();
            if(op==='handle')Object.defineProperty(proto,'_poolHandle',{configurable:true,set(v){
                assert.equal(v,-1);assert.equal(Object.getPrototypeOf(this),proto);unknown('handle');
                delete proto._poolHandle;Object.defineProperty(this,'_poolHandle',{value:v,writable:true,configurable:true});
            }});
            if(op==='add'||op==='throw')Object.defineProperty(m,'addContainer',{configurable:true,get(){
                assert.equal(this,m);unknown('get-add');delete m.addContainer;if(op==='throw')throw token;
                return function(v){assert.equal(this,m);assert.equal(arguments.length,1);unknown('register',v._poolHandle);return add.call(this,v)};
            }});
            if(op==='bad')m._pools=new Proxy(m._pools,{get(t,p,r){if(p==='length')unknown('length');return Reflect.get(t,p,r)}});
            try{
                const v=op==='target'?Reflect.construct(C,k==='C'?[2]:[()=>1,2],class Custom extends C {}):make();
                record('allocated',v._poolHandle,m._pools[0]===v);
                if(op==='swap'){
                    const end=make();Object.defineProperty(end,'_poolHandle',{configurable:true,set(i){
                        assert.equal(this,end);unknown('setter',i);
                        Object.defineProperty(this,'_poolHandle',{value:i,writable:true,configurable:true});
                    }});remove(v);assert.equal(end._poolHandle,0);
                }
                if(op==='destroy'){
                    const close=parent.destroy;
                    Object.defineProperty(parent,'destroy',{configurable:true,get(){
                        assert.equal(this,v);unknown('destroy-get');delete parent.destroy;
                        return function(){assert.equal(this,v);assert.equal(arguments.length,0);unknown('destroy');return close.call(v)};
                    }});remove(v);
                }
            }catch(e){assert.equal(e,token);escaped=true;record('same-error',m._pools.length);}
        };
    };
    return run(version,'boot-stage',null,x=>{
        assert.equal(stage,'MPCR');
        if(ref)assert(ref());
        const m=x.root.createModel(x.Model);m.node=x.node;m.transform=x.node;
        const o=new x.Component(x.node,m);o.onLoad();o.onEnable();assert.equal(m._attached,x.s);
        if(op==='free')assert.equal(invokeFree(),undefined);
        if(op==='flight'){
            const C={P:x.Pool,C:x.CachedArray,R:x.RecyclePool}[want];
            const base=Object.getPrototypeOf(C);
            x.listen(k=>{
                if(k!=='mesh-init'||created)return;
                Object.setPrototypeOf(C,new Proxy(base,{construct(t,a,target){
                    assert.equal(target,C);assert.equal(a.length,0);x.call('unknown','action-super',want);return Reflect.construct(t,a,target);
                }}));
                created=want==='C'?new C(2):new C(()=>1,2);
            });
            o.mesh=x.meshValue;assert(created);record('created',created._poolHandle);
        }
        assert.equal(escaped,op==='throw'||op==='ctor');
        record('handles',...Array.from(x.manager._pools,y=>y._poolHandle));
        return {...x.summary(),records,escaped};
    },hook);
}
function order(z){
    const at=key=>z.events.findIndex(e=>e.key===key);
    const stop=at('stop'),cancel=at('cancel'),first=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
    const after=stop<0?[]:z.events.slice(stop+1);
    return {stop,cancel,first,postQuery:after.filter(e=>e.key==='query').length,
      forbidden:after.filter(e=>['ownership','inspect','private','issue','accepted'].includes(e.key))};
}
let errors=0;
for(const name of [...required,...more]){
    const a={mode,name};
    try{
        for(const v of ['old','r9','p1','r10']){
            const z=a[v]=trial(name,v);
            assert.equal(difference(a.old,z),null);assert.deepEqual(z.records,a.old.records);
        }
        const z=a.r10, op=name.split('-')[1], timing=a.timing=order(z);
        const {stop,cancel,first}=timing;
        assert(!z.live);assert.deepEqual(z.extra,[]);assert.deepEqual(timing.forbidden,[]);
        if(['normal','nested','duplicate','refill','reentry'].includes(op)||name==='mixed'){
            assert(z.active&&stop<0);assert.deepEqual(z.accepted,[0]);
        }else if(op==='restore'||op==='use'){
            assert(first>=0);
            a.boundary='direct call from initializer before final pin; independently classify';
            assert(z.events[first].active);assert(!z.events.slice(0,first).some(e=>e.key==='issue'));
            if(op==='use')assert(!z.active && !z.issue.length && first<stop);
            else assert(z.active && stop===-1);
            a.beforeUnknownProtected=false;
        }else{
            if(op==='alloc'||op==='free')assert(a.p1.active&&a.p1.accepted.length,'p1 control missed');
            assert(!z.active&&stop>=0);
            if(!['link','proto','target','reassign'].includes(op))assert(first>=0,name+' missed trigger');
            if(first>=0)assert(stop<first,name+' late stop');
            if(op==='flight'){
                assert(stop<cancel && cancel<first);assert.equal(z.cancels,1);assert.deepEqual(z.accepted,[0]);
                assert.deepEqual(z.issue.map(x=>x.kind),[0,1]);assert.deepEqual(z.priv,['add']);
            }else {assert.equal(z.cancels,0);assert.deepEqual(z.issue,[]);assert.deepEqual(z.accepted,[]);}
        }
        a.pass=true;
    }catch(e){a.pass=false;a.first=e.message;console.error('FIRST',name,e.stack);errors++;}
    console.log(JSON.stringify(a));
}
if(errors)process.exitCode=1;
