'use strict';
const {run,mode,difference}=require('./ExpressionTests.cjs');
const assert=require('node:assert/strict');
const cases=['cache-handle','recycle-handle','base-handle-throw','object-handle','handle-reenter','handle-short',
    'push-get','push-proto','push-throw-after','append-slot','append-throw','list-clone','list-proxy','length',
    'manager-proxy','add-get-throw','cache-late','cache-home-proxy','recycle-throw','recycle-get','recycle-home-proxy',
    'recycle-base-reenter','ordinary-nested','cache-ctor-parent','recycle-ctor-parent','handle-prototype-proxy'];
function scenario(x,name) {
    const {Pool,manager:g,Component,node,Model,root,call,CachedArray:C,RecyclePool:R}=x;
    const list=g._pools,parent=Object.getPrototypeOf(Pool.prototype),obj=Object.getPrototypeOf(parent);
    const arr=Object.getPrototypeOf(list),push=arr.push,remove=parent.destroy;
    let count=0,fail=null,subject,again=false,phase='join',other;
    const unknown=(...args)=>{count++;call('unknown',phase,...args)};
    const define=(o,k,desc)=>Object.defineProperty(o,k,{configurable:true,...desc});
    const proxy=(target,key)=>new Proxy(target,{
        get(t,k,r){if(k===key)unknown('get',k);return Reflect.get(t,k,r)},
        getOwnPropertyDescriptor(t,k){unknown('descriptor',String(k));return Reflect.getOwnPropertyDescriptor(t,k)},
        getPrototypeOf(t){unknown('prototype');return Reflect.getPrototypeOf(t)}
    });
    function add(){
        const m=root.createModel(Model);
        m.node=node;m.transform=node;
        const o=new Component(node,m);o.onLoad();o.onEnable();
        assert.equal(m._attached,x.s);
    }
    const isCache=name.startsWith('cache-'),isRecycle=name.startsWith('recycle-');
    const closes=/late$|home-proxy$|recycle-(throw|get|base-reenter)$/.test(name);
    const cleanup=()=>{
        if(name.endsWith('home-proxy'))Object.setPrototypeOf((isCache?C:R).prototype,proxy(parent,'destroy'));
        else if(name==='recycle-get')define(parent,'destroy',{get(){
            assert.equal(this,subject);unknown('dispose-get');return remove}});
        else parent.destroy=function(){
            assert.equal(this,subject);assert.equal(arguments.length,0);unknown('destroy',this.data?.length ?? this.array.length);
            if(name==='recycle-throw')throw x.error;
            if(name==='recycle-base-reenter')add();
            return remove.call(this);
        };
    };
    if(x.version!=='old')assert(x.summary().active);
    x.setPhase('subject');
    if(!closes){
        if(name.includes('handle')&&name!=='handle-prototype-proxy'){
            const target=name==='object-handle'?obj:name==='base-handle-throw'?parent:isCache?C.prototype:isRecycle?R.prototype:Pool.prototype;
            define(target,'_poolHandle',{set(v){
                unknown('initial-write',v);assert.equal(arguments.length,1);
                if(name==='base-handle-throw')throw x.error;
                if(name==='handle-short')return;
                assert.equal(v,-1);
                define(this,'_poolHandle',{value:v,writable:true});
                if(name==='handle-reenter'&&!again){again=true;other=new C(1)}
            }});
        }
        if(name==='push-get')define(list,'push',{get(){assert.equal(this,list);unknown('push-read');return push}});
        if(name==='push-proto'||name==='push-throw-after'){
            arr.push=function(item){
                if(this!==list)return Reflect.apply(push,this,arguments);
                unknown('push',item._poolHandle);assert.equal(arguments.length,1);
                const n=Reflect.apply(push,this,arguments);
                if(name==='push-throw-after')throw x.error;
                return n;
            };
        }
        if(name.startsWith('append-'))define(arr,'0',{set(v){
            if(this===list){unknown('index',v._poolHandle);if(name==='append-throw')throw x.error;}
            define(this,'0',{value:v,enumerable:true,writable:true});
        }});
        if(name==='list-clone')g._pools=list.slice();
        if(name==='list-proxy')g._pools=proxy(list,'length');
        if(name==='length')defineLength();
        function defineLength(){Object.defineProperty(list,'length',{writable:false})}
        if(name==='manager-proxy')Object.setPrototypeOf(g,proxy(Object.getPrototypeOf(g),'addContainer'));
        if(name==='add-get-throw')define(g,'addContainer',{get(){assert.equal(this,g);unknown('add');throw x.error}});
        if(name.endsWith('ctor-parent')||name==='handle-prototype-proxy'){
            const ctor=isCache?C:isRecycle?R:Pool;
            const middle=Object.create(parent);
            define(middle,'_poolHandle',{set(v){
                unknown('replaced-parent',v);define(this,'_poolHandle',{value:v,writable:true});
            }});
            Object.setPrototypeOf(ctor.prototype,name==='handle-prototype-proxy'?proxy(middle,'_poolHandle'):middle);
        }
    }
    try{
        if(isCache)subject=new C(2);
        else if(isRecycle)subject=new R(()=>({i:++countObjects}),2,function(m){
            assert.equal(subject,this);assert.equal(arguments.length,1);call('dtor',m.i);
            if(m.i===2&&closes)cleanup();
        });
        else if(name==='ordinary-nested'){
            subject=new R(()=>new C(4),2);
            assert.deepEqual(Array.from(list,p=>p._poolHandle),[0,1,2]);
            subject.destroy();assert.deepEqual(Array.from(list,p=>p._poolHandle),[0,1]);add();
        }else add();
        if(closes){
            phase='close';x.setPhase('close');
            if(isCache){
                const store=subject.array;
                subject.array=new Proxy(store,{set(t,k,v){
                    assert.equal(k,'length');assert.equal(v,0);
                    const ok=Reflect.set(t,k,v);call('committed-clear',t.length);cleanup();return ok;
                }});
            }
            assert.equal(subject.destroy(),undefined);
        }
        call('return');
    }catch(err){if(err===x.error)fail='same';else{assert.equal(err.name,'TypeError');fail=err.name}call('caught',fail)}
    const after={length:list.length,slots:Array.from(list,o=>Object.getOwnPropertyDescriptor(o,'_poolHandle')?.value??'absent'),
        size:root._modelPools.size,actual:g._pools===list?'original':'alternate',
        remaining:closes?(isCache?subject.array.length:subject.data.length):null};
    if(name==='push-throw-after')assert.equal(list.length,1);
    if(name==='append-throw')assert.equal(list.length,0);
    if(closes)assert.equal(after.remaining,0);
    return {...x.summary(),count,after,fail};
}
let countObjects,failed=0;
for(const name of cases){
    const a={mode,name};
    try{
        for(const v of ['old','r8','r9','r10']){
            countObjects=0;
            a[v]=run(v,name,null,x=>scenario(x,name));
            assert.equal(difference(a.old,a[v]),null);assert.deepEqual(a.old.after,a[v].after);
        }
        const z=a.r10;
        const stop=z.events.findIndex(e=>e.key==='stop');
        const hit=z.events.findIndex(e=>e.key==='business'&&e.args[0]==='unknown');
        a.order={stop,hit};
        assert(!z.live);assert.deepEqual(z.extra,[]);
        if(name==='ordinary-nested'){
            assert(z.active);assert.deepEqual(z.accepted,[0]);assert.equal(z.count,0);
        }else{
            if(!['length','list-clone'].includes(name))assert(hit>=0,'hook missed');
            assert(stop>=0 && (hit<0||stop<hit),'late stop');
            assert.deepEqual(z.issue,[]);assert.equal(z.cancels,0);
            assert(!z.events.slice(stop).some(e=>['inspect','private','issue','ownership'].includes(e.key)));
        }
        a.pass=true;
    }catch(e){a.pass=false;a.first=e.message;failed++;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(a));
}
console.log(JSON.stringify({mode,total:cases.length,failed}));
if(failed)process.exitCode=1;
