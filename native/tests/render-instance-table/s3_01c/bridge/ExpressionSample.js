'use strict';
// Independent JS expression fixture. Only methods exercised by the tests are
// implemented. Names on transformed call sites match the package format.
// Other component work (materials, events and geometry) is intentionally absent.
register((function(){return {execute(){
const h={internal:{}},qzt={},a=fixture.cc,$y=jsb.Root.prototype;
// Real TS base and manager from ManagerSource.cjs. Equivalent Pool body.
/* QA:manager */
class To extends ScalableContainer {
    constructor(make,n,dtor,threshold){
        super();this._freePool=[];this._ctor=make;this._dtor=dtor||null;
        this._elementsPerBatch=Math.max(n,1);
        this._shrinkThreshold=threshold?Math.max(threshold,1):this._elementsPerBatch;
        this._nextAvail=this._elementsPerBatch-1;
        for(let j=0;j<this._elementsPerBatch;++j)this._freePool.push(make())
    }
    alloc(){if(this._nextAvail<0){this._freePool.length=this._elementsPerBatch;
        for(let j=0;j<this._elementsPerBatch;j++)this._freePool[j]=this._ctor();
        this._nextAvail=this._elementsPerBatch-1}return this._freePool[this._nextAvail--]}
    free(t){this._freePool[++this._nextAvail]=t}
    freeArray(t){this._freePool.length=this._nextAvail+1;Array.prototype.push.apply(this._freePool,t);this._nextAvail+=t.length}
    tryShrink(){
        const n=this._nextAvail+1;
        if(n<=this._shrinkThreshold)return;
        const count=(n>>1)>=this._shrinkThreshold?n>>1:Math.floor((n-this._shrinkThreshold+1)/2);
        if(this._dtor)for(let i=this._nextAvail-count+1;i<=this._nextAvail;i++)this._dtor(this._freePool[i]);
        this._nextAvail-=count;this._freePool.length=this._nextAvail+1
    }
    destroy(){
        const explicit=arguments.length>0?arguments[0]:null;
        if(explicit)fixture.business("warn",14100);
        const d=explicit||this._dtor;
        if(d)for(let i=0;i<=this._nextAvail;i++)d(this._freePool[i]);
        this._freePool.length=0;this._nextAvail=-1;super.destroy()
    }
}
class yF {
    constructor(node,model) {
        this.node=node;this._model=model;this._mesh=null;this._models=[model];
        this._morphInstance=null;this._enableMorph=true;this._subMeshShapesWeights=[];
        this._shadowCastingMode=0;this._shadowReceivingMode=0;this._sceneGetter=null;this._enabled=true;
    }
    get enabledInHierarchy(){return this._enabled && this.node.activeInHierarchy}
    _getRenderScene(){if(this._sceneGetter)return this._sceneGetter();return this.node.scene.renderScene}
}
const $V=class extends yF{get shadowBias(){return 0}
    onLoad(){fixture.business('load')}onRestore(){}
    onEnable(){if(!this._model)this._updateModels();this._attachToScene()}onDisable(){if(this._model)this._detachFromScene()}onDestroy(){if(this._model){a.director.root.destroyModel(this._model);this._model=null;this._models.length=0}if(this._morphInstance)this._morphInstance.destroy()}onGeometryChanged(){}
    set mesh(t){
        const old=this._mesh;const mesh=this._mesh=t;
        mesh?.initialize();this._initSubMeshShapesWeights();this._watchMorphInMesh();
        this._onMeshChanged(old);this._updateModels();if(this.enabledInHierarchy)this._attachToScene();
        this._updateCastShadow();this._updateReceiveShadow();this._updateUseLightProbe();
        this._updateUseReflectionProbe();this._updateReceiveDirLight()
    }get model(){return this._model}
    _updateModels(){if(!this.enabledInHierarchy)return;const t=this._model;if(t){t.destroy();t.initialize();t.node=t.transform=this.node}
        if(this._model){
            if(this._mesh){const info=this._mesh.struct;fixture.business('bounds',info.minPosition,info.maxPosition);fixture.business('world')}
            fixture.business('lighting');this._updateUseLightProbe();this._updateUseReflectionProbeType();
            this._updateModelParams();this._onUpdateLightingmap();this._onUpdateLocalShadowBiasAndProbeId();
            this._updateUseReflectionProbe();this._updateReceiveDirLight();this._onUpdateReflectionProbeDataMap();
            this._onUpdateLocalReflectionProbeData()
        }}_updateReceiveDirLight(){fixture.business('dir');if(fixture.directLight)this.onUpdateReceiveDirLight()}
    _initSubMeshShapesWeights(){
        fixture.business('weights');const m=this._mesh;this._subMeshShapesWeights.length=0;
        if(!m)return;const morph=m.struct.morph;
        if(morph)this._subMeshShapesWeights=morph.subMeshMorphs.map(sub=>!sub?[]:(sub.weights||morph.weights||new Array(sub.targets.length).fill(0)).slice())
    }
    _watchMorphInMesh(){
        fixture.business('watch');
        if(this._morphInstance){this._morphInstance.destroy();this._morphInstance=null}
        if(!this._enableMorph||!this._mesh||!this._mesh.struct.morph||!this._mesh.morphRendering)return;
        this._morphInstance=this._mesh.morphRendering.createInstance();
    }
    _onMeshChanged(old){fixture.business('changed',old===null,arguments.length)}
    _updateCastShadow(){fixture.business('cast')}
    _updateReceiveShadow(){fixture.business('receive')}
    _updateUseLightProbe(){fixture.business('probe')}
    _updateUseReflectionProbe(){fixture.business('reflect');this._updateReflectionProbeTexture()}
    _updateReflectionProbeTexture(){fixture.business('texture')}
    _updateUseReflectionProbeType(){fixture.business('type')}
    _onUpdateLightingmap(){fixture.business('map')}
    _onUpdateLocalShadowBiasAndProbeId(){fixture.business('bias')}
    _onUpdateReflectionProbeDataMap(){fixture.business('reflection-data')}
    _onUpdateLocalReflectionProbeData(){fixture.business('local')}
    onUpdateReceiveDirLight(){fixture.business('dir-light')}
    _attachToScene(){if(!this.node.scene||!this._model)return;const t=this._getRenderScene();const previous=fixture.begin(this._model.scene===t?this._model:null);try{if(this._model.scene!==null)this._detachFromScene();t.addModel(this._model)}finally{fixture.end(previous)}}_detachFromScene(){if(this._model&&this._model.scene)this._model.scene.removeModel(this._model)}
    _updateModelParams(){fixture.business('params')}
};
const lz=$V;
$y._ctor=function(){this._modelPools=new Map()};
$y.createModel=function(t){let e=this._modelPools.get(t);if(!e){this._modelPools.set(t,new To(()=>new t,10,m=>m.destroy()));e=this._modelPools.get(t)}const i=e.alloc();return i.initialize(),i},
$y.destroyModel=function(t){fixture.enter(this,t);const e=this._modelPools.get(t.constructor);if(e){e.free(t),t.scene&&t.scene.removeModel(t)}t.destroy()},
$y.createLight=function(){};
/* QA:shared */
fixture.ready(lz,To,scalableContainerManager,CachedArray,RecyclePool);
h.internal.WebView=qzt}}}));
