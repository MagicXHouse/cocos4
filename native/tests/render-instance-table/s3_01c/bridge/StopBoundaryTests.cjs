'use strict';

// Run a complete production controller. The state owner and four callback
// boundaries below are independent recorders, not a native JSB implementation.
const vm = require('node:vm');
const assert = require('node:assert/strict');
const {types} = require('node:util');
const N = 4294967295;
const fresh = [0,0,N,0,0,0], empty = [11,0,N,0,1,2097152];
const detached = [11,0,N,0,0,0];

function exercise(source, fault = '', selector = null, warm = false) {
    let active = true, phase = 'boot', fired = 0, live = false, armed = true;
    let api, c, model, scene, pool, other, otherScene, attached = null;
    const events = [], post = [], actions = [], ends = [], accepted = [], old = [];
    const ret = {}, originalError = {}, admissionError = {};
    let node;
    const price = {}, after = {}, wraps = {};
    function inspectable(...args) {
        mark('inspect',args.length);
        wraps[phase]=(wraps[phase]||0)+1;
        return active && args.length>0 && args.every(v=>v!==null &&
            (typeof v==='object'||typeof v==='function')&&!types.isProxy(v)&&!types.isModuleNamespaceObject(v));
    }
    function mark(type, value) {
        const e = {phase,type,value,active};
        events.push(e);
        if (!active && ['read','inspect','issue','private','register','grant'].includes(type)) post.push(e);
    }
    function stop(reason) {
        if (!active) return;
        const rejectedAt={pin:'pin','throw-open':'open','step-getter':'send','throw-check':'send'};
        if (rejectedAt[fault]) {
            assert.equal(phase,rejectedAt[fault]);
            assert.equal(reason,'JS-halt');
            trigger(); // Reckon the observed rejection, never the installation of a getter.
        }
        active = false;
        mark('stop',reason);
        if (live) {
            live = false;
            mark('cancel',reason); // Simulated state owner's cancellation, not a JS finish call.
        }
    }
    function trigger() {
        ++fired;
        mark('trigger',fault);
    }
    function inject(name) {
        if (name !== fault || !armed) return;
        armed = false;
        trigger();
        stop(name);
    }
    function running() {
        price[phase]=(price[phase]||0)+1;
        if (!active) after[phase]=(after[phase]||0)+1;
        mark('query',active);
        if (phase==='send' && fault==='before-send' && live &&
            events.slice(-3).map(e=>e.type).join()==='grant,query,query')
            inject('before-send'); // grant returned, no private step yet
        if (fault==='gate' && phase==='send' && armed) {
            // Match the complete successful prefix, including all observed
            // getters. No hardcoded query index or required node read count.
            const seen = events.filter(e=>e.phase==='send');
            if (seen.length===selector.length) {
                assert.deepEqual(seen,selector);
                inject('gate');
            }
        }
        return active;
    }
    function businessRead(key,value) {
        mark('old-read',key);
        if (fault==='final' && phase==='send' && armed) {
            const seen=events.filter(e=>e.phase==='send');
            if (seen.length===selector.length) {
                assert.deepEqual(seen,selector);
                inject('final');
            }
        }
        if (key==='node.scene') inject('first');
        if (key==='model.scene' && phase==='remove') inject('pool-check');
        return value;
    }
    function indirectModel() {
        trigger();
        assert(!active,'unknown accessor must see stopped state');
        if (fault==='nested-load') api.loaded(c);
        if (fault==='throw-argument') throw originalError;
        return fault==='replace'?other:model;
    }
    function forbidden() { mark('read','unexpected-getter');throw admissionError; }
    function sameArgs(receiver,args,expected,values) {
        assert.equal(receiver,expected);
        assert.equal(args.length,values.length);
        values.forEach((v,i)=>assert.equal(args[i],v));
    }
    function business(name,receiver,args,expected,values) {
        sameArgs(receiver,args,expected,values);
        old.push(name); mark('old',name);
        if (name==='add') {
            inject('dispatched');
            if (fault==='throw-public') { trigger(); throw originalError; }
            if (fault!=='replace') attached=scene;
        }
        if (name==='free') inject('pool-free');
        if (name==='remove') { attached=null; inject('pool-remove'); }
        if (name==='destroy') inject('pool-destroy');
        return ret;
    }
    class Model {
        _registerListeners(){}
        initialize(){return business('init',this,arguments,model,[]);}
        destroy(){return business('destroy',this,arguments,model,[]);}
        get node(){return businessRead('model.node',node);}
        get scene(){return businessRead('model.scene',attached);}
    }
    class Scene {
        get root(){return root;}
        addModel(m) {
            if (this===otherScene) return business('U',this,arguments,otherScene,[other]);
            return business('add',this,arguments,scene,[fault==='replace'?other:model]);
        }
        removeModel(m){return business('remove',this,arguments,scene,[model]);}
    }
    class Pool {
        alloc(){api.beforeTake(this);model=new Model();return api.created(model,Model);}
        free(m){api.beforeWrite(this,m,false);return business('free',this,arguments,pool,[model]);}
    }
    class Node {
        constructor(){ this._scene=new Level(); this._sharedUint8Arr=new Uint8Array([1]); }
        get scene(){ return businessRead('node.scene',this._scene); }
        get activeInHierarchy(){return true;}
    }
    class Level {
        constructor(){this._renderSceneInternal=null;}
        get renderScene(){ return this._renderSceneInternal ||= this.getRenderScene(); }
        getRenderScene(){return businessRead('actual-target',scene);}
    }
    class Base {
        get enabledInHierarchy(){return true;}
        _getRenderScene(){return this.node.scene.renderScene;}
    }
    class Component extends Base {
        constructor(){
            super();
            Object.assign(this,{node,_model:model,_mesh:null,_sceneGetter:null,_enabled:true});
        }
        _updateModels(){}
        _attachToScene(key){
            assert.equal(this,c);
            const op=api.receive(this,key,1);
            const target=this._getRenderScene();
            if (fault==='reenter') {
                trigger(); assert.equal(api.open(this,0),null);
            }
            api.send(op,this,2,'_detachFromScene');
            if (['argument','replace','throw-argument'].includes(fault))
                Object.defineProperty(c,'_model',{get:indirectModel});
            if (['step-getter','throw-check'].includes(fault)) {
                Object.defineProperty(c,'_mesh',{get:forbidden});
            }
            return api.change(op,target,2,this);
        }
        _detachFromScene(key){assert.equal(this,c);api.receive(this,key,2);}
    }
    class Root {destroyModel(){}}
    class Director { get root(){return this._root;} }
    const root=new Root(),cc={director:Object.assign(new Director(),{_root:root})};
    node=new Node();
    if(warm){
        for(const k of ['enabledInHierarchy','_getRenderScene'])
            Object.defineProperty(Component.prototype,k,Object.getOwnPropertyDescriptor(Base.prototype,k));
    }
    scene=new Scene(); otherScene=new Scene(); other=new Model(); pool=new Pool();
    if (warm) node._scene._renderSceneInternal=scene;
    // Record only ownership writes. No probe on a user key.
    class ObservedMap extends WeakMap {
        set(k,v) {
            if (k===c || k===model || k===other) mark('register',k===c?'component':'model');
            return super.set(k,v);
        }
    }
    const ctx = {jsb:{Root,Model,Node,Scene:Level,RenderScene:Scene},WeakMap:ObservedMap};
    assert.equal(vm.runInNewContext(source.replace('@S3_MODE@','Maintain'),ctx),
                 '2/301202/1/compiled/static/receipt6/Maintain');
    function issue(...args) {
        const kind=phase==='send'?0:4;
        mark('issue',kind);
        sameArgs(this,args,scene,[model,node,null,kind,1,1,...(kind===0?fresh:empty)]);
        if (!active) return null;
        if (fault==='denied') { trigger(); return null; }
        if (fault==='issue-throw') { trigger(); throw admissionError; }
        assert(!live);
        live=true; actions.push(kind); mark('grant',kind);
        const step=(name,fn,receiver,values)=>function(...a) {
            mark('private',name);
            sameArgs(this,a,receiver,values);
            assert(live && active);
            Reflect.apply(fn,this,a);
            return true;
        };
        const keys=[
            step('destroy',Model.prototype.destroy,model,[]),
            step('remove',Scene.prototype.removeModel,scene,[model]),
            step('add',Scene.prototype.addModel,scene,[model]),
            function(ok) {
                assert.equal(arguments.length,1);
                assert.equal(typeof ok,'boolean');
                ends.push(ok);mark('finish',ok);
                inject('finish');
                if (fault==='throw-finish') {trigger();throw admissionError;}
                if (!active || !live) return undefined;
                if (!ok) {stop('failed-action');return undefined;}
                live=false; accepted.push(kind);mark('accept',kind);
                return (kind===0?empty:detached).slice();
            }
        ];
        inject('during-issue');
        return keys;
    }
    api=ctx.controller(issue,()=>stop('JS-halt'),running,inspectable);
    phase='pin';
    if (fault==='pin') {
        Object.defineProperty(Pool.prototype,'free',{get:forbidden});
    }
    api.pin(Component,Root.prototype,Pool,cc);
    if (fault==='pin') assert(!active);
    phase='take';model=api.take(pool);
    phase='initialize';assert.equal(api.dispatchModel(model,pool),ret);
    c=new Component();
    if (['load','nested-load'].includes(fault))
        Object.defineProperty(c,'_model',{get:indirectModel});
    phase='load';api.loaded(c);
    if (fault==='throw-open') {
        Object.defineProperty(c,'_mesh',{get:forbidden});
    }
    phase='open';
    const op=api.open(c,0);
    const opened=!!op;
    assert.equal(actions.length,0,'initial attach cannot issue in open');
    if (fault==='override' || fault==='throw-method') {
        const direct=Scene.prototype.addModel;
        Object.defineProperty(scene,'addModel',{get(){
            trigger(); mark('old-read','overridden-method');
            assert(!active && !live);
            if (fault==='throw-method') throw originalError;
            return function(m){return Reflect.apply(direct,this,arguments);};
        }});
    }
    phase='send';
    let answer,thrown,ok=false;
    try {answer=api.send(op,c,1,'_attachToScene');ok=true;}
    catch(e){thrown=e;}
    finally {
        phase='finish';api.finish(op,ok);
    }
    if (fault.startsWith('throw-') && ['throw-argument','throw-method','throw-public'].includes(fault)) {
        assert.equal(thrown,originalError);
    } else {
        if (thrown) throw thrown;
        // Handwritten steps have void JS semantics. Public fallback must return its exact result.
        assert.equal(answer,events.some(e=>e.type==='private'&&e.value==='add')?undefined:ret);
    }
    if (fault==='' || fault.startsWith('pool-')) {
        assert(active && opened);
        phase='recycle';
        const recycling=api.open(c,3);
        assert(recycling);
        phase='free';assert.equal(api.free(recycling,pool,model),ret);
        phase='remove';const rm=api.remove(recycling,model);
        assert.equal(rm,events.some(e=>e.type==='private'&&e.value==='remove')?undefined:ret);
        phase='destroy';const destroyed=api.destroy(recycling,model);
        assert.equal(destroyed,events.some(e=>e.type==='private'&&e.value==='destroy')?undefined:ret);
        phase='endRecycle';api.finish(recycling,true);
    }
    if (fault==='native-U') inject('native-U');
    if (!active) {
        // Different object and scene. Only the original model argument may be read.
        const u=new Component();
        Object.defineProperty(u,'_model',{get(){return businessRead('U.model',other);}});
        phase='U-load';api.loaded(u);
        phase='U-open';assert.equal(api.open(u,0),null);
        phase='U-business';assert.equal(api.change(null,otherScene,2,u),ret);
        phase='U-later';assert.equal(api.open(u,0),null);
    }
    const count=type=>events.filter(e=>e.type===type).length;
    return {fault,active,live,fired,opened,post,actions,ends,accepted,old,
        probes:price,inspections:wraps,inspectTotal:count('inspect'),afterStop:after,total:count('query'),issues:count('issue'),
        privateSteps:events.filter(e=>e.type==='private').map(e=>e.value),
        cancelled:count('cancel'),registrations:count('register'),events};
}

function normal(z) {
    assert(z.active && !z.live && z.opened);
    assert.deepEqual(z.actions,[0,4]);
    assert.deepEqual(z.old,['init','add','free','remove','destroy']);
    assert.deepEqual(z.ends,[true,true]);
    assert.deepEqual(z.accepted,[0,4]);
    assert.deepEqual(z.privateSteps,['add','remove','destroy']);
    assert.equal(z.issues,2);
    assert.equal(z.registrations,2);
    assert.equal(z.cancelled,0);
    assert.deepEqual(z.post,[]);
}
function verify(z) {
    const f=z.fault;
    if (!f) return normal(z);
    assert.equal(z.fired,1,'missing or repeated fault');
    assert(!z.active && !z.live);
    assert.deepEqual(z.post,[],'post-stop admission/issue');
    // A premature lookup can be swallowed by admission before stop is logged.
    if(['pin','throw-open','step-getter','throw-check'].includes(f))
        assert.equal(z.events.filter(e=>e.value==='unexpected-getter').length,0,'pre-stop getter');
    const pooled=f.startsWith('pool-');
    const publicThrow=f==='throw-public';
    const lost=['pin','load','first','final','gate','reenter','nested-load','throw-open','denied','issue-throw',
        'argument','replace','throw-argument','step-getter','throw-check','override','throw-method'].includes(f);
    const denied=['denied','issue-throw'].includes(f);
    const noHandle=['pin','load','nested-load','throw-open'].includes(f);
    const ran=['dispatched','throw-public','finish','throw-finish','native-U'].includes(f);
    const afterDone=f==='native-U';
    const steps=pooled?['add']:ran?['add']:[];
    if (['pool-remove','pool-destroy'].includes(f)) steps.push('remove');
    if (f==='pool-destroy') steps.push('destroy');
    const calls=['init'];
    if (!['throw-method','throw-argument'].includes(f)) calls.push('add');
    if (pooled) calls.push('free','remove','destroy');
    calls.push('U');
    assert.deepEqual(z.old,calls,'business order');
    assert.equal(z.opened,!noHandle);
    assert.equal(z.issues,pooled?2:lost&&!denied?0:1);
    assert.deepEqual(z.actions,pooled?[0,4]:lost?[]:[0]);
    assert.deepEqual(z.privateSteps,steps);
    assert.equal(z.cancelled,lost||afterDone?0:1);
    assert.deepEqual(z.ends,pooled?[true,true]:lost?[]:[!(publicThrow||f==='during-issue')]);
    assert.deepEqual(z.accepted,pooled||afterDone?[0]:[]);
    assert.equal(z.registrations,f==='pin'?0:['load','nested-load'].includes(f)?1:2);
    const ev=z.events, stop=ev.findIndex(x=>x.type==='stop');
    assert(stop>=0);
    assert.equal(ev.filter(x=>x.type==='stop').length,1);
    if (z.cancelled) assert.equal(ev[stop+1].type,'cancel');
    if (f==='during-issue') assert.deepEqual(ev.slice(stop).filter(e=>e.type!=='query').slice(0,3).map(x=>x.type),
                                             ['stop','cancel','finish']);
    if (f==='override' || f==='throw-method') {
        assert(ev.findIndex(x=>x.value==='overridden-method')>stop);
        assert.equal(ev.filter(x=>x.value==='overridden-method').length,1);
    }
    const reads=ev.filter(x=>x.type==='old-read').map(x=>x.value);
    const expected=['node.scene','actual-target'];
    if (f==='override'||f==='throw-method') expected.push('overridden-method');
    if (pooled) expected.push('model.scene');
    expected.push('U.model');
    if (['load','nested-load'].includes(f)) assert.equal(ev[stop].phase,'load');
    if (['argument','replace','throw-argument','step-getter','throw-check'].includes(f))
        assert.equal(ev[stop].phase,'send');
    if (f==='before-send') assert(ev.findIndex(e=>e.type==='grant')<stop && stop<ev.findIndex(e=>e.value==='add'));
    if (['load','nested-load','argument','replace','throw-argument'].includes(f))
        assert(stop<ev.findIndex(e=>e.type==='trigger'));
    assert.deepEqual(reads,expected);
    assert.deepEqual(ev.filter(e=>e.phase.startsWith('U-')&&e.type!=='query').map(e=>e.value),['U.model','U']);
    if (f==='gate' || f==='final') {
        const i=ev.findIndex(e=>e.type==='trigger');
        assert.equal(ev[i-1].type,f==='gate'?'query':'old-read');
        assert.equal(ev[i].phase,'send');
        assert.equal(ev[i+1].type,'stop');
    }
}

module.exports = function boundary(src, scenario) {
    const control=exercise(src);
    normal(control);
    const opening=control.events.filter(x=>x.phase==='send');
    const grant=opening.findIndex(x=>x.type==='issue');
    const prefix=opening.slice(0,grant);
    const read=prefix.map(x=>x.type).lastIndexOf('old-read');
    const gate=prefix.map(x=>x.type).lastIndexOf('query');
    assert(grant>0 && read>=0 && gate>=0);
    console.log(JSON.stringify({control,opening,lastRead:prefix[read],gate,grant}));
    if (scenario==='profile') {
        const cached=exercise(src,'',null,true);
        normal(cached);
        console.log(JSON.stringify({cached}));
        return;
    }
    const allowed=['first','load','final','gate','pin','during-issue','denied','issue-throw',
        'before-send','dispatched','step-getter','argument','override','finish','pool-check',
        'pool-free','pool-remove','pool-destroy','throw-open','throw-check','throw-argument',
        'throw-finish','throw-method','throw-public','replace','reenter','nested-load','native-U'];
    assert(allowed.includes(scenario));
    assert.equal(prefix[read].value,'actual-target');
    assert(!control.events.some(e=>e.phase==='open'&&e.type==='issue'));
    const selector=prefix.slice(0,1+(scenario==='gate'?gate:read));
    const result=exercise(src,scenario,selector);
    console.log(JSON.stringify(result));
    verify(result);
    assert(gate>read && gate===grant-1,'user access after last authoritative check');
    assert.deepEqual(opening.slice(gate,grant+1).map(e=>e.type),['query','issue']);
};
