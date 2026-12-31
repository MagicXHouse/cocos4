// Evaluated privately from the pinned package before the first business script.
// Assembly fixes the requested package mode. Native independently checks it.
(function () {
    const p = jsb.RenderScene.prototype;
    return typeof jsb.Root === 'function' && typeof jsb.Model === 'function' &&
        typeof p.addModel === 'function' && typeof p.removeModel === 'function' &&
        !!Object.getOwnPropertyDescriptor(p, 'root') && typeof jsb.Model.prototype._registerListeners === 'function'
        ? '2/301202/1/compiled/static/receipt6/@S3_MODE@' : '';
})();
// END S3 PEER
// Private state of the exact paired module. No instance information on public wrappers.
function controller(issue, halt, running, inspectable) {
    const apply = Reflect.apply, own = Object.getOwnPropertyDescriptor, proto = Object.getPrototypeOf;
    const identity = new WeakMap(), registered = new WeakMap(), transfers = new WeakMap();
    let dispatch = 0, mr, base, modelProto, types;
    const array = Array.isArray, integer = Number.isInteger, same = Object.is, freeze = Object.freeze;
    const none = 0xffffffff;
    function stop() { if (running()) halt(); }
    function valid(r, attached) {
        if (!array(r) || r.length !== 6) return false;
        for (let i = 0; i < 6; ++i) {
            const d = own(r, i);
            if (!d || !integer(d.value) || same(d.value, -0) || d.value < 0 || d.value > none) return false;
        }
        const empty = !r[1] && r[2] === none && !r[3];
        const numbered = r[4] !== 0 || r[5] !== 0;
        if (!attached) return empty && !numbered;
        return !!r[0] && (empty ? numbered : !!r[1] && r[2] !== none && !!r[3] && !numbered);
    }
    const pools=new WeakSet(), factories=new WeakMap(), banks=new WeakSet();
    // Both keys point to the same token. A replaced array must not keep the
    // old array (or the models still in its slots) alive through the pool.
    const storage=new WeakMap();
    const arrayProto=Array.prototype, objectProto=Object.prototype;
    const push=arrayProto.push, extensible=Object.isExtensible;
    const create=Object.create, realm=globalThis, math=Math, floor=math.floor;
    const mapProto=Map.prototype, mapGet=mapProto.get, mapSet=mapProto.set;
    const mapSize=own(mapProto,'size').get;
    let bankSeen=false, retiring=false;
    let putEdge,takeEdge,sendFree,sendAlloc;
    // The host predicate makes no JS property accesses. Even own() and
    // proto() would call user traps if used to decide whether a Proxy is safe.
    const has = Object.prototype.hasOwnProperty, view = ArrayBuffer.isView;
    let routes, director, namespace, modelCtor;
    function requireSafe(ok) {
        if (!ok) throw null; // Caught only inside admission, never around business code.
    }
    function data(o,k) {
        const d=own(o,k);
        requireSafe(d && apply(has,d,['value']));
        return d.value;
    }
    function writable(o,k) {
        const d=own(o,k);
        requireSafe(d && apply(has,d,['value']) && d.writable);
        return d.value;
    }
    // Capture only the signed module's default paths before application code.
    // At use time reject shadowing and substituted prototypes before traversal.
    function route(start,key,getter=false) {
        const chain=[];
        for (let t=start;t;t=proto(t)) {
            requireSafe(inspectable(t));
            chain.push(t);
            const d=own(t,key);
            if (!d) continue;
            const part=getter?'get':'value';
            requireSafe(apply(has,d,[part]) && typeof d[part]==='function' && inspectable(d[part]));
            return {chain,key,part,fn:d[part]};
        }
        throw null;
    }
    function matches(o,path) {
        const {key,part,fn,chain}=path;
        if (!inspectable(o) || own(o,key)) return false;
        for (let i=0;i<chain.length;i++) {
            if (proto(o)!==chain[i]) return false;
            o=chain[i];
            const d=own(o,key);
            if (d) return i===chain.length-1 && apply(has,d,[part]) && d[part]===fn;
        }
        return false;
    }
    function pin(MR,R,P,cc,cache,recycle) {
        if (!running()) return;
        try {
            requireSafe(!routes && typeof inspectable==='function' && inspectable(MR,R,P,cc));
            if (registry) {
                // Recheck the same classes and singleton after module initializers.
                const {manager,parent,add,remove,size}=registry;
                checkType('pool',P);
                requireSafe(data(P.prototype,'alloc')===sendAlloc && data(P.prototype,'free')===sendFree);
                checkType('cache',cache);
                checkType('recycle',recycle);
                requireSafe(proto(manager)===parent && !own(manager,'addContainer') &&
                            !own(manager,'removeContainer') && data(parent,'addContainer')===add &&
                            data(parent,'removeContainer')===remove);
                managerList(size);
                checkParent();
            }
            const bindings=jsb;
            requireSafe(running() && inspectable(bindings));
            const ctor=data(bindings,'Model'),render=data(bindings,'RenderScene');
            const node=data(bindings,'Node'),scene=data(bindings,'Scene'),root=data(bindings,'Root');
            requireSafe(inspectable(ctor,render,node,scene,root) && data(root,'prototype')===R);
            const component=data(MR,'prototype'),pool=data(P,'prototype'),model=data(ctor,'prototype');
            const rs=data(render,'prototype'),np=data(node,'prototype'),sp=data(scene,'prototype');
            const dir=data(cc,'director');
            requireSafe(inspectable(dir,model));
            const mesh=own(bindings,'Mesh') && data(bindings,'Mesh');
            const hook=own(model,'_ctor') && data(model,'_ctor');
            requireSafe((!mesh || inspectable(mesh)) &&
                        (hook===undefined || (typeof hook==='function' && inspectable(hook))));
            const refs={
                root:route(proto(dir),'root',true),
                target:route(component,'_getRenderScene'),
                enabled:route(component,'enabledInHierarchy',true),
                active:route(np,'activeInHierarchy',true),
                scene:route(np,'scene',true),
                render:route(sp,'renderScene',true),
                resolve:route(sp,'getRenderScene'),
                attached:route(model,'scene',true),
                node:route(model,'node',true),
                init:route(model,'initialize'),
                meshInit:mesh && route(data(mesh,'prototype'),'initialize'),
                hook,
                free:route(pool,'free'),alloc:route(pool,'alloc')
            };
            const methods=[route(component,'_updateModels'),route(component,'_attachToScene'),
                           route(component,'_detachFromScene'),route(R,'destroyModel')];
            const steps=[route(model,'destroy'),route(rs,'removeModel'),route(rs,'addModel')];
            if (registry || own(pool,'tryShrink'))
                requireSafe(registry && own(pool,'tryShrink') && refs.alloc.chain[0]===pool);
            if (mesh) {
                const mp=data(mesh,'prototype');
                refs.struct=route(mp,'struct',true);
                refs.getStruct=route(mp,'getStruct');
                const info=own(mesh,'IStruct') && data(mesh,'IStruct');
                if (info) {
                    requireSafe(inspectable(info));
                    refs.info=data(info,'prototype');
                    requireSafe(inspectable(refs.info));
                    if (own(refs.info,'morph')) refs.morph=route(refs.info,'morph',true);
                }
            }
            refs.calls=Object.create(null);
            for (const key of ['_initSubMeshShapesWeights','_watchMorphInMesh','_onMeshChanged',
                '_updateCastShadow','_updateReceiveShadow','_updateUseLightProbe',
                '_updateUseReflectionProbe','_updateReceiveDirLight','_updateReflectionProbeTexture',
                '_updateUseReflectionProbeType','_updateModelParams','_onUpdateLightingmap',
                '_onUpdateLocalShadowBiasAndProbeId','_onUpdateReflectionProbeDataMap',
                '_onUpdateLocalReflectionProbeData','onUpdateReceiveDirLight']) {
                if (own(component,key)) refs.calls[key]=route(component,key);
            }
            if (own(component,'model')) refs.model=route(component,'model',true);
            if (!running()) return;
            routes=refs;director=dir;namespace=cc;modelCtor=ctor;
            mr=component;modelProto=model;base=methods;types=steps;
            sendFree=refs.free.fn;sendAlloc=refs.alloc.fn;
        } catch (_) { stop(); }
    }
    function standard(o,path) {
        if (!running()) return false;
        if (matches(o,path)) return running();
        stop();
        return false;
    }
    // Only the exact constructor captured at binding time may be probed.
    // In particular, never inspect an incoming constructor's prototype first.
    function checkCtor(ctor) {
        requireSafe(routes && ctor===modelCtor && data(modelCtor,'prototype')===modelProto);
        requireSafe(routes.hook && data(modelProto,'_ctor')===routes.hook);
    }
    // Bind the one controlled Root's original collection at construction.
    // A replacement can be a genuine Map even before the first createModel.
    function modelBank(bank) {
        if (running()) {
            try {
                requireSafe(!bankSeen && inspectable(bank) && proto(bank)===mapProto);
                apply(mapSize,bank,[]); // intrinsic brand check, no user property access
                banks.add(bank);
                bankSeen=true;
            } catch (_) { stop(); }
        }
        return bank;
    }
    // Keep the real receiver.get(argument) / receiver.set(argument, new Pool(...))
    // at the original call sites. This preflight does not perform a Map lookup.
    function poolOwner(root,value,action) {
        if (!running()) return root;
        try {
            requireSafe(!retiring);
            if (action!=='return') checkCtor(value);
            requireSafe(root===data(director,'_root') && inspectable(root) && proto(root)===base[3].chain[0]);
            const bank=data(root,'_modelPools');
            requireSafe(banks.has(bank) && proto(bank)===mapProto);
            const key=action==='set'?'set':'get';
            requireSafe(!own(bank,key) && data(mapProto,key)===(key==='set'?mapSet:mapGet));
            if (action==='return') {
                requireSafe(identity.has(value) && proto(value)===modelProto && !own(value,'constructor'));
                requireSafe(data(modelProto,'constructor')===modelCtor);
            }
        } catch (_) { stop(); }
        return root;
    }
    function factory(fn) {
        if (running()) factories.set(fn,null);
        return fn;
    }
    // Called on the array literal, before the first push. Do not infer the
    // original storage from the contents at the first allocation.
    function bindStorage(p,ctor,list,dtor) {
        if (!running() || !factories.has(ctor)) return list;
        try {
            // Only the first use of the factory at the audited Root call
            // site can bind its companion destructor. Never learn it on use.
            requireSafe(factories.get(ctor)===null && typeof dtor==='function');
            requireSafe(inspectable(p) && proto(p)===routes.alloc.chain[0] && !storage.has(p));
            for (let at=p;at;at=proto(at)) {
                requireSafe((at===p || inspectable(at)) && !own(at,'_freePool') && !own(at,'_nextAvail') &&
                            !own(at,'_elementsPerBatch') && !own(at,'_ctor') &&
                            !own(at,'_dtor') && !own(at,'_shrinkThreshold'));
            }
            const token={next:9,dtor,closed:false,managed:!!own(p,'_poolHandle')};
            factories.set(ctor,token);
            storage.set(p,token);
            storage.set(list,token);
            pools.add(p);
        } catch (_) { stop(); }
        return list;
    }
    function writeSlot(list,i,length) {
        if (i<length) {
            writable(list,i);
        } else {
            requireSafe(i===length && i<none && extensible(list) &&
                        proto(arrayProto)===objectProto && proto(objectProto)===null &&
                        !own(arrayProto,i) && !own(objectProto,i));
        }
    }
    // Check only the affected slot. Never read through a candidate array
    // before matching its original identity. No call here runs user JS.
    function checkStorage(p,kind,i,value) {
        const token=storage.get(p),list=data(p,'_freePool');
        requireSafe(token && !token.closed && !retiring && storage.get(list)===token && list!==p && proto(list)===arrayProto);
        const n=writable(p,'_nextAvail'),length=writable(list,'length');
        requireSafe(integer(n) && n===token.next && data(p,'_elementsPerBatch')===10);
        if (kind==='push') {
            requireSafe(length===i && !own(list,'push') && data(arrayProto,'push')===push);
            writeSlot(list,i,length);
        } else if (kind==='fill') {
            requireSafe(n===-1 && length===10 && i>=0 && i<10);
            writable(list,i);
            if (i===9) token.next=9;
        } else if (kind==='put') {
            writeSlot(list,n+1,length);
            const a=identity.get(value);
            requireSafe(a && a.pool===p && a.status==='returning');
            a.slot=token.next=n+1;
        } else if (n===-1) {
            requireSafe(kind==='begin' && length>=10);
            for (let j=0;j<10;++j) writable(list,j);
        } else {
            requireSafe(n>=0 && n<length);
            if (kind==='read') {
                idleRecord(p,data(list,n),n);
                token.next=n-1;
            } else data(list,n);
        }
        if (kind==='fill' || (kind==='push' && value!==undefined)) {
            const a=identity.get(value);
            requireSafe(a && a.status==='fresh' && a.pool===null);
            a.pool=p;
            a.slot=i;
        }
    }
    function storeAt(p,kind,i,value) {
        if (running() && pools.has(p)) {
            try { checkStorage(p,kind,i,value); }
            catch (_) { stop(); }
        }
        return p;
    }
    // A constructor can change the storage after the original reference
    // was evaluated. Check again before committing the original write.
    function produced(p,kind,i,value) {
        storeAt(p,kind,i,value);
        return value;
    }
    function refill(p) {
        if (running() && pools.has(p)) {
            try { requireSafe(factories.get(data(p,'_ctor'))===storage.get(p)); }
            catch (_) { stop(); }
        }
        return p;
    }
    function idleRecord(p,m,i) {
        const a=identity.get(m);
        requireSafe(a && a.pool===p && a.slot===i && !a.owner &&
                    (a.status==='fresh' || a.status==='free'));
        return a;
    }
    // Bound at the lexical singleton initializer. The base constructor is
    // the only source of member identities, including unrelated containers.
    // A null value marks the original array without retaining a replaced list.
    const positions=new WeakMap();
    let registry;
    function bindManager(manager,fast,baseCtor) {
        if (!running()) return;
        try {
            const parent=proto(manager),list=data(manager,'_pools'),base=data(baseCtor,'prototype');
            requireSafe(!registry && inspectable(list,base,parent) && array(list) && proto(list)===arrayProto &&
                        writable(list,'length')===0 && !own(manager,'addContainer') && !own(manager,'removeContainer'));
            registry={manager,parent,fast,base,baseCtor,pool:null,cache:null,recycle:null,
                      dispose:data(base,'destroy'),
                      add:data(parent,'addContainer'),remove:data(parent,'removeContainer'),size:0};
            positions.set(list,null);
        } catch (_) { stop(); }
    }
    // Class declarations are signed lexical anchors. A class's own prototype
    // is immutable. Never learn either side of the inheritance chain on first use.
    function bindType(key,ctor) {
        if (!running()) return;
        try {
            requireSafe(registry[key]===null && proto(ctor)===registry.baseCtor &&
                        proto(data(ctor,'prototype'))===registry.base);
            if (key==='pool') {
                // These two dispatch targets must not be learned from later
                // module initializers. They grant no authority without routes.
                sendAlloc=data(ctor.prototype,'alloc');
                sendFree=data(ctor.prototype,'free');
            }
            registry[key]=ctor;
        } catch (_) { stop(); }
    }
    function checkType(key,ctor) {
        requireSafe(ctor && ctor===registry[key] && proto(ctor)===registry.baseCtor &&
                    proto(ctor.prototype)===registry.base);
    }
    // super() resolves the constructor's own parent before the base body runs.
    // Do not touch this, follow an unknown new.target or call the parent here.
    function beforeConstruct(key,target) {
        if (!running()) return;
        try { checkType(key,target); }
        catch (_) { stop(); }
    }
    function managerList(size) {
        const list=data(registry.manager,'_pools');
        requireSafe(positions.get(list)===null && proto(list)===arrayProto &&
                    writable(list,'length')===size);
        return list;
    }
    // The base constructor has just allocated an ordinary receiver. Prove
    // its whole assignment path before even the initial _poolHandle = -1.
    // Never follow an unrecognised (possibly Proxy) prototype or candidate list.
    function beforeJoin(p) {
        if (!running()) return false;
        try {
            const {manager,parent,base,add,size,pool,cache,recycle}=registry;
            const home=proto(p);
            requireSafe(((pool && home===pool.prototype) || (cache && home===cache.prototype) ||
                         (recycle && home===recycle.prototype)) &&
                        proto(home)===base && proto(base)===objectProto &&
                        !own(home,'_poolHandle') && !own(base,'_poolHandle') && !own(objectProto,'_poolHandle'));
            requireSafe(proto(manager)===parent && !own(manager,'addContainer') &&
                        data(parent,'addContainer')===add);
            const list=managerList(size);
            requireSafe(!own(list,'push') && data(arrayProto,'push')===push);
            writeSlot(list,size,size);
            return true;
        } catch (_) { stop();return false; }
    }
    function joined(p) {
        if (!running()) return;
        try {
            const i=registry.size,list=managerList(i+1);
            requireSafe(!positions.has(p) && writable(p,'_poolHandle')===i && data(list,i)===p);
            positions.set(p,i);
            ++registry.size;
        } catch (_) { stop(); }
    }
    function checkParent(kind='pool') {
        const {base,dispose}=registry;
        requireSafe(proto(registry[kind].prototype)===base && data(base,'destroy')===dispose);
    }
    function beforeSuper(kind) {
        // Use the declaring class even for pre-pin and unrelated containers.
        if (!running()) return;
        try { checkParent(kind); }
        catch (_) { stop(); }
    }
    // Run after the last destructor and before even looking up removeContainer.
    // Check both writes and the fastRemoveAt truncation without reading through
    // any unproven receiver, candidate list, slot accessor or tail proxy.
    function beforeRemove(p,manager,fast) {
        if (!running()) return null;
        try {
            const {parent,remove,size}=registry;
            requireSafe(manager===registry.manager && fast===registry.fast &&
                        proto(manager)===parent && !own(manager,'removeContainer') &&
                        data(parent,'removeContainer')===remove);
            const i=positions.get(p);
            requireSafe(integer(i) && writable(p,'_poolHandle')===i);
            if (i===-1) return null; // The original method takes its early return.
            const list=managerList(size),last=size-1;
            requireSafe(i>=0 && i<=last && writable(list,i)===p);
            const tail=data(list,last);
            requireSafe(positions.get(tail)===last && writable(tail,'_poolHandle')===last &&
                        own(list,last).configurable);
            return {p,tail,i};
        } catch (_) { stop();return null; }
    }
    function removed(move) {
        if (!running()) return;
        // Only reached after the unmodified, callback-free removal succeeded.
        positions.set(move.tail,move.i);
        positions.set(move.p,-1);
        --registry.size;
    }
    // Read only own data descriptors. The pool still does every original
    // property lookup, invocation, truncation and manager removal itself.
    function checkBatch(b) {
        const {p,list,token}=b;
        const pool=routes.alloc.chain[0];
        requireSafe(proto(p)===pool && data(p,'_freePool')===list && proto(list)===arrayProto &&
                    writable(p,'_nextAvail')===token.next && writable(list,'length')===b.length &&
                    data(p,'_elementsPerBatch')===10 && data(p,'_shrinkThreshold')===10 &&
                    data(p,'_dtor')===token.dtor);
        if (b.close) {
            checkParent();
            requireSafe(token.managed && writable(p,'_poolHandle')===b.handle);
        }
    }
    function beginRetirement(p,close,explicit) {
        if (!running()) return null;
        if (!pools.has(p)) {
            if (!inspectable(p)) stop(); // A proxy can forward to a controlled pool.
            return null;
        }
        try {
            // A truthy explicit destructor also runs the original warning.
            // Stop before either operation, without touching the fallback.
            requireSafe(!explicit && !retiring);
            const token=storage.get(p),list=data(p,'_freePool');
            requireSafe(token && list!==p && storage.get(list)===token);
            const n=token.next+1,length=writable(list,'length');
            requireSafe(integer(n) && n>=0 && n<=length);
            const handle=close && token.managed ? data(p,'_poolHandle') : 0;
            if (token.closed) {
                // Repeat the original empty disposal. The token stays closed.
                requireSafe(close && explicit===null && n===0 && length===0 &&
                            token.managed && handle===-1 && positions.get(p)===-1);
            } else requireSafe(integer(handle) && handle>=0);
            const b={p,list,token,length,close,handle,start:0,index:0,records:null};
            checkBatch(b);
            if (!close && n<=10) return null;
            // Independently predict the suffix. Pool.tryShrink still
            // computes and executes its own count, in ascending slot order.
            if (!close) {
                if ((n>>1)<10) requireSafe(data(realm,'Math')===math && data(math,'floor')===floor);
                b.index=b.start=n-((n>>1)>=10 ? n>>1 : (n-9)>>>1);
            }
            b.records=create(null);
            retiring=true;
            return b;
        } catch (_) { stop();return null; }
    }
    function retireSlot(b,i) {
        if (!running()) return;
        try {
            requireSafe(i===b.index && i<=b.token.next);
            const m=data(b.list,i),a=idleRecord(b.p,m,i);
            requireSafe(matches(m,types[0]));
            b.records[i]=a;
        } catch (_) { stop(); }
    }
    function afterDestructor(b) {
        if (!running()) return;
        // The next loop test itself reads _nextAvail. Recheck before it,
        // including after the last call, not at the next allocation.
        try { checkBatch(b);++b.index; }
        catch (_) { stop(); }
    }
    function finishRetirement(b,ok) {
        retiring=false;
        if (!running()) return;
        try {
            const {p,list,token,start,index}=b;
            requireSafe(ok && index===token.next+1 && data(p,'_freePool')===list &&
                        data(p,'_nextAvail')===start-1 && data(list,'length')===start &&
                        (!b.close || !token.managed || (data(p,'_poolHandle')===-1 && positions.get(p)===-1)));
            for (let i=start;i<index;++i) {
                const a=b.records[i];
                a.status='retired';a.pool=null;
            }
            token.next=start-1;
            token.closed=b.close;
        } catch (_) { stop(); }
    }
    function construct(ctor) {
        if (!running()) return new ctor();
        try { checkCtor(ctor); }
        catch (_) { stop();return new ctor(); }
        try { return created(new ctor(),ctor); }
        catch (error) { stop();throw error; }
    }
    function created(obj,ctor) {
        if (!running()) return obj;
        if (!routes || ctor!==modelCtor || identity.has(obj) || !inspectable(obj) || proto(obj)!==modelProto) stop();
        else if (running()) identity.set(obj,{status:'fresh',pool:null,slot:-1,owner:null});
        return obj;
    }
    function take(p) {
        if(!running())return p.alloc();
        if(!routes || takeEdge || !standard(p,routes.alloc)){stop();return p.alloc();}
        pools.add(p);
        takeEdge=p;
        try {return apply(sendAlloc,p,[]);}
        finally {if(takeEdge){takeEdge=null;stop();}}
    }
    function beforeTake(p) {
        if(!running() || !pools.has(p))return;
        if(takeEdge!==p){stop();return;}
        takeEdge=null;
    }
    function beforeWrite(p,m,bulk) {
        if(!running())return;
        if(bulk) {
            // Never iterate an unknown user array to infer its contents.
            if(pools.has(p))stop();
            return;
        }
        if(!pools.has(p) && !identity.has(m))return;
        const slot=putEdge;
        if(!slot || slot.p!==p || slot.m!==m){stop();return;}
        putEdge=null;
    }
    function dispatchModel(m,p) {
        if (!running()) return m.initialize();
        const a=identity.get(m);
        if (!a || !standard(m,routes.init) || (a.status!=='fresh' && a.status!=='free') || (a.pool && a.pool!==p) || dispatch===0xffffffff) {
            stop();return m.initialize();
        }
        a.pool=p;a.status='starting';a.lease=++dispatch;
        let ok=false;
        try {
            const result=m.initialize();
            ok=true;return result;
        } finally {
            if (!ok || a.status!=='starting') stop();
            else if (running()) a.status='assigned';
        }
    }
    function loaded(c) {
        if (!running()) return;
        if (retiring) return stop();
        try { recordLoaded(c); }
        catch (_) { stop(); }
    }
    function componentFields(c) {
        requireSafe(inspectable(c) && proto(c)===mr);
        const model=data(c,'_model'),node=data(c,'node'),mesh=data(c,'_mesh');
        requireSafe(inspectable(node) && (mesh===null || inspectable(mesh)));
        return {model,node,mesh};
    }
    // Inspect data and method identities only. The original expressions still
    // perform all getter calls, including lazy renderScene initialization.
    function checkPath(c,node,kind) {
        if (kind!==0 && kind!==1) return;
        requireSafe(matches(c,routes.target) && data(c,'_sceneGetter')===null);
        requireSafe(matches(node,routes.scene));
        const scene=data(node,'_scene');
        requireSafe(matches(scene,routes.render) && matches(scene,routes.resolve));
        const cached=data(scene,'_renderSceneInternal');
        requireSafe(cached===null || inspectable(cached));
        if (kind===1) {
            requireSafe(matches(c,routes.enabled) && data(c,'_enabled')===true);
            requireSafe(matches(node,routes.active));
            const flags=data(node,'_sharedUint8Arr');
            requireSafe(view(flags));
            const state=data(flags,0); // Node.activeInHierarchy reads bit 0.
            requireSafe(integer(state) && (state&1)!==0);
        }
    }
    function recordLoaded(c) {
        const {model:m,node,mesh}=componentFields(c);
        if (!m) return;
        const a=identity.get(m);
        requireSafe(a && a.status==='assigned' && !a.owner && !registered.has(c));
        // Pilot::begin verifies the native model's node and transform. Do not
        // invoke the JSB node getter here to manufacture a second observation.
        requireSafe(matches(m,routes.node) && matches(m,routes.attached));
        if (!running()) return;
        const owner=freeze({});
        registered.set(c,{owner,lease:a.lease,model:m,node,mesh,build:1,
                          receipt:[0,0,none,0,0,0],scene:null,attached:false,busy:false});
        a.owner=owner;
    }
    function open(c,kind,mesh) {
        if (!running()) return null;
        if (retiring) { stop();return null; }
        try {
            const rec=registered.get(c);
            const {model:m,node,mesh:current}=componentFields(c);
            if (!rec && !m) return null;
            const a=identity.get(m);
            requireSafe(rec && !rec.busy && rec.model===m && rec.node===node && rec.mesh===current);
            requireSafe(a && a.status==='assigned' && a.owner===rec.owner && a.lease===rec.lease);
            requireSafe(matches(m,routes.node) && matches(m,routes.attached));
            checkPath(c,node,kind);
            if (kind===3 && rec.attached) kind=4;
            const next=kind===1 ? mesh : current, build=rec.build+(kind===1);
            requireSafe(build<=none && (next===null || inspectable(next)));
            requireSafe(valid(rec.receipt,kind!==0 && kind!==3) && (kind===0 || rec.receipt[0]));
            if (!running()) return null;
            const op={keys:null,rec,kind,build,scene:rec.scene,next,component:c,closed:false};
            rec.busy=true;
            // For attach, wait for the actual target from the original
            // _getRenderScene call. No speculative scene or renderScene reads.
            if (kind!==0 && !grant(op,rec.scene)) return null;
            return op;
        } catch (_) { stop(); return null; }
    }
    function grant(op,scene) {
        const {rec,component:c,kind,build,next}=op;
        const m=rec.model,a=identity.get(m),r=rec.receipt;
        if (!scene || !inspectable(scene) || op.closed || op.keys || !rec.busy ||
            registered.get(c)!==rec || a.status!=='assigned' || a.owner!==rec.owner ||
            a.lease!==rec.lease || !r) {stop();return false;}
        const args=[m,rec.node,next,kind,a.lease,build,r[0],r[1],r[2],r[3],r[4],r[5]];
        if (!running()) return false;
        rec.receipt=null;
        const keys=apply(issue,scene,args);
        if (!array(keys) || keys.length!==4) {stop();return false;}
        if (!running()) {keys[3](false);return false;}
        if (kind>=3) a.status='returning';
        op.keys=keys;op.scene=scene;
        return true;
    }
    function finish(op,success) {
        if(!op || op.closed) return;
        op.closed=true;
        const {rec,component:c,kind}=op;
        if (!op.keys) return stop();
        let r;
        try { r=op.keys[3](success); }
        catch (_) { stop();return; }
        if (!running()) return;
        if (!success || !valid(r,kind===0 || kind===1) || !r[0]) return stop();
        if(kind>=3) {
            const a=identity.get(rec.model);
            if(!a || a.status!=='written')return stop();
            a.status='free';a.owner=null;
            registered.delete(c);
        } else {
            rec.mesh=op.next;rec.build=op.build;rec.scene=op.scene;rec.receipt=r;
            rec.attached=kind===0 || kind===1;rec.busy=false;
        }
    }
    function stillMatches(op,checkScene=false) {
        try {
            const c=op.component,{model,node,mesh}=componentFields(c);
            requireSafe(!op.closed && model===op.rec.model && node===op.rec.node && mesh===op.next);
            requireSafe(matches(model,routes.attached) && matches(model,routes.node));
            if (checkScene) checkPath(c,node,op.kind);
            return running();
        } catch (_) { stop();return false; }
    }
    function transfer(op,o,index,fn,m) {
        const key=freeze({});
        transfers.set(key,{op,index,o});
        try { return apply(fn,o,index===3 ? [m,key] : [key]); }
        finally { transfers.delete(key); }
    }
    function send(op,o,index,k) {
        if (!op || !running() || op.closed) return o[k]();
        if (index>=3 || op.component!==o || base[index].key!==k ||
            !standard(o,base[index]) || !stillMatches(op,index!==2)) {
            stop();return o[k]();
        }
        return transfer(op,o,index,base[index].fn);
    }
    function recycle(op,cc,c) {
        // The outer condition stays in onDestroy. Do not materialize [c._model]
        // before the receiver and method have been evaluated.
        if (op && running()) {
            try {
                requireSafe(cc===namespace && data(cc,'director')===director && matches(director,routes.root));
                data(director,'_root');
            } catch (_) { stop(); }
        }
        const root=cc.director.root;
        if (!op || !running() || !standard(root,base[3])) return root.destroyModel(c._model);
        const fn=root.destroyModel;
        if (!running() || op.component!==c || !stillMatches(op)) {
            stop();return apply(fn,root,[c._model]);
        }
        const m=c._model;
        if (!running() || fn!==base[3].fn || m!==op.rec.model || op.closed) {
            stop();return apply(fn,root,[m]);
        }
        return transfer(op,root,3,fn,m);
    }
    function receive(o,key,index) {
        if(!running())return null;
        const edge=transfers.get(key);
        if (!edge || edge.index!==index || edge.o!==o || edge.op.closed) {stop();return null;}
        transfers.delete(key);
        return edge.op;
    }
    function destroy(op,m) {
        if (!op || !running() || !standard(m,types[0])) return m.destroy();
        if (op.closed || !op.keys || m!==op.rec.model) {stop();return m.destroy();}
        if (!running()) return m.destroy();
        if (apply(op.keys[0],m,[])!==true) {stop();return m.destroy();}
    }
    // Return the original receiver. The engine still evaluates the method
    // and invokes it exactly once, outside all admission exception handlers.
    function meshReceiver(op,mesh) {
        if (mesh!=null && running() && ((op && (op.closed || op.kind!==1 || mesh!==op.next)) ||
            !routes || !routes.meshInit || !matches(mesh,routes.meshInit))) stop();
        return mesh;
    }
    function modelReceiver(op,m) {
        if (running() && ((op && (op.closed || op.kind!==1 || m!==op.rec.model)) ||
            !routes || !matches(m,routes.init))) stop();
        return m;
    }
    // These are the original public calls. Return only the receiver, never
    // a private step, and let the original expression read and invoke it.
    function meshStep(c,key) {
        if (!running()) return c;
        try {
            const path=routes.calls[key];
            requireSafe(path && matches(c,path));
            if (key==='_initSubMeshShapesWeights') {
                const weights=data(c,'_subMeshShapesWeights');
                requireSafe(inspectable(weights) && array(weights) && proto(weights)===arrayProto);
                writable(weights,'length');
                data(c,'_mesh');
            } else if (key==='_watchMorphInMesh') {
                requireSafe(data(c,'_morphInstance')===null && typeof data(c,'_enableMorph')==='boolean');
                data(c,'_mesh');
            } else if (key!=='_onMeshChanged') {
                // Attaching the model may have changed the component before
                // the setter invokes the same lighting methods a second time.
                const m=data(c,'_model');
                requireSafe(m===null || identity.has(m));
                if (m && key==='_updateCastShadow') data(c,'_shadowCastingMode');
                if (m && key==='_updateReceiveShadow') data(c,'_shadowReceivingMode');
                if (key==='_updateReflectionProbeTexture') requireSafe(matches(c,routes.model));
            }
        } catch (_) { stop(); }
        return c;
    }
    function noMorph(c) {
        if (running()) {
            try { requireSafe(inspectable(c) && data(c,'_morphInstance')===null); }
            catch (_) { stop(); }
        }
        return c;
    }
    function meshEnabled(c) {
        if (running()) {
            try { checkPath(c,componentFields(c).node,1); }
            catch (_) { stop(); }
        }
        return c;
    }
    // JSB Mesh.struct calls this.getStruct(). Inspect both routes without
    // obtaining an extra struct or reading morph a second time.
    function meshData(mesh) {
        if (running() && (!routes || !routes.struct || !matches(mesh,routes.struct) ||
                          !matches(mesh,routes.getStruct))) stop();
        return mesh;
    }
    function meshInfo(info) {
        if (!running()) return info;
        try {
            requireSafe(inspectable(info));
            const parent=proto(info);
            const field=own(info,'morph');
            if (field) requireSafe(apply(has,field,['value']));
            else if (parent===null || parent===objectProto) {
                requireSafe(!parent || (!own(parent,'morph') && proto(parent)===null));
            } else {
                requireSafe(parent===routes.info && routes.morph && matches(info,routes.morph));
            }
        } catch (_) { stop(); }
        return info;
    }
    function staticMorph(value) {
        if (value!=null) stop();
        return value;
    }
    function change(op,s,k,c) {
        const name=k===1?'removeModel':'addModel';
        if (!op || !running() || !standard(s,types[k]) || !stillMatches(op)) return s[name](c._model);
        const fn=s[name],m=c._model;
        if (running() && op.kind===0 && !op.keys && k===2 && m===op.rec.model && c===op.component) {
            try { grant(op,s); }
            catch (_) { stop(); }
        }
        return dispatchChange(op,s,k,fn,m);
    }
    function dispatchChange(op,s,k,fn,m) {
        if (!running()) return apply(fn,s,[m]);
        if (op.keys && !op.closed && fn===types[k].fn && s===op.scene && m===op.rec.model &&
            stillMatches(op) && apply(op.keys[k],s,[m])===true) return;
        stop();
        return apply(fn,s,[m]);
    }
    function free(op,p,m) {
        if(!op || !running()) return p.free(m);
        const a=identity.get(m);
        if (op.closed || !a || a.status!=='returning' || m!==op.rec.model || a.pool!==p || a.owner!==op.rec.owner) {stop();return p.free(m);}
        if(putEdge || !standard(p,routes.free)){stop();return p.free(m);}
        putEdge={p,m};let ret;
        try {ret=apply(sendFree,p,[m]);}
        finally {if(putEdge){putEdge=null;stop();}}
        if (!running()) return ret;
        if (a.status!=='returning')stop();
        else a.status='written';
        return ret;
    }
    function attached(op,m) {
        if (op && running() && (m!==op.rec.model || !matches(m,routes.attached))) stop();
        return m.scene;
    }
    function remove(op,m) {
        const s=attached(op,m);
        if (!op || !running() || !standard(s,types[1])) return s.removeModel(m);
        return dispatchChange(op,s,1,s.removeModel,m);
    }
    return {pin,modelBank,poolOwner,factory,bindStorage,storeAt,produced,refill,construct,take,beforeWrite,beforeTake,created,dispatchModel,
            bindManager,bindType,beforeConstruct,beforeJoin,joined,beforeSuper,beforeRemove,removed,
            beginRetirement,retireSlot,afterDestructor,finishRetirement,
            meshStep,meshEnabled,noMorph,meshData,meshInfo,staticMorph,
            loaded,open,finish,send,recycle,receive,destroy,meshReceiver,modelReceiver,change,free,attached,remove};
}
