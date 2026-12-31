'use strict';
// Exercise the full, unextracted controller. Public methods and the four private
// callbacks below are recording boundaries, not an engine or a native binding.
const fs = require('fs');
const vm = require('vm');
const check = require('assert/strict');
const src = fs.readFileSync(process.argv[2], 'utf8');
const scenario = process.argv[3];
const {types} = require('node:util');
const N = 4294967295, initial = [0,0,N,0,0,0], detached = [17,0,N,0,0,0];
const special = [17,0,N,0,1,2097152], stat = [17,31,0,1,0,0];
const marker = {}, failure = {};
let passed = 0;
function test(name, fn) {
    try {
        fn();
        console.log('PASS', name);
        passed++;
    } catch (e) {
        console.error('FIRST', name, e);
        process.exitCode = 1;
        throw e;
    }
}
function setup(policy = {}, mode = 'Maintain') {
    let ctrl, model, pool, component, scene;
    const t = {active:true, log:[], issue:[], business:[], callbacks:[], ends:[], keys:[], stops:0};
    function halt() { t.active = false; t.stops++; t.log.push('stop'); }
    function business(receiver, name, args) {
        t.business.push([name,receiver,...args]);
        t.log.push(name);
        if (policy.throw === name) throw failure;
        if (policy.during === name) halt();
        if (name === 'add') args[0].scene = receiver;
        if (name === 'remove') args[0].scene = null;
        return policy.returns ? marker : undefined;
    }
    class Node {
        constructor(s) { this._scene=s; this._sharedUint8Arr=new Uint8Array([1]); }
        get scene(){ return this._scene; }
        get activeInHierarchy(){ return !!(this._sharedUint8Arr[0]&1); }
    }
    class Scene {
        getRenderScene(){ return scene; }
        get renderScene(){ return this._renderSceneInternal ||= this.getRenderScene(); }
    }
    class Director { get root(){ return this._root; } }
    class Model {
        get scene(){ return this._scene; }
        set scene(v){ this._scene=v; }
        get node(){ return this._node; }
        set node(v){ this._node=v; }
        _registerListeners(){}
        initialize(){ return business(this,'initialize',Array.from(arguments)); }
        destroy(){ return business(this,'destroy',Array.from(arguments)); }
    }
    class RenderScene {
        get root(){ return root; }
        addModel(m){ return business(this,'add',Array.from(arguments)); }
        removeModel(m){ return business(this,'remove',Array.from(arguments)); }
    }
    class Pool {
        alloc(){ ctrl.beforeTake(this); return this.saved || ctrl.created(new Model(),Model); }
        free(m){ ctrl.beforeWrite(this,m,false); this.saved=m; return business(this,'free',Array.from(arguments)); }
    }
    function recv(o,k,i) {
        t.keys.push(k);
        const op = ctrl.receive(o,k,i);
        if (policy.double === i) check.equal(ctrl.receive(o,k,i),null);
        return op;
    }
    class MR {
        constructor(){this._sceneGetter=null; this._enabled=true;}
        get enabledInHierarchy(){return this._enabled && this.node.activeInHierarchy;}
        _getRenderScene(){return this._sceneGetter ? this._sceneGetter() : this.node.scene.renderScene;}
        _updateModels(key) { return ctrl.destroy(recv(this,key,0),this._model); }
        _attachToScene(key) {
            const op = recv(this,key,1);
            const target=this._getRenderScene();
            if (this._model.scene) ctrl.send(op,this,2,'_detachFromScene');
            return ctrl.change(op,target,2,this);
        }
        _detachFromScene(key) {
            const op = recv(this,key,2);
            if (this._model.scene) return ctrl.change(op,this._model.scene,1,this);
        }
    }
    class Root {
        destroyModel(m,key) {
            const op = recv(this,key,3);
            ctrl.free(op,pool,m);
            if (ctrl.attached(op,m)) ctrl.remove(op,m);
            return ctrl.destroy(op,m);
        }
    }
    const root = new Root();
    const cc={director:Object.assign(new Director(),{_root:root})};
    const context = {jsb:{Root,Model,RenderScene,Node,Scene}};
    if (policy.noListener) delete Model.prototype._registerListeners;
    const js = src.replace('@S3_MODE@',mode);
    const peer = vm.runInNewContext(js,context);
    check.equal(peer,policy.noListener ? '' : '2/301202/1/compiled/static/receipt6/'+mode);
    function issue(...args) {
        t.log.push('issue');
        t.issue.push([this,...args]);
        if (!t.active) { t.log.push('issue-after-stop'); return null; }
        if (policy.noAction) return null;
        if (policy.issueThrows) throw failure;
        if (policy.reenter) { policy.reenter=false; check.equal(ctrl.open(component,0),null); }
        function dispatch(i,fn) {
            return function(...argv) {
                t.callbacks.push([i,this,...argv]);
                t.log.push('cb'+i);
                if (!t.active || policy.reject === i) return false;
                Reflect.apply(fn,this,argv);
                return true; // Native reports the public operation has already run.
            };
        }
        return [
            dispatch(0,Model.prototype.destroy),
            dispatch(1,RenderScene.prototype.removeModel),
            dispatch(2,RenderScene.prototype.addModel),
            function(ok) {
                t.ends.push(Array.from(arguments));
                t.log.push('finish'+Number(ok));
                if (policy.finishThrows) throw failure;
                return policy.receipt ? policy.receipt() : args[3]>=2 ? detached.slice()
                    : args[2] ? stat.slice() : special.slice();
            }
        ].slice(0,policy.callbackCount === undefined ? 4 : policy.callbackCount);
    }
    function inspectable(...objects) {
        return t.active && objects.length>0 && objects.every(o=>o!==null &&
            (typeof o==='object'||typeof o==='function') && !types.isProxy(o) && !types.isModuleNamespaceObject(o));
    }
    ctrl = context.controller(issue,halt,()=>t.active,inspectable);
    ctrl.pin(MR,Root.prototype,Pool,cc);
    pool = new Pool();
    scene = new RenderScene();
    const node = new Node(Object.assign(new Scene(),{_renderSceneInternal:null}));
    model = ctrl.take(pool);
    model.node=node; model.scene=null;
    check.equal(ctrl.dispatchModel(model,pool),policy.returns ? marker : undefined);
    check.deepEqual(t.business,[['initialize',model]]);
    component = Object.assign(new MR(),{_model:model,node,_mesh:null});
    if (!policy.notLoaded) ctrl.loaded(component);
    check(t.active);
    t.business.length=0; t.log.length=0;
    function step(kind,mesh) {
        const op = ctrl.open(component,kind,mesh);
        let ok=false;
        try {
            if (kind===1) {
                component._mesh=mesh;
                ctrl.send(op,component,0,'_updateModels');
            }
            const result = kind<2 ? ctrl.send(op,component,1,'_attachToScene')
                : kind===2 ? ctrl.send(op,component,2,'_detachFromScene')
                : ctrl.recycle(op,cc,component);
            ok=true;
            return result;
        } finally { ctrl.finish(op,ok); }
    }
    return Object.assign(t,{ctrl,model,node,component,pool,scene,root,step,halt,MR,RenderScene,Pool});
}
function checkIssue(t,i,mesh,k,lease,build,receipt) {
    const args = t.issue[i];
    check.equal(args.length,13); // receiver plus twelve actual arguments
    check.equal(args[0],t.scene); check.equal(args[1],t.model);
    check.equal(args[2],t.node); check.equal(args[3],mesh);
    check.deepEqual(args.slice(4),[k,lease,build,...receipt]);
}
function oneAdd(t) {
    check.equal(t.business.length,1);
    check.deepEqual(t.business[0],['add',t.scene,t.model]);
    check.equal(t.business[0][1],t.scene); check.equal(t.business[0][2],t.model);
}

function lifecycle() {
    for (const mode of ['Verify','Maintain']) test(mode+' empty attach -> rebuild -> detach -> recycle -> reuse',()=>{
        const t=setup({},mode), mesh={id:3};
        const {ctrl,component:c,model:m,scene:s,pool:p}=t;
        const props=[Object.keys(m),Object.keys(c)];
        check.equal(t.step(0),undefined);
        checkIssue(t,0,null,0,1,1,initial);
        check.equal(t.step(1,mesh),undefined);
        checkIssue(t,1,mesh,1,1,2,special);
        check.deepEqual(t.callbacks,[[2,s,m],[0,m],[1,s,m],[2,s,m]]);
        check.deepEqual(t.log,['issue','cb2','add','finish1','issue','cb0','destroy','cb1','remove','cb2','add','finish1']);
        check.deepEqual([Object.keys(m),Object.keys(c)],props);
        check.equal(t.step(2),undefined);
        checkIssue(t,2,mesh,2,1,2,stat);
        check.equal(t.step(3),undefined);
        checkIssue(t,3,mesh,3,1,2,detached);
        check.deepEqual(t.business,[['add',s,m],['destroy',m],['remove',s,m],['add',s,m],
            ['remove',s,m],['free',p,m],['destroy',m]]);
        check.deepEqual(t.ends,[[true],[true],[true],[true]]);
        check.equal(ctrl.take(p),m);
        ctrl.dispatchModel(m,p);
        const next = Object.assign(new t.MR(),{node:t.node,_mesh:null,_model:m});
        ctrl.loaded(next);
        const op=ctrl.open(next,0);
        check.equal(t.issue.length,4);
        ctrl.send(op,next,1,'_attachToScene');
        checkIssue(t,4,null,0,2,1,initial);
        ctrl.finish(op,true);
        check(t.active);
        check.equal(ctrl.open(c,0),null);
        check(!t.active && t.issue.length===5);
        console.log(mode,JSON.stringify(t.issue.map(fields=>fields.slice(4))),t.log.join('/'));
    });
    test('same address and kind: receipts rotate',()=>{
        const p={}, t=setup(p);
        t.step(0); t.step(2);
        checkIssue(t,1,null,2,1,1,special);
        const newer=[17,0,N,0,2,2097152];
        p.receipt=()=>newer.slice();
        t.step(0);
        checkIssue(t,2,null,0,1,1,detached);
        delete p.receipt;
        t.step(3);
        checkIssue(t,3,null,4,1,1,newer);
        check.deepEqual(t.business.slice(-3),[['free',t.pool,t.model],['remove',t.scene,t.model],['destroy',t.model]]);
        check(t.active);
    });
    test('actual peer needs listener',()=>setup({noListener:true}));
    test('another component cannot claim a live model',()=>{
        const t=setup();
        t.ctrl.loaded(Object.assign(new t.MR(),t.component));
        check(!t.active); t.step(0); oneAdd(t); check(!t.issue.length);
    });
    test('another pool cannot redispatch',()=>{
        const t=setup();
        t.step(0); t.step(3);
        t.ctrl.dispatchModel(t.model,new t.Pool());
        check(!t.active); check.deepEqual(t.business.slice(-1),[['initialize',t.model]]);
    });
    test('duplicate attach rejected, original call still runs once',()=>{
        const t=setup(); t.step(0); t.step(0);
        check(!t.active && t.issue.length===1);
        check.deepEqual(t.business.map(x=>x[0]),['add','remove','add']);
    });
    test('copied component with identical own fields',()=>{
        const t=setup();
        check.equal(t.ctrl.open(Object.assign(new t.MR(),t.component),0),null);
        check(!t.active && !t.issue.length);
    });
    test('premature detach before first grant',()=>{
        const t=setup();
        t.step(2); check(!t.active && !t.issue.length && !t.business.length);
    });
    test('wrong scene: original receiver only',()=>{
        const t=setup({returns:true}), s=new t.RenderScene();
        // A detach grant is tied to its original scene. An initial attach has no target yet.
        t.step(0);
        const op=t.ctrl.open(t.component,2);
        checkIssue(t,1,null,2,1,1,special);
        t.business.length=t.callbacks.length=0;
        check.equal(t.ctrl.change(op,s,1,t.component),marker);
        check.equal(t.business.length,1); check.equal(t.business[0][1],s);
        check.equal(t.business[0][2],t.model);
        t.ctrl.finish(op,false);
        check(!t.active && !t.callbacks.length);
    });
    test('transfer to wrong receiver',()=>{
        const t=setup({returns:true}), op=t.ctrl.open(t.component,0);
        const wrong=Object.assign(new t.MR(),t.component);
        // Change uses the receiver captured when issuing the action.
        check.equal(t.ctrl.change(op,t.scene,2,wrong),marker);
        check(!t.active && !t.callbacks.length); oneAdd(t);
    });
    test('finished grant cannot call again',()=>{
        const t=setup(), op=t.ctrl.open(t.component,0);
        t.ctrl.send(op,t.component,1,'_attachToScene');
        t.ctrl.finish(op,true); t.ctrl.finish(op,true);
        check.equal(t.ends.length,1);
        t.ctrl.change(op,t.scene,2,t.component);
        check(!t.active && t.callbacks.length===1 && t.business.length===2);
    });
    test('old transfer key cannot be replayed',()=>{
        const t=setup(); t.step(0); check(t.active);
        check.equal(t.ctrl.receive(t.component,t.keys[0],1),null);
        check(!t.active); oneAdd(t);
    });
    for (const policy of [{double:1},{reenter:true},{issueThrows:true},{noAction:true},{callbackCount:3},{reject:2}]) {
        test('undispatched '+JSON.stringify(policy),()=>{
            const t=setup({...policy,returns:true});
            check.equal(t.step(0),marker); oneAdd(t);
            check(!t.active); check.equal(t.issue.length,policy.double===1?0:1);
        });
    }
    test('stop after dispatch, no second add',()=>{
        const t=setup({during:'add'});
        t.step(0); oneAdd(t);
        check(!t.active && t.callbacks.length===1);
        check.deepEqual(t.log,['issue','cb2','add','stop','finish1']);
    });
    for (const during of ['destroy','remove']) test('stop after '+during,()=>{
        const t=setup({during}); t.step(0); t.step(1,{});
        check(!t.active);
        check.deepEqual(t.business.map(x=>x[0]),['add','destroy','remove','add']);
        check.deepEqual(t.callbacks.map(x=>x[0]),during==='destroy'?[2,0]:[2,0,1]);
    });
    for (const reject of [0,1]) test('rejected private dispatch '+reject,()=>{
        const t=setup({reject,returns:true});
        t.step(0); check.equal(t.step(1,{}),marker);
        check(!t.active);
        check.deepEqual(t.business.map(x=>x[0]),['add','destroy','remove','add']);
        check.deepEqual(t.callbacks.map(x=>x[0]),reject===0?[2,0]:[2,0,1]);
    });
    test('already stopped, no extra property read or issue',()=>{
        const t=setup({returns:true}); t.halt();
        let extra=0;
        Object.defineProperty(t.component,'_mesh',{get(){ extra++; return t.node; }});
        check.equal(t.step(0),marker); oneAdd(t);
        check(!extra && !t.issue.length && !t.callbacks.length);
    });
    test('getter stops during actual model argument evaluation',()=>{
        const t=setup({returns:true}), op=t.ctrl.open(t.component,0); let reads=0;
        Object.defineProperty(t.component,'_model',{get(){ reads++; t.halt(); return t.model; }});
        check.equal(t.ctrl.change(op,t.scene,2,t.component),marker);
        oneAdd(t); check.equal(reads,1); check(!t.callbacks.length);
    });
    test('throwing getter on original public method',()=>{
        const t=setup(); let reads=0;
        Object.defineProperty(t.scene,'addModel',{get(){ reads++; throw failure; }});
        check.throws(()=>t.step(0),e=>e===failure);
        check.equal(reads,1); check(!t.active && !t.callbacks.length && !t.business.length);
        check.deepEqual(t.ends,[]); check.equal(t.issue.length,0);
        // Repeat with an issued detach action. The same exception must close it once.
        const d=setup();d.step(0);
        Object.defineProperty(d.scene,'removeModel',{get(){reads++;throw failure;}});
        check.throws(()=>d.step(2),e=>e===failure);
        check.equal(reads,2);check.deepEqual(d.ends,[[true],[false]]);
        check(!d.active && d.callbacks.length===1);oneAdd(d);
        const u=setup({returns:true});u.step(0);
        const original=u.root.destroyModel;
        let looked=0;
        Object.defineProperty(u.root,'destroyModel',{get(){
            check(!u.active);
            looked++;
            return function(m){
                check.equal(this,u.root);check.equal(arguments.length,1);check.equal(m,u.model);
                return Reflect.apply(original,this,arguments);
            };
        }});
        check.equal(u.step(3),marker);
        check.equal(looked,1);check.equal(u.callbacks.length,1);
        check.deepEqual(u.business.map(x=>x[0]),['add','free','remove','destroy']);
    });
    test('bookkeeping getter exception',()=>{
        const t=setup({returns:true});
        let reads=0;
        Object.defineProperty(t.component,'_mesh',{get(){ reads++; throw failure; }});
        check.equal(t.step(0),marker); oneAdd(t); check(!t.active && !t.issue.length);
        check.equal(reads,0);
    });
    for (const policy of [{throw:'add'},{throw:'add',reject:2},{throw:'add',finishThrows:true}]) {
        test('original exception survives '+JSON.stringify(policy),()=>{
            const t=setup(policy);
            check.throws(()=>t.step(0),e=>e===failure);
            oneAdd(t); check.deepEqual(t.ends,[[false]]); check(!t.active);
        });
    }
    test('finish throws, public add not retried',()=>{
        const t=setup({finishThrows:true}); t.step(0); oneAdd(t); check(!t.active);
    });
}

function receipts() {
    const invalid = [
        ['old4',special.slice(0,4)],['short',special.slice(0,5)],['long',[...special,0]],
        ['typed',new Uint32Array(special)],['null',null],['special-zero',detached],
        ['static-numbered',[17,31,1,1,5,0]],['zero-life',[0,0,N,0,1,0]],
        ['bad-empty-slot',[17,0,1,0,1,0]],['bad-empty-gen',[17,0,N,1,1,0]],
        ['bad-static-slot',[17,31,N,1,0,0]],['bad-static-gen',[17,31,0,0,0,0]]
    ];
    for(let i=0;i<6;++i) {
        for(const x of [-0,-1,0.25,NaN,Infinity,-Infinity,N+1,'1',true,1n,undefined]) {
            const r=special.slice(); r[i]=x;
            invalid.push(['word'+i+'-'+typeof x+'-'+(Object.is(x,-0)?'-0':String(x)),r]);
        }
        const sparse=special.slice(); delete sparse[i];
        invalid.push(['hole'+i,sparse]);
        const getter=special.slice();
        Object.defineProperty(getter,i,{get(){throw failure;}});
        invalid.push(['getter'+i,getter]);
    }
    for(const [name,r] of invalid) test(name,()=>{
        const t=setup({receipt:()=>r});
        t.step(0); oneAdd(t); check(!t.active);
        check.equal(t.ctrl.open(t.component,1,{}),null);
        check.equal(t.issue.length,1);
    });
    for(const words of [[1,0],[N,0],[0,1],[1,1],[N,2097151],[0,2097152],[1,2097152],[N,N]]) {
        test('pass unchanged '+words.join('/'),()=>{
            const r=[17,0,N,0,...words], t=setup({receipt:()=>r});
            t.step(0);
            const mesh={},op=t.ctrl.open(t.component,1,mesh);
            check(op && t.active); checkIssue(t,1,mesh,1,1,2,r);
            t.ctrl.finish(op,false); check(!t.active);
        });
    }
    for(const r of [initial,special,stat]) test('bad exit '+r.join('/'),()=>{
        const p={}, t=setup(p);
        t.step(0); p.receipt=()=>r;
        t.step(2); check(!t.active); check.equal(t.issue.length,2);
    });
}

if(scenario==='lifecycle') lifecycle();
else if(scenario==='receipts') receipts();
else test('stop-'+scenario,()=>require('./StopBoundaryTests.cjs')(src,scenario));
console.log('TOTAL PASS',passed);
