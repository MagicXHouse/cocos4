'use strict';
// The VM contains the real TS base, manager, CachedArray and RecyclePool.
// Only Root/Pool/model business is the equivalent linked excerpt. No host.
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const cases=[
 'add-default','add-wrapper','add-getter','add-reenter','add-throw','add-throw-after',
 'add-push','add-prototype','add-inherited-handle','add-list-get','add-self-delete',
 'cache','recycle','cache-first','recycle-first','cache-repeat','recycle-repeat',
 'recycle-next-remove','recycle-next-tail','recycle-base','recycle-partial',
 'recycle-reenter','action-add','action-recycle-base','action-recycle-method'
];
function sample(x,name){
    const {manager:g,Model,Pool,CachedArray,RecyclePool,Component,node,root,call,setPhase}=x;
    const isAdd=name.startsWith('add-');
    const list=g._pools,base=Object.getPrototypeOf(Pool.prototype);
    assert.equal(Object.getPrototypeOf(CachedArray.prototype),base);
    assert.equal(Object.getPrototypeOf(RecyclePool.prototype),base);
    const original=g.addContainer,del=g.removeContainer,dispose=base.destroy;
    const gone=[],frames=[],labels=new Map(),retired=[];
    let modelPool,other,third,ct,depth=0,fired=0,thrown=false,inject=false;
    const tag=o=>o instanceof Pool?'P':o instanceof CachedArray?'C':'R';
    const listOrder=()=>Array.from(list,tag).join('');
    function snap(phase) {
        frames.push({phase,list:listOrder(),handles:Array.from(list,a=>Object.getOwnPropertyDescriptor(a,'_poolHandle')?.value??'accessor'),
            modelCount:root._modelPools.size,retired:retired.slice(),gone:gone.slice(),
            length:other instanceof CachedArray?other.array.length:other?.data?.length});
    }
    function unknown(label,...args){++fired;call('unknown',label,listOrder(),root._modelPools.size,...args)}
    function install(kind){
        const add=function(p){
            assert.equal(this,g);assert.equal(arguments.length,1);
            assert(p instanceof Pool || p instanceof CachedArray);
            unknown('add',tag(p),p._poolHandle);
            if(kind==='add-throw')throw x.error;
            if(kind==='add-reenter'&&!depth++){
                const c=new CachedArray(2);
                assert.equal(c._poolHandle,0);call('nested-return',listOrder());
            }
            assert.equal(original.call(this,p),undefined);
            if(kind==='add-throw-after')throw x.error;
            return 37;
        };
        if(kind==='add-getter'||kind==='add-self-delete')
            Object.defineProperty(g,'addContainer',{configurable:true,get(){
                assert.equal(this,g);unknown('lookup');
                if(kind==='add-self-delete')delete g.addContainer;
                return add;
            }});
        else if(kind==='add-prototype')Object.getPrototypeOf(g).addContainer=add;
        else if(kind==='add-push')list.push=function(p){
            assert.equal(this,list);assert.equal(arguments.length,1);unknown('push',p._poolHandle);return Array.prototype.push.call(this,p);
        };
        else if(kind==='add-inherited-handle')Object.defineProperty(Pool.prototype,'_poolHandle',{
            set(v){assert.equal(v,-1);unknown('init-setter',v);
                Object.defineProperty(this,'_poolHandle',{value:v,enumerable:true,writable:true,configurable:true})}});
        else if(kind==='add-list-get')Object.defineProperty(g,'_pools',{get(){
            assert.equal(this,g);unknown('list');return list;
        }});
        else if(kind!=='add-default')g.addContainer=add;
    }
    function take(){
        const m=root.createModel(Model);
        assert.equal(m.id,10);
        m.node=node;m.transform=node;
        ct=new Component(node,m);ct.onLoad();ct.onEnable();
        modelPool=root._modelPools.get(Model);
        assert.equal(m._attached,x.s);
        return ct;
    }
    x.setCtor(m=>x.label(m,m.id));x.setDestroy(m=>retired.push(m.id));
    function register(){
        let n=0;
        if(name.startsWith('cache')){
            other=new CachedArray(2);
            for(let i=0;i<16;i++)other.push(i);
            other.clear();
        }else{
            other=new RecyclePool(()=>n++,2,function(i){
                assert.equal(arguments.length,1);assert.equal(this,other);
                call('recycle-dtor',i,other.data.length);gone.push(i);
                if(!inject)return;
                if(name==='recycle-partial'&&i===2)throw x.error;
                if(i!==15)return;
                if(name==='recycle-next-remove'||name==='action-recycle-method'){
                    g.removeContainer=function(obj){
                        assert.equal(this,g);assert.equal(obj,other);assert.equal(arguments.length,1);
                        unknown('unregister',obj.data.length);return del.call(this,obj);
                    };
                }
                if(name==='recycle-base'||name==='action-recycle-base'){
                    base.destroy=function(){
                        assert.equal(arguments.length,0);assert.equal(this,other);
                        unknown('base',this.data.length);return dispose.call(this);
                    };
                }
                if(name==='recycle-next-tail'){
                    Object.defineProperty(third,'_poolHandle',{set(v){
                        assert.equal(this,third);unknown('tail',v);
                        Object.defineProperty(this,'_poolHandle',{value:v,writable:true});
                    },configurable:true});
                }
                if(name==='recycle-reenter'){
                    assert.equal(third.destroy(),undefined);call('reentrant-removed',listOrder());
                }
            });
            other.resize(16);other.reset();
        }
    }
    const normal=/^(cache|recycle)(-first|-repeat)?$/.test(name)||name==='add-default'||name==='recycle-reenter';
    const flight=name.startsWith('action-');
    setPhase('prepare');
    try{
        if(isAdd){
            install(name);setPhase('initial-registration');take();snap('registered');
            assert.equal(list.at(-1),modelPool);
            assert.equal(modelPool._poolHandle,name==='add-reenter'?1:0);
        }else if(normal&&name!=='recycle-reenter'){
            const first=name.endsWith('first');
            if(first)register();
            take();
            third=new CachedArray(1);
            if(!first)register();
            snap('registered');
            assert.equal(other._poolHandle,first?0:2);
            setPhase('remove-first');
            if(first) {other.destroy();assert.equal(third._poolHandle,0);assert.equal(modelPool._poolHandle,1);}
            else {modelPool.destroy();assert.equal(other._poolHandle,0);assert.equal(third._poolHandle,1);
                assert.deepEqual(retired,[1,2,3,4,5,6,7,8,9]);assert.equal(ct._model._attached,x.s);}
            snap('moved');setPhase('shared-tick');g.update(5);snap('five');
            g.update(.125);snap('shrink');
            if(!first)assert.equal(frames.at(-1).length,8);
            if(!first&&other instanceof RecyclePool)assert.deepEqual(gone,[8,9,10,11,12,13,14,15]);
            setPhase('shared-close');
            if(first)modelPool.destroy();else other.destroy();
            if(name.endsWith('repeat'))other.destroy();
            assert.equal(other._poolHandle,-1);
            if(other instanceof RecyclePool)assert.deepEqual(gone,first?
                Array.from({length:16},(_,i)=>i):[8,9,10,11,12,13,14,15,0,1,2,3,4,5,6,7]);
            third.destroy();assert.equal(list.length,0);snap('complete');
        }else{
            take();
            if(name==='action-add')install('add-wrapper');
            else {register();third=new CachedArray(2);}
            snap('ready');setPhase('callback');
            const fire=()=>{inject=true;
                if(name==='action-add')other=new CachedArray(2);
                else assert.equal(other.destroy(),undefined);
                call('returned',listOrder());
            };
            if(flight){
                x.listen(k=>{if(k==='mesh-init'&&!inject)fire()});
                ct.mesh=x.meshValue;
                assert(inject);
            }else fire();
            snap('after-callback');
        }
    }catch(e){assert.equal(e,x.error);thrown=true;call('caught-same');snap('caught')}
    assert.equal(thrown,['add-throw','add-throw-after','recycle-partial'].includes(name));
    if(name==='recycle-partial'){
        assert.deepEqual(gone,[0,1,2]);assert.equal(listOrder(),'PRC');assert.equal(other.data.length,16);
    }
    if(thrown&&isAdd){assert.equal(root._modelPools.size,0);assert.equal(listOrder(),name==='add-throw'?'':'P')}
    return {...x.summary(),frames,gone,retired,thrown,normal,fired,flight};
}
let failures=0;
for(const name of cases){
    const a={name,mode};
    try{
        for(const v of ['old','r7','r8','r9','r10'])a[v]=run(v,name,null,x=>sample(x,name));
        for(const v of ['r7','r8','r9','r10']){
            assert.equal(difference(a.old,a[v]),null);
            assert.deepEqual(a.old.frames,a[v].frames);
        }
        const z=a.r10,find=k=>z.events.findIndex(e=>e.key===k);
        const unknown=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
        const stop=find('stop'),cancel=find('cancel');
        a.order={unknown,stop,cancel,first:z.events[unknown]};
        assert(!z.live);assert.deepEqual(z.extra,[]);
        assert.equal(z.issue.length,z.finish.length);
        assert.equal(z.cancels+z.accepted.length,z.issue.length);
        if(z.normal){
            assert(z.active);assert.deepEqual(z.accepted,[0]);assert.equal(z.fired,0);
        }else if(name==='recycle-partial'){
            a.limit='User exception before super in unrelated RecyclePool; compare committed business only';
        }else{
            assert(unknown>=0,'injection missed');
            assert(stop>=0&&stop<unknown,'first unknown '+z.events[unknown].args[1]+' active; stop='+stop);
            if(z.flight){
                assert(stop<cancel&&cancel<unknown);
                assert.deepEqual(z.accepted,[0]);assert.equal(z.cancels,1);
            }
            assert(!z.events.slice(stop).some(e=>['private','accepted','issue','inspect'].includes(e.key)));
        }
        a.pass=true;
    }catch(e){a.pass=false;++failures;a.first=e.message;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(a));
}
console.log(JSON.stringify({mode,total:cases.length,failures}));
if(failures)process.exitCode=1;
