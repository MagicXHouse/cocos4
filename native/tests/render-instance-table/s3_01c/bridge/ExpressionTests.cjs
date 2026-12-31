'use strict';
// Exercise unmodified expression text or its complete assembler output.
// Native state and method boundaries are synchronous JS recorders.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const {types} = require('node:util');
const mode = process.argv[2];
assert(['Maintain','Verify'].includes(mode));
const fixtureText=fs.readFileSync(process.argv.includes('--meter')?'meter-source.js':'linked.js','utf8');
const bodies={old:fixtureText};
const attribution=JSON.parse(fs.readFileSync('versions.json','utf8'));
const sha=s=>require('node:crypto').createHash('sha256').update(s).digest('hex');
assert.equal(sha(fixtureText),attribution.sample);
for(const version of ['r5','r6','r7','r8','r9','p1','r10']){
    const path=version+'-'+mode+'.js';
    bodies[version]=fs.readFileSync(path,'utf8');
    assert.equal(sha(bodies[version]),attribution.outputs[path],path);
}
const NONE=4294967295;
const options = [
    'observed-throw','observed-switch','late-read','last-check','attached','complete','pool-only','method-switch','mid-switch','off-switch','method-throw',
    'argument-throw','arg-replaces-method','no-model','override-return','root-throw',
    ...['disable','destroy','mesh'].flatMap(p=>['throw','delete','replace'].map(s=>p+'-'+s)),
    'getScene','getScene-throw','sceneGetter','sceneGetter-read','shadow','prototype','proxy',
    'proxy-model','proxy-node','recursive','recursive-scene','detach-override',
    'add-get','add-throw','remove-get','remove-throw','remove-delete',
    'step-stop','unknown-wrapper','missing-ability','wrong-ctor','proxy-ctor','shared-pool'
];
function run(version,name,prefix,scenario,prepare) {
    const isOld=version==='old';
    let active=!isOld, live=false, phase='pin', getFactory, Component, Pool, A, B, c, serial=0;
    const error={}, ret={}, events=[], calls=[], issue=[], finish=[], accepted=[], priv=[], exposed=[];
    const cost={}, extra=[], names=new WeakMap();
    let cancels=0, trips=0, getterReads=0, invoked=0, rejected=0;
    let manager,CachedArray,RecyclePool;
    const removals=[];
    let pending, onConstruct, duringInit, atCall, onDestroy, serialModel=0;
    function mark(key,...args){events.push({phase,key,args,active});}
    function call(key,...args){calls.push([key,...args]);mark('business',key,...args);if(atCall)atCall(key)}
    function id(o){return o===null?'null':names.get(o)||'?';}
    function refs(actual,expected) {
        assert.equal(actual.length,expected.length);
        expected.forEach((v,i)=>assert.equal(actual[i],v));
    }
    function stop(reason){
        if (!active) return;
        active=false;mark('stop',reason,new Error().stack.split('\n').slice(2,9));
        if (live) {live=false;cancels++;mark('cancel');}
    }
    function count(k) {
        const rec=cost[phase] ||= {query:0,wrap:0,offQuery:0,objects:0};
        rec[k]++;
        if(!active && k==='query') rec.offQuery++;
    }
    function tripBoundary() {
        if (!prefix || events.length!==prefix.length) return;
        assert.deepEqual(events,prefix);
        trips++;mark('trigger',name);stop(name);
    }
    function running(){
        count('query');mark('query');
        if(name==='last-check')tripBoundary();
        return active;
    }
    function inspectable(...xs) {
        count('wrap');cost[phase].objects+=xs.length;
        const ok=active && xs.length>0 && xs.every(x=>x!==null &&
            (typeof x==='object'||typeof x==='function')&&!unsupported.has(x)&&!types.isProxy(x)&&!types.isModuleNamespaceObject(x));
        if(!active)extra.push('inspect');
        if(!ok) rejected++;
        mark('inspect',ok,xs.length);
        return ok;
    }
    function hit(label,...args){trips++;call(label,...args);}
    function expectStopped(){
        if((version==='r8'||version==='r9'||version==='r10')) assert(!active && !live,'unknown route accessed before stop');
    }
    const observed=new WeakSet(),unsupported=new WeakSet();
    class MapRecorder extends WeakMap {
        set(k,v) {
            if(observed.has(k)){
                mark('ownership',id(k));
                if(!active)extra.push('ownership');
            }
            return super.set(k,v);
        }
    }
    class Model {
        constructor(){this.id=++serialModel;names.set(this,A?'B':'A');observed.add(this);this._attached=null;
            if(onConstruct)onConstruct(this,manager._pools[0]);}
        _ctor(){}
        _registerListeners(){}
        initialize(){call('init',id(this));if(duringInit)duringInit(this);}
        destroy(){call('destroy',id(this));if(onDestroy)onDestroy(this);}
        get scene(){
            // First original scene read follows free. Never shadow a storage slot.
            if(pending===this){
                pending=null;
                if(!scenario){
                    // Check the committed slot on the ordinary expression fixture.
                    // Fault scenarios never probe their possibly replaced array.
                    const pool=manager._pools[0];
                    const slot=Object.getOwnPropertyDescriptor(pool._freePool,pool._nextAvail);
                    assert(slot && slot.value===this,'free stored a different object');
                    mark('stored',id(this),pool._nextAvail);
                }
                call('free',id(this));
            }
            call('scene',id(this));if(name==='late-read')tripBoundary();return this._attached;}
        get node(){return this._node;}
        set node(n){this._node=n;}
    }
    class RenderScene {
        get root(){return root;}
        addModel(m){
            assert.equal(this,s);refs(arguments,[m]);
            call('add',id(m));m._attached=this;return ret;
        }
        removeModel(m){
            assert.equal(this,s);refs(arguments,[m]);
            call('remove',id(m));m._attached=null;
            if(name==='step-stop' && phase==='test')stop('inside-remove');
            return ret;
        }
    }
    class Level {
        constructor(){this._renderSceneInternal=null;}
        get renderScene(){call('target');return this._renderSceneInternal ||= this.getRenderScene();}
        getRenderScene(){return s;}
    }
    class Node {
        constructor(){this._scene=new Level();this._sharedUint8Arr=new Uint8Array([1]);}
        get activeInHierarchy(){return true;}
        get scene(){call('parent');return this._scene;}
    }
    class Root {}
    class Info {constructor(){this.morph=null;this.minPosition=1;this.maxPosition=2}}
    class Mesh {
        static IStruct=Info;
        constructor(){this.info=new Info()}
        initialize(){call('mesh-init')}
        get struct(){return this.getStruct()}
        getStruct(){call('struct');return this.info}
    }
    class Director {
        get root(){
            call('root');
            if(phase==='test'&&name==='mid-switch')stop('in-root');
            return this._root;
        }
    }
    const s=new RenderScene(),root=new Root(),director=Object.assign(new Director(),{_root:root});
    const node=new Node(),cc={director};
    const fixture={
        cc,business:call,
        ready(k,p,g,c,r){Component=k;Pool=p;manager=g;CachedArray=c;RecyclePool=r;},
        probe(kind,p){removals.push({kind,p})},
        begin(m){call('begin',id(m));return ret;},
        end(v){assert.equal(v,ret);call('end');},
        enter(receiver,m){assert.equal(receiver,root);call('enter-root',id(m));pending=m;}
    };
    function grant(...args) {
        const [m,n,mesh,kind,lease,build,...r]=args;
        mark('issue',kind,id(m));issue.push({kind,lease,build,words:r,model:id(m)});
        if(!active)extra.push('issue');
        assert(active && !live);
        assert.equal(this,s);assert.equal(args.length,12);
        assert.equal(n,node);if(!scenario)assert.equal(m,A);
        assert(kind!==1 || mesh===meshValue);
        live=true;
        function step(label,fn,receiver,expected) {
            return function(...values){
                if(!active)extra.push('private');
                assert(live && active);
                assert.equal(this,receiver);refs(values,expected);
                mark('private',label);priv.push(label);
                Reflect.apply(fn,this,values);
                return true;
            };
        }
        return [
            step('destroy',Model.prototype.destroy,m,[]),
            step('remove',RenderScene.prototype.removeModel,s,[m]),
            step('add',RenderScene.prototype.addModel,s,[m]),
            function(ok){
                refs(arguments,[ok]);finish.push(ok);mark('finish',ok);
                if(!live || !active) return;
                if(!ok){stop('finish-failed');return;}
                live=false;accepted.push(kind);mark('accepted',kind);
                if(kind>1)return [17,0,NONE,0,0,0];
                return mesh ? [17,31,0,1,0,0] : [17,0,NONE,0,++serial,2097152];
            }
        ];
    }
    const meshValue=name==='nullMesh'?null:new Mesh();
    const ctx={fixture,jsb:{Mesh,Model,Root,Node,Scene:Level,RenderScene},WeakMap:MapRecorder,
               register(fn){getFactory=fn;}};
    const context=vm.createContext(ctx);
    if(process.argv.includes('--observe')){
        const vmObject=vm.runInContext('Object',context), own=vmObject.getOwnPropertyDescriptor;
        vmObject.getOwnPropertyDescriptor=function(o,k){
            // Only count reads under checkStorage. Never touch candidate keys
            // except through the original intrinsic. No proxy on valid storage.
            if(k==='_freePool' && new Error().stack.includes('at checkStorage '))
                cost[phase].storeChecks=(cost[phase].storeChecks||0)+1;
            return own(o,k);
        };
    }
    // Observation is inserted after verifying the unchanged package digest.
    let body=bodies[version];
    if(process.argv.includes('--observe')) {
        body=body.replace('removeContainer(pool) {',"$& fixture.probe('remove',pool);")
                 .replace(/if \(pool\._poolHandle === -1\)\s+return;/,"$& fixture.probe('commit',pool);");
        assert.equal((body.match(/fixture\.probe/g)||[]).length,2);
    }
    const install=vm.runInContext(body,context);
    if(!isOld) {
        if(!isOld) {
            if(name==='missing-ability') {
                assert.equal(install(grant,()=>stop('halt'),running),false);
                assert(!events.length);
                return {name,version,refused:true,calls:[],events,installed:false};
            }
            Object.defineProperty(install,'inspectable',{value:inspectable});
        }
        assert.equal(install(grant,()=>stop('halt'),running),true);
    }
    if(name.startsWith('boot-'))mark('installed',!isOld);
    if (prepare) prepare(fixture, error);
    getFactory().execute();
    if(fixture.moduleExports){
        [Component,Pool,manager,CachedArray,RecyclePool]=fixture.moduleExports;
        mark('module-executed',manager._pools.length);
        phase='after-execute';fixture.executeLater();
        mark('after-execute',manager._pools.length);
    }
    root._ctor();
    const summary=()=>{
        if(process.argv.includes('--meter')){
            phase='U';const u=new Pool(()=>ret,1);assert.equal(u.alloc(),ret);
            u.free(ret);assert.equal(u.alloc(),ret);call('U');
        }
        return {name,version,mode,active,live,trips,getterReads,invoked,rejected,
            cancels,extra,issue,priv,finish,accepted,calls,cost,events,exposed};
    };
    if(scenario) return scenario({Model,Component,Pool,Mesh,manager,CachedArray,RecyclePool,removals,root,node,s,meshValue,call,mark,stop,summary,
        setPhase(p){phase=p},setCtor(fn){onConstruct=fn},setInit(fn){duringInit=fn},setDestroy(fn){onDestroy=fn},
        listen(fn){atCall=fn},setA(m){A=m},label(m,n){names.set(m,n)},error,events,version});
    if(name==='pool-only'){
        const u=new Pool(()=>ret,1);
        phase='unrelated-pool';
        assert.equal(u.alloc(),ret);u.free(ret);u.freeArray([ret]);
        assert.equal(u.alloc(),ret);return summary();
    }
    let ctor=Model;
    if(name==='wrong-ctor') ctor=class Other extends Model {};
    if(name==='proxy-ctor') ctor=new Proxy(Model,{
        getOwnPropertyDescriptor(t,k){hit('descriptor-trap',String(k));return Reflect.getOwnPropertyDescriptor(t,k);},
        getPrototypeOf(t){hit('proto-trap');return Reflect.getPrototypeOf(t);}
    });
    function take(){
        const m=root.createModel(ctor);
        m.node=node;m.transform=node;
        return m;
    }
    phase='create';A=take();
    if(name==='exhaust'){
        phase='exhaust';
        for(let i=0;i<10;i++)take();
        assert.equal(serialModel,20);return summary();
    }
    if(name==='wrong-ctor'||name==='proxy-ctor'){
        if((version==='r8'||version==='r9'||version==='r10'))assert(!active && !issue.length && !trips);
        return summary();
    }
    B=new Model();B.node=node;B._attached=s;
    function component() {
        const o=new Component(node,A);
        names.set(o,'component');observed.add(o);
        o.onLoad();return o;
    }
    phase='load';c=component();
    if(!isOld)assert(active);
    const freshAttach=['late-read','last-check','getScene','getScene-throw','sceneGetter','sceneGetter-read',
        'shadow','prototype','proxy','proxy-node','proxy-model','unknown-wrapper',
        'recursive-scene','add-get','add-throw'].includes(name);
    if(!freshAttach){
        phase='attach';c.onEnable();
        if(!isOld)assert(active && accepted.length===1 && !live);
    }
    if(name==='allOff'){
        phase='test';stop('external');c.mesh=meshValue;c.onDisable();c.onDestroy();
        return summary();
    }
    if(name==='complete'||name==='nullMesh'){
        phase='rebuild';c.mesh=meshValue;
        phase='detach';c.onDisable();
        phase='detached-recycle';c.onDestroy();
        phase='reuse';assert.equal(take(),A);c=component();
        phase='again';c.onEnable();
        phase='attached-recycle';c.onDestroy();
        return summary();
    }
    if(name==='attached'){
        phase='attached-recycle';c.onDestroy();
        return summary();
    }
    phase='test';
    if(name==='shared-pool'){
        const pool=root._modelPools.get(Model);
        pool.free(B);assert.equal(pool._freePool[pool._nextAvail],B);call('free',id(B));pool.freeArray([B]);assert.equal(pool.alloc(),B);
        if((version==='r8'||version==='r9'||version==='r10'))assert(!active);
        return summary();
    }
    // Compare the instrumented business segment only, after an independently
    // verified live setup. Preserve the full history in events.
    calls.length=0;
    const rootFn=root.destroyModel;
    const setModel=(o,v)=>Object.defineProperty(o,'_model',{value:v,writable:true,configurable:true});
    const getter=(o,k,f)=>Object.defineProperty(o,k,{get:f,configurable:true});
    function argAfterLookup(){
        Object.defineProperty(c,'_model',{configurable:true,
            get(){
                hit('arg',this===c);expectStopped();
                if(name==='argument-throw')throw error;
                if(name==='arg-replaces-method'){
                    Object.defineProperty(root,'destroyModel',{value(){hit('wrong-method');}});
                }
                return B;
            },set(m){setModel(this,m);}});
    }
    if(name==='off-switch')stop('pre-existing');
    if(['method-switch','mid-switch','off-switch','method-throw','argument-throw',
        'arg-replaces-method','override-return'].includes(name)){
        getter(root,'destroyModel',function(){
            hit('method',this===root);getterReads++;expectStopped();
            if(name==='method-throw')throw error;
            argAfterLookup();
            return function(m){
                invoked++;hit('public-root',this===root,arguments.length,id(m));
                assert.equal(this,root);refs(arguments,[m]);
                Reflect.apply(rootFn,this,arguments);
                exposed.push('return-token');
                return ret;
            };
        });
    }
    if(name.startsWith('observed-')){
        let value=A;
        Object.defineProperty(c,'_model',{configurable:true,get(){
            hit('observed-input',id(value));expectStopped();return value;
        },set(m){value=m;}});
        getter(root,'destroyModel',function(){
            hit('method',this===root);expectStopped();
            if(name==='observed-throw')throw error;
            value=B;
            return function(m){
                refs(arguments,[m]);assert.equal(this,root);hit('public-root',id(m));
                return Reflect.apply(rootFn,this,arguments);
            };
        });
    }
    if(name==='no-model') setModel(c,null);
    if(name==='root-throw') getter(director,'root',function(){hit('root-throw');expectStopped();throw error;});
    if(/^(disable|destroy|mesh)-/.test(name)){
        const action=name.split('-')[1];
        if (action==='delete') Object.defineProperty(Component.prototype,'_model',{value:A,writable:true});
        Object.defineProperty(c,'_model',{configurable:true,get(){
            getterReads++;hit('read-model',getterReads);expectStopped();
            if (getterReads===1 && action==='throw')throw error;
            if (action==='delete') delete this._model;
            if (action==='replace') {setModel(this,B);return B;}
            return A;
        },set(m){setModel(this,m);}});
    }

    if(name==='unknown-wrapper')unsupported.add(node);
    if(name==='getScene'||name==='getScene-throw'){
        getter(c,'_getRenderScene',function(){
            hit('lookup-target');expectStopped();
            if(name==='getScene-throw')throw error;
            return function(){hit('target-call',this===c,arguments.length);return s;};
        });
    }
    if(name==='sceneGetter')c._sceneGetter=function(){hit('callback',this===c,arguments.length);expectStopped();return s;};
    if(name==='sceneGetter-read')getter(c,'_sceneGetter',function(){
        hit('read-callback',++getterReads);expectStopped();
        return function(){hit('callback',this===c,arguments.length);return s;};
    });
    if(name==='shadow')c._getRenderScene=c._getRenderScene;
    if(name==='prototype')Object.setPrototypeOf(c,Object.create(Object.getPrototypeOf(c)));
    const traps={
        getPrototypeOf(t){hit('proto-trap');return Reflect.getPrototypeOf(t);},
        getOwnPropertyDescriptor(t,k){hit('descriptor-trap',String(k));return Reflect.getOwnPropertyDescriptor(t,k);},
        get(t,k,receiver){hit('business-get',String(k));return Reflect.get(t,k,receiver);}
    };
    if(name==='proxy') c=new Proxy(c,traps);
    if(name==='proxy-node') c.node=new Proxy(node,traps);
    if(name==='proxy-model') {
        const m=new Proxy(A,traps);names.set(m,'A');c._model=m;
        // The old add writes scene. Forward writes without touching a descriptor.
        traps.set=(t,k,v)=>Reflect.set(t,k,v);
    }
    if(name==='recursive-scene') {
        c._sceneGetter=function(){
            hit('enter-nested');expectStopped();this._detachFromScene();hit('leave-nested');return s;
        };
    }
    if(name==='recursive'){
        const update=c._updateModels;
        let inner=false;
        c._updateModels=function(){
            hit('update',this===c,arguments.length);expectStopped();
            if(!inner){inner=true;hit('inner-enter');c.mesh=meshValue;hit('inner-return');}
            return Reflect.apply(update,this,arguments);
        };
    }
    if(name==='detach-override'){
        const fn=c._detachFromScene;
        c._detachFromScene=function(){
            hit('detach',this===c,arguments.length);expectStopped();
            Reflect.apply(fn,this,arguments);return ret;
        };
    }
    if(/^(add|remove)-/.test(name)){
        const k=name.split('-')[0]+'Model', method=s[k];
        getter(s,k,function(){
            hit('method',this===s);expectStopped();getterReads++;
            if(name.endsWith('throw') || getterReads>1)throw error;
            if(name.endsWith('delete')){delete this[k];return method;}
            return function(m){
                hit('public-scene',this===s,arguments.length,id(m));
                const result=Reflect.apply(method,this,arguments);assert.equal(result,ret);return result;
            };
        });
    }
    let thrown='none';
    try{
        if(freshAttach)c.onEnable();
        else if(name.startsWith('disable-')||name.startsWith('remove-')||name==='detach-override')c.onDisable();
        else if(name.startsWith('mesh-')||name==='recursive'||name==='step-stop')c.mesh=meshValue;
        else c.onDestroy();
    }catch(e){
        if(e!==error)throw e;
        thrown='same';call('throw-same-object');
    }
    return {...summary(),thrown};
}

function difference(a,b) {
    for(let i=0;i<Math.max(a.calls.length,b.calls.length);i++){
        const expected=a.calls[i]??'<end>', actual=b.calls[i]??'<end>';
        if(JSON.stringify(expected)!==JSON.stringify(actual))return {i,expected,actual};
    }
    return null;
}
function verify(name,old,now,before,first) {
    if(name==='missing-ability'){assert(now.refused && !now.installed && !now.events.length && !now.calls.length);return;}
    assert.deepEqual(now.extra,[],'off-state inspection or dispatch');
    assert(!now.live);
    assert.deepEqual(now.calls,old.calls,'old expression order');
    assert.deepEqual(now.exposed,old.exposed);
    assert.equal(now.thrown,old.thrown);
    const kinds=now.issue.map(x=>x.kind);
    if(['complete','attached','pool-only'].includes(name)){
        const seq=name==='complete'?[0,1,2,3,0,4]:name==='attached'?[0,4]:[];
        assert(now.active);
        assert.deepEqual(kinds,seq);assert.deepEqual(now.accepted,seq);
        assert.deepEqual(now.finish,seq.map(()=>true));assert.equal(now.cancels,0);
        const steps=name==='complete'?['add','destroy','remove','add','remove','destroy','add','remove','destroy']:
            name==='attached'?['add','remove','destroy']:[];
        assert.deepEqual(now.priv,steps);
        if(name==='complete'){
            assert.deepEqual(now.issue.map(x=>[x.lease,x.build]),[[1,1],[1,2],[1,2],[1,2],[2,1],[2,1]]);
            assert.deepEqual(now.issue.map(x=>x.words),[[0,0,NONE,0,0,0],[17,0,NONE,0,1,2097152],
                [17,31,0,1,0,0],[17,0,NONE,0,0,0],[0,0,NONE,0,0,0],[17,0,NONE,0,2,2097152]]);
        }
        for (const [i,x] of now.events.entries()) if(x.key==='issue') {
            const prev=now.events.slice(0,i).filter(e=>e.phase===x.phase);
            assert.equal(prev.at(-1).key,'query');
            if(x.args[0]===0)assert(prev.some(e=>e.key==='business'&&e.args[0]==='target'));
            else assert(!prev.some(e=>e.key==='business'));
        }
        return;
    }
    assert(!now.active,'unexpected continuing activity');
    assert.equal(now.cancels+now.accepted.length,now.issue.length);
    assert.equal(now.finish.length,now.issue.length);
    assert(!now.calls.some(([event])=>event==='descriptor-trap'||event==='proto-trap'));
    const effects=r=>r.calls.filter(([key])=>['free','remove','destroy'].includes(key));
    if(name==='late-read'||name==='last-check'){
        assert.equal(now.trips,1);
        assert.deepEqual(now.issue,[]);assert.deepEqual(now.priv,[]);
        assert.deepEqual(now.finish,[]);assert.equal(now.cancels,0);
        const hit=now.events.findIndex(x=>x.key==='trigger');
        assert.equal(now.events[hit-1].key,name==='late-read'?'business':'query');
        assert.equal(now.events[hit+1].key,'stop');
        assert.equal(now.calls.filter(e=>e[0]==='add').length,1);
    }
    if(name==='observed-throw') {
        assert.deepEqual(now.calls,[['observed-input','A'],['root'],['method',true],['throw-same-object']]);
        assert(first && before.calls.filter(x=>x[0]==='observed-input').length>1);
    }
    if(name==='observed-switch') {
        assert.deepEqual(now.calls.slice(0,5),[['observed-input','A'],['root'],['method',true],['observed-input','B'],['public-root','B']]);
        assert.equal(effects(now)[0][1],'B');assert.equal(effects(before)[0][1],'A');
    }
    if(['method-switch','mid-switch','off-switch','arg-replaces-method','override-return'].includes(name)){
        assert.deepEqual(effects(now),[['free','B'],['remove','B'],['destroy','B']]);
        assert.equal(now.getterReads,1);assert.equal(now.invoked,1);
        assert.deepEqual(now.calls.slice(0,4),[['root'],['method',true],['arg',true],['public-root',true,1,'B']]);
        assert.deepEqual(effects(before),[['free','A'],['remove','A'],['destroy','A']]);assert(first);
        assert.deepEqual(kinds,name==='off-switch'?[0]:[0,4]);
    }
    if(['method-throw','argument-throw','root-throw'].includes(name)){
        assert.equal(now.thrown,'same');assert(!effects(now).length);
        assert.equal(now.calls.filter(x=>x[0]==='arg').length,name==='argument-throw'?1:0);
    }
    if(/^(disable|destroy|mesh)-throw$/.test(name)){
        assert.equal(now.getterReads,1);assert.equal(now.thrown,'same');
        assert.equal(effects(now).length,0);
        assert(first && before.getterReads>1 && before.thrown==='none');
        assert(before.calls.some(x=>x[0]==='remove'));
    }
    if(name==='sceneGetter-read')assert.equal(now.getterReads,2);
    if(name==='step-stop')assert.deepEqual(now.priv,['add','destroy','remove']);
    if(name==='recursive')assert(now.calls.some(e=>e[0]==='inner-return'));
    if(name==='shared-pool') {
        // put once, bulk once, then beforeTake and two alloc checks after stop
        assert.deepEqual(now.priv,['add']);assert.equal(now.cost.test.offQuery,5);
        assert.deepEqual(now.calls.slice(-1),[['free','B']]);
    }
    if(name==='proxy'||name==='proxy-node'||name==='unknown-wrapper')assert(now.rejected>0);
    if(name==='no-model')assert.deepEqual(now.calls,[]);
    if(name==='detach-override')assert(now.calls.some(x=>x[0]==='detach'&&x[1]&&x[2]===0));
}
module.exports={run,difference,mode};
if(require.main===module){
let failed=0;
for(const name of options){
    const record={name,mode};
    try{
        for(const v of ['old','r5','r6','r7','r8','r9','r10']){
            let prefix;
            if((v==='r7'||v==='r8'||v==='r9'||v==='r10') && ['late-read','last-check'].includes(name)) {
                const base=run(v,name);
                assert(base.active && base.accepted.join()==='0');
                const i=base.events.findIndex(x=>x.key==='issue');
                const p=base.events.slice(0,i);
                assert.equal(p.at(-1).key,'query');
                const r=p.map(e=>e.key).lastIndexOf('business');
                assert.equal(p[r].args[0],'scene');
                assert(p.slice(0,r).some(e=>e.key==='business'&&e.args[0]==='target'));
                prefix=name==='late-read'?p.slice(0,r+1):p;
                record.control=base;
            }
            record[v]=run(v,name,prefix);
        }
        record.firstR5=difference(record.old,record.r5);
        record.firstR6=difference(record.old,record.r6);
        // r3 intentionally differs. Use the original executed r3 trace for the
        // historical negative only. r5 must now match old business as well.
        const past=JSON.parse(fs.readFileSync('r3-negatives.json','utf8'))[mode][name];
        if(name!=='missing-ability')assert.equal(record.firstR5,null);
        record.firstR7=difference(record.old,record.r7);
        if(name!=='missing-ability')assert.equal(record.firstR6,null);
        verify(name,record.old,record.r7,past.r3,past.firstR3);
        record.firstR8=difference(record.old,record.r8);
        verify(name,record.old,record.r8,past.r3,past.firstR3);
        record.firstR9=difference(record.old,record.r9);
        verify(name,record.old,record.r9,past.r3,past.firstR3);
        record.firstR10=difference(record.old,record.r10);
        verify(name,record.old,record.r10,past.r3,past.firstR3);
        record.pass=true;
    }catch(e){
        record.pass=false;record.error=String(e.stack);failed++;
        console.error('FIRST',mode,name,e);
    }
    console.log(JSON.stringify(record));
}
console.log(JSON.stringify({mode,count:options.length,failed}));
if(failed)process.exitCode=1;
}
