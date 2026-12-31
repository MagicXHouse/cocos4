"""Offline assembly for a fresh copy of the 02a-4 signed Off fixture only."""
import argparse
import hashlib
import json
import re
from pathlib import Path

HERE = Path(__file__).resolve().parent
PACK = 'Resources/src/cocos-js/_virtual_cc-DYiBCcjw.js'
OFF = '8bc68eeda43e5dcab348daae4ad12e1270f7c9928e1a8ceea7075a03162f81d6'
SIGNED = {
    'Game.cpp': 'ad419c180c214dcf563551126ed03bf312eecadb81431b3e32d66ef661b9d1ef',
    'ScriptEngine.cpp': '670bc4ed6bf528311c0a37eca87d2869d37a57f0d05a49479e6bcd5cb927309e',
    'Fixture.h': '7e08ebc7732043503b0042d797bfa09ed37b24e9f7a469114cf23123e5795c35',
    'Pins.h': 'e8edba611d51a4a5033995e3fe0e2354b0a429b29bae45c2b5907a99a0fe9e73',
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def resources(root):
    actual = {p.relative_to(root).as_posix(): digest(p.read_bytes())
              for p in (root / 'Resources').rglob('*') if p.is_file()}
    if digest(json.dumps(actual, sort_keys=True).encode()) != OFF:
        raise ValueError('expected the complete signed Off resource set')
    return actual


# Keep the signed MR, Root and Pool call sites and their original order.
def once(s,x,y):
    if s.count(x) != 1:
        raise ValueError(('anchor', x, s.count(x)))
    return s.replace(x,y)


def mesh_receiver(body):
    # Only support the setter parameter or its direct assignment alias.
    # Preserve the original null guard (including optional chaining).
    match = re.search(r'(?<![\w$.])([a-zA-Z_$][\w$]*)(\??\.initialize\(\))', body)
    if not match or body.count('.initialize(') != 1:
        raise ValueError('unknown Mesh.initialize call')
    name, call = match.groups()
    prefix = body[:match.start()]
    alias = '' if name == 't' else re.escape(name) + '='
    if not re.search(r'(?<![\w$.])' + alias + r'this\._mesh=t(?![\w$])', prefix):
        raise ValueError('unknown Mesh.initialize receiver')
    if not call.startswith('?.') and not prefix.endswith(
            (name + '&&', 'null==' + name + '||', name + '==null||', 'null!=' + name + '&&')):
        raise ValueError('unknown Mesh.initialize guard')
    return prefix + '___s.meshReceiver(__p,' + name + ')' + call + body[match.end():]


def mesh_call(body, key):
    return once(body, 'this.' + key + '(', '___s.meshStep(this,"' + key + '").' + key + '(')


def mesh_setter(body):
    body = mesh_receiver(body)
    before = ('_initSubMeshShapesWeights', '_watchMorphInMesh', '_onMeshChanged')
    after = ('_updateCastShadow', '_updateReceiveShadow', '_updateUseLightProbe',
             '_updateUseReflectionProbe', '_updateReceiveDirLight')
    order = ['___s.meshReceiver('] + ['this.' + key + '(' for key in before] + [
        'this._updateModels()', 'this.enabledInHierarchy', 'this._attachToScene()'
    ] + ['this.' + key + '(' for key in after]
    positions = [body.index(call) for call in order]
    if positions != sorted(positions):
        raise ValueError('unknown mesh setter sequence')
    old = re.search(r'(?:let|const) ([\w$]+)=this\._mesh[,;]', body)
    if not old or 'this._onMeshChanged(' + old[1] + ')' not in body:
        raise ValueError('unknown old mesh argument')
    for key in before + after:
        body = mesh_call(body, key)
    body = once(body, 'this.enabledInHierarchy', '___s.meshEnabled(this).enabledInHierarchy')
    return once(body, 'this._updateModels()', '___s.send(__p,this,0,"_updateModels")')


def morph_inputs(s, start):
    # Match only the two original reads, including the short-circuited watch.
    for method in ('_initSubMeshShapesWeights', '_watchMorphInMesh'):
        pos = s.index(method + '(){', start)
        end = re.search(r'}\s*(?=[\w$]+\([^()]*\)\{)', s[pos:])
        if not end:
            raise ValueError('unknown morph method boundary')
        body = s[pos:pos + end.end()]
        reads = re.findall(r'(?<![\w$.])(this\._mesh|[a-zA-Z_$][\w$]*)\.struct\.morph\b', body)
        if len(reads) != 1 or body.count('.struct.morph') != 1:
            raise ValueError('unknown morph input')
        receiver = reads[0]
        if method == '_watchMorphInMesh' and receiver != 'this._mesh':
            raise ValueError('unknown watch receiver')
        if method == '_initSubMeshShapesWeights' and not (
                '{_mesh:' + receiver + '}=this' in body or
                receiver + '=this._mesh' in body):
            raise ValueError('unknown shape receiver')
        checked = '___s.staticMorph(___s.meshInfo(___s.meshData(' + receiver + ').struct).morph)'
        s = once(s, body, once(body, receiver + '.struct.morph', checked))
    return s


def retirement_body(body, close):
    # Keep both call expressions intact. Shrink calls through the pool,
    # whereas destroy stores the selected function and calls it unbound.
    prefix = ''
    if close:
        explicit = re.search(r'arguments\.length(?:>0)?\?arguments\[0\]:null', body)
        if (not explicit or body.count('arguments[0]') != 1 or
                not re.fullmatch(r'\s*(?:const|let) [\w$]+=\(?', body[:explicit.start()])):
            raise ValueError('unknown pool destructor selection')
        prefix = 'const __rd=' + explicit[0] + ';'
        body = once(body, explicit[0], '__rd')
        alias = re.match(r'\s*(?:const|let) ([\w$]+)=__rd;', body)
        source = re.escape(alias[1]) if alias else r'\(?__rd\)?'
        select = re.search(r'(?:const|let) ([\w$]+)=' + source + r'\|\|this\._dtor\b', body)
        if (not select or body.count('this._dtor') != 1 or
                not re.search(r'this\._freePool\.length=0[,;]\s*this\._nextAvail=-1[,;]\s*super\.destroy\(\)\s*;?\s*$', body)):
            raise ValueError('unknown pool disposal')
        body = once(body, 'super.destroy()',
                    '(!__rt&&___s&&___s.beforeSuper(),super.destroy())')
        method, first = re.escape(select[1]), '0'
    else:
        suffix = re.search(r'this\._nextAvail-=([\w$]+)[,;]\s*this\._freePool\.length=this\._nextAvail\+1\s*;?\s*$', body)
        if not suffix or 'this._shrinkThreshold' not in body:
            raise ValueError('unknown pool shrink')
        method, first = r'this\._dtor', r'this\._nextAvail-' + re.escape(suffix[1]) + r'\+1'
    loop = (r'for\(let ([\w$]+)=' + first + r';\1<=this\._nextAvail;(?:\+\+\1|\1\+\+)\)\s*\{?\s*'
            r'(' + method + r'\(this\._freePool\[\1\]\))')
    step = re.search(loop, body)
    if not step or body.count('this._freePool[') != 1:
        raise ValueError('unknown retirement loop')
    checked = ('(__rt&&___s.retireSlot(__rt,' + step[1] + '),' + step[2] +
               ',__rt&&___s.afterDestructor(__rt))')
    body = once(body, step[2], checked)
    args = 'true,__rd' if close else 'false,null'
    return (prefix + 'const __rt=___s&&___s.beginRetirement(this,' + args + ');'
            'let __done=false;try{' + body + ';__done=true}finally{'
            'if(__rt)___s.finishRetirement(__rt,__done)}')


def pool_manager(s):
    # Support the linked ES class form only. In particular a base obtained
    # from an import or a host object does not prove which manager it uses.
    # Check one contiguous lexical block, including the actual swap helper.
    start = 'function fastRemoveAt('
    end = 'class To extends ScalableContainer {'
    if s.count(start) != 1 or s.count(end) != 1 or s.count('class To ') != 1:
        raise ValueError('unverified scalable manager scope')
    i, j = s.index(start), s.index(end)
    block = s[i:j]
    expected = '''
        function fastRemoveAt(array,index) {
            const length=array.length;
            if(index<0||index>=length){return;}
            array[index]=array[length-1]; array.length=length-1;
        }
        class ScalableContainer {
            constructor(){this._poolHandle=-1; scalableContainerManager.addContainer(this);}
            destroy(){scalableContainerManager.removeContainer(this);}
        }
        class ScalableContainerManager {
            constructor(){this._pools=[]; this._lastShrinkPassed=0; this.shrinkTimeSpan=5;}
            addContainer(pool){
                if(pool._poolHandle!==-1)return;
                pool._poolHandle=this._pools.length; this._pools.push(pool);
            }
            removeContainer(pool){
                if(pool._poolHandle===-1)return;
                this._pools[this._pools.length-1]._poolHandle=pool._poolHandle;
                fastRemoveAt(this._pools,pool._poolHandle); pool._poolHandle=-1;
            }
            tryShrink(){for(let i=0;i<this._pools.length;i++){this._pools[i].tryShrink();}}
            update(dt){
                this._lastShrinkPassed+=dt;
                if(this._lastShrinkPassed>this.shrinkTimeSpan){
                    this.tryShrink(); this._lastShrinkPassed-=this.shrinkTimeSpan;
                }
            }
        }
        const scalableContainerManager=new ScalableContainerManager();
    '''

    def tokens(text):
        return re.findall(r'[\w$]+|!==|===|>=|\|\||\+\+|\+=|-=|\S',
                          re.sub(r'/\*.*?\*/', ' ', text, flags=re.S))

    if tokens(block) != tokens(expected):
        raise ValueError('unverified scalable manager implementation')
    add = 'scalableContainerManager.addContainer(this);'
    remove = 'scalableContainerManager.removeContainer(this);'
    init = 'this._poolHandle = -1;'
    block = once(block, init, 'const __join=___s&&___s.beforeJoin(this);' + init)
    block = once(block, add, add + 'if(__join)___s.joined(this);')
    block = once(block, remove,
                 'const __move=___s&&___s.beforeRemove(this,scalableContainerManager,fastRemoveAt);'
                 + remove + 'if(__move)___s.removed(__move);')
    block += 'if(___s)___s.bindManager(scalableContainerManager,fastRemoveAt,ScalableContainer);\n'
    return s[:i] + block + s[j:]


def shared_disposal(s):
    # The two linked ES classes have different final writes. Keep the
    # original cleanup, including all user destructors, before the check.
    forms = (
        ('CachedArray', 'length, compareFn', 'cache',
         'this.length = 0; this.array.length = 0;'),
        ('RecyclePool', 'fn, size, dtor', 'recycle',
         'if (this._dtor) { for (let i = 0; i < this._data.length; i++) { '
         'this._dtor(this._data[i]); } } this._data.length = 0; this._count = 0;'),
    )
    for name, args, home, cleanup in forms:
        anchor = 'class ' + name + ' extends ScalableContainer {'
        if s.count(anchor) != 1 or s.count('class ' + name + ' ') != 1:
            raise ValueError('unknown shared container ' + name)
        start = s.index(anchor)
        end = s.index('\n}', start)
        block = s[start:end]
        ctor = anchor + '\n    constructor(' + args + ') {\n        super();'
        if (not block.startswith(ctor) or block.count('super(') != 1 or
                block.count('destroy(') != 2 or 'class ' in block[len(anchor):]):
            raise ValueError('unknown shared container scope ' + name)
        dispose = block[block.index('\n    destroy() {'):block.index('\n    tryShrink() {')]
        if ' '.join(dispose.split()) != 'destroy() { ' + cleanup + ' super.destroy(); }':
            raise ValueError('unknown disposal order ' + name)
        block = once(block, 'super.destroy();',
                     'if(___s)___s.beforeSuper("' + home + '");super.destroy();')
        s = s[:start] + block + s[end:]
    return s


def container_sources(s):
    # Manager, Pool and both shared class bodies have already passed the
    # structural checks. Bind each class at its own end, before any next
    # initializer. No reference to a later class in an earlier constructor.
    for name, key in (('To', 'pool'), ('CachedArray', 'cache'), ('RecyclePool', 'recycle')):
        start = s.index('class ' + name + ' extends ScalableContainer {')
        end = s.index('\n}', start) + 2
        block = s[start:end]
        if (start < s.index('___s.bindManager(') or end > s.index('___s.pin(') or
                block.count('{') != block.count('}') or
                block.count('super(') != 1 or 'class ' in block[6:] or
                re.search(r'\bstatic\b', block)):
            raise ValueError('unverified declaration ' + name)
        block = once(block, 'super();',
                     'if(___s)___s.beforeConstruct("' + key + '",new.target);super();')
        block += '\nif(___s)___s.bindType("' + key + '",' + name + ');'
        s = s[:start] + block + s[end:]
    return s


def pool_storage(s):
    # The model factory is the first argument of Pool. Keep the original
    # literal and all actual storage operations, including the preincrement.
    alloc = 'alloc(){if(this._nextAvail<0){'
    i = s.index(alloc)
    j = s.index('free(t){this._freePool[++this._nextAvail]=t}', i)
    first = s.rindex('constructor(', 0, i)
    init, take = s[first:i], s[i:j]
    literal = init.index('this._freePool=[]')
    # The storage constructor must belong to this exact subclass. Nothing
    # may intervene between base registration and creation of Pool storage.
    if (not s[:first].rstrip().endswith('class To extends ScalableContainer {') or
            not re.fullmatch(r'constructor\([\w$]+(?:,[\w$]+){3}\)\s*\{\s*super\(\);\s*', init[:literal])):
        raise ValueError('unverified Pool constructor scope')
    if (re.search(r'this\._(?:ctor|dtor|elementsPerBatch|nextAvail|shrinkThreshold|freePool)\b',
                  init[:literal]) or
            init.count('this._nextAvail=this._elementsPerBatch-1') != 1 or
            take.count('this._freePool.length=this._elementsPerBatch') != 1 or
            take.count('this._nextAvail=this._elementsPerBatch-1') != 1):
        raise ValueError('unknown pool storage layout')
    init = once(init, 'this._freePool=[]', 'this._freePool=___s?___s.bindStorage(this,arguments[0],[],arguments[2]):[]')
    # Form the original method reference before evaluating its argument.
    loop = r'for\(let ([\w$]+)=0;\1<this\._elementsPerBatch;(?:\+\+\1|\1\+\+)\)\{?'
    push = re.search(loop + r'this\._freePool\.push\(([\w$]+)\(\)\)', init)
    fill = re.search(loop + r'this\._freePool\[\1\]=this\._ctor\(\)', take)
    if not push or not fill or not init.startswith('constructor(' + push[2] + ','):
        raise ValueError('unknown pool batch loop')
    idx, ctor = push.groups()
    init = once(init, 'this._freePool.push(' + ctor + '())',
                '(___s?___s.storeAt(this,"push",' + idx + '):this)._freePool.push('
                '___s?___s.produced(this,"push",' + idx + ',' + ctor + '()):' + ctor + '())')
    take = once(take, alloc, 'alloc(){if(___s){___s.beforeTake(this);___s.storeAt(this,"begin")}if(this._nextAvail<0){')
    take = once(take, 'this._ctor()', '(___s?___s.produced(this,"fill",' + fill[1] +
                ',___s.refill(this)._ctor()):this._ctor())')
    take = once(take, 'return this._freePool[this._nextAvail--]',
                'return (___s?___s.storeAt(this,"read"):this)._freePool[this._nextAvail--]')
    s = s[:first] + init + take + s[j:]
    s = once(s, 'free(t){this._freePool[++this._nextAvail]=t}',
             'free(t){if(___s){___s.beforeWrite(this,t,false);___s.storeAt(this,"put",0,t)}this._freePool[++this._nextAvail]=t}')
    s = once(s, 'freeArray(t){this._freePool.length=',
             'freeArray(t){if(___s)___s.beforeWrite(this,null,true);this._freePool.length=')
    # Scope both methods to this Pool, never to a later class.
    match = re.search(r'(freeArray\(t\)\{[^{}]*\}\s*tryShrink\(\)\{)'
                      r'(.*?)(\}\s*destroy\(\)\{)(.*?super\.destroy\(\)\s*;?\s*)\}', s, re.S)
    if not match or 'class ' in match[0]:
        raise ValueError('unknown Pool retirement methods')
    return once(s, match[0], match[1] + retirement_body(match[2], False) +
                match[3] + retirement_body(match[4], True) + '}')


def instrument(s):
    i=s.index('$V=class extends yF{get shadowBias')
    j=s.index('_updateModelParams(){',i)
    b=s[i:j]
    def body(start,end,op):
        nonlocal b
        p=b.index(start)+len(start)
        q=b.index('}'+end,p)
        cur=b[p:q]
        b=b[:p]+op(cur)+b[q:]
    def wrap(k,old):
        if k==1:old=mesh_setter(old)
        if k in (0,1):old=once(old,'this._attachToScene()','___s.send(__p,this,1,"_attachToScene")')
        if k==2:old=once(old,'this._detachFromScene()','___s.send(__p,this,2,"_detachFromScene")')
        if k==3:
            old=once(old,'a.director.root.destroyModel(this._model)','___s.recycle(__p,a,this)')
            if '_morphInstance' in old:
                if old.count('this._morphInstance') != 2 or 'this._morphInstance.destroy()' not in old:
                    raise ValueError('unknown morph cleanup')
                old=old.replace('this._morphInstance','___s.noMorph(this)._morphInstance',1)
        return 'const __p=___s.open(this,'+str(k)+(','+'t' if k==1 else '')+');let __ok=false;try{'+old+';__ok=true}finally{___s.finish(__p,__ok)}'
    for k,start,end in [(0,'onEnable(){','onDisable()'),(1,'set mesh(t){','get model()'),(2,'onDisable(){','onDestroy()'),(3,'onDestroy(){','onGeometryChanged()')]:
        body(start,end,lambda old:wrap(k,old))
    body('onLoad(){','onRestore()',lambda old:old+';___s.loaded(this)')
    def update(old):
        if not re.search(r'(?<![\w$.])t=this\._model\b.*?(?<![\w$.])t\.destroy\(\)[,;]t\.initialize\(\)',old,re.S):
            raise ValueError('unknown Model.initialize sequence')
        old=once(old,'t.destroy()','___s.destroy(__p,t)')
        old=once(old,'t.initialize()','___s.modelReceiver(__p,t).initialize()')
        if 'this._mesh.struct' in old:
            old=once(old,'this._mesh.struct','___s.meshData(this._mesh).struct')
        for key in ('_updateUseLightProbe','_updateUseReflectionProbeType','_updateModelParams',
                    '_onUpdateLightingmap','_onUpdateLocalShadowBiasAndProbeId','_updateUseReflectionProbe',
                    '_updateReceiveDirLight','_onUpdateReflectionProbeDataMap','_onUpdateLocalReflectionProbeData'):
            if 'this.' + key + '(' in old:
                old=mesh_call(old,key)
        return 'const __p=arguments[0]&&___s.receive(this,arguments[0],0);'+old
    body('_updateModels(){','_updateReceiveDirLight()',update)
    light='this.onUpdateReceiveDirLight('
    if b.count(light)>2:
        raise ValueError('unknown light update sequence')
    b=b.replace(light,'___s.meshStep(this,"onUpdateReceiveDirLight").onUpdateReceiveDirLight(')
    body('_attachToScene(){','_detachFromScene()',lambda old:'const __p=___s.receive(this,arguments[0],1);'+once(once(old,'this._detachFromScene()','___s.send(__p,this,2,"_detachFromScene")'),'t.addModel(this._model)','___s.change(__p,t,2,this)'))
    b=once(b,'_detachFromScene(){','_detachFromScene(){const __p=___s.receive(this,arguments[0],2);')
    b=once(b,'this._model.scene.removeModel(this._model)','___s.change(__p,this._model.scene,1,this)')
    s=s[:i]+b+s[j:]
    s=morph_inputs(s,i)
    k=s.index('_updateUseReflectionProbe(){',i)
    end=s.index('}',k)
    s=s[:k]+mesh_call(s[k:end],'_updateReflectionProbeTexture')+s[end:]
    s=once(s,'h.internal.WebView=qzt}}}));','h.internal.WebView=qzt;___s.pin(lz,$y,To,a,CachedArray,RecyclePool)}}}));')
    # Bind the collection created in Root._ctor, never a later replacement.
    bank = re.search(r'this\._modelPools=(new Map(?:\(\))?)(?=[,;}])', s)
    if not bank or not s.index('$y._ctor=function(') < bank.start() < s.index('$y.createModel=function(t){'):
        raise ValueError('unknown Root model pool initialization')
    s=once(s,bank.group(), 'this._modelPools=___s.modelBank(' + bank[1] + ')')
    i=s.index('$y.createModel=function(t){')
    j=s.index('$y.createLight=',i)
    b=s[i:j]
    # Only the audited Root sequence is supported. The second lookup follows
    # ten calls into the constructor, so it must establish trust again.
    first='$y.createModel=function(t){let e=this._modelPools.get(t)'
    if (not b.startswith(first) or b.count('this._modelPools.get(t)')!=2 or
            b.count('this._modelPools')!=4 or
            not (b.index('this._modelPools.set(t,') < b.index('()=>new t,10,') <
                 b.rindex('this._modelPools.get(t)') < b.index('const i=e.alloc();') <
                 b.index('destroyModel=function(t){') < b.index('this._modelPools.get(t.constructor)'))):
        raise ValueError('unknown createModel lookup')
    b=b.replace('this._modelPools.get(t)',"___s.poolOwner(this,t,'get')._modelPools.get(t)")
    b=once(b,'this._modelPools.set(t,',"___s.poolOwner(this,t,'set')._modelPools.set(t,")
    b=once(b,'this._modelPools.get(t.constructor)',"___s.poolOwner(this,t,'return')._modelPools.get(t.constructor)")
    b=once(b,'const i=e.alloc();','const i=___s.take(e);')
    if not re.search(r'new To\(\(\)=>new t,10,([\w$]+)=>\1\.destroy\(\)\)',b):
        raise ValueError('unknown Root model destructor')
    b=once(b,'()=>new t,10,','___s.factory(()=>___s.construct(t)),10,')
    b=once(b,'return i.initialize(),i','return ___s.dispatchModel(i,e),i')
    b=once(b,'destroyModel=function(t){','destroyModel=function(t){const __p=___s.receive(this,arguments[1],3);')
    b=once(b,'e.free(t),t.scene&&t.scene.removeModel(t)','___s.free(__p,e,t),___s.attached(__p,t)&&___s.remove(__p,t)')
    b=once(b,'t.destroy()},','___s.destroy(__p,t)},')
    s=s[:i]+b+s[j:]
    return container_sources(pool_storage(shared_disposal(pool_manager(s))))


def publish_root(source):
    # Locate a business delegate only. This match supplies neither writer
    # coverage nor authority. Pilot checks both existing property descriptors
    # and requires the exact native-selected module before camera admission.
    writer = re.compile(
        r'(?<![\w$.])jsb\.buildRenderPipeline\s*=\s*'
        r'(function\s*\(\s*\)\s*\{\s*(?:'
        r'(?:const|let|var)\s+([\w$]+)\s*=\s*([\w$]+)\.director\s*;\s*\2'
        r'|([\w$]+)\.director)\.buildRenderPipeline\(\)\s*;?\s*\})')
    hits = list(writer.finditer(source))
    if len(hits) != 1 or source.count('jsb.buildRenderPipeline') != 1 or '___publish' in source:
        return source
    m = hits[0]
    director = m[3] or m[4]
    # Preserve the original assignment and its expression value. Do not
    # perform a second public property read, even for an accessor.
    return once(source, m[0], '((o,f,b)=>{o.buildRenderPipeline=f;___publish(o,f,b);return f})(jsb,' +
                m[1] + ',()=>{' + director + '.director.buildRenderPipeline()})')


def package(engine, mode, client=False):
    if mode not in (('Verify', 'Candidate') if client else ('Maintain', 'Verify')):
        raise ValueError('invalid package mode')
    js = once((HERE / 'controller.js').read_text('utf8'), '@S3_MODE@', mode)
    if client:
        js = once(js, '2/301202/1/compiled/static/receipt6/', '2/301301/5/compiled/static/receipt6/')
    marker = '// END S3 PEER\n'
    peer, controller = js.split(marker)
    factory = ('(function(){"use strict";let ___s;\n' + controller + '\n' + instrument(engine) +
               '\nreturn function install(a,b,c){if(___s||typeof install.inspectable!=="function")return false;'
               '___s=controller(a,b,c,install.inspectable);return true};})()')
    if client:
        factory = publish_root(factory)
        # Module evaluation may run the writer before install. Preserve
        # every publication in order, including a replacement and restore.
        factory = once(factory, 'let ___s;', 'let ___s,___pending=[],'
                       '___publish=(o,f,b)=>{___pending[___pending.length]=[o,f,b]};')
        factory = once(factory, 'function install(a,b,c){', 'function install(a,b,c,publish){')
        factory = once(factory, '___s=controller(',
                       '___publish=publish;for(let i=0;i<___pending.length;++i){'
                       'let p=___pending[i];publish(p[0],p[1],p[2])}___pending=null;___s=controller(')
    return (peer + marker + factory).encode('utf8')


def host_sources(signed, pin, client_mode=None):
    # Input must be the actual signed sources. Never rewrite that directory.
    src = {}
    for name, expected in SIGNED.items():
        text = (signed / name).read_text('utf8')
        if digest(text.encode()) != expected:
            raise ValueError('unexpected signed host input: ' + name)
        src[name] = text
    game = src['Game.cpp']
    start = game.index('        const char *mode = std::getenv("S2_MODE");')
    end = game.index('        std::fprintf(stderr, "S2 BOOT', start)
    game = game[:start] + '''        const bool enabled = s3FirstScript(filePath.c_str(), mainThread, &status, fixtureStatus());
''' + game[end:]
    game = once(game, 'FixtureStatus fixtureStatus();', '''FixtureStatus fixtureStatus();
bool s3FirstScript(const char *, std::thread::id, FixtureStatus, FixtureStatus);''')
    # A nested entry during the bootstrap window permanently disables it.
    game = once(game, '    }\n    cc::CocosApplication::runScript(filePath);',
                '    } else if (status().state == State::Undecided) { closeWindow(); }\n'
                '    cc::CocosApplication::runScript(filePath);')
    src['Game.cpp'] = game
    se = once(src['ScriptEngine.cpp'], '#include "Pilot.h"', '''#include "scene/instance-table/controlled-jsb/Bootstrap.h"
bool s3FirstScript(const char *path, std::thread::id thread, pilot::StatusFn game, pilot::StatusFn fixture) {
    try {
        return pilot::bootstrap(path, thread, game, fixture, "''' + pin + '''");
    } catch (...) {
        cc::scene::instanceTableStartup::closeWindow();
        return false;
    }
}''')
    # Keep the actual module and app on disk byte-identical to Off. Only
    # the authenticated engine evaluation may select the private overlay.
    se = once(se, 'auto *pin=engine ? (usingTable ? engine1 : engine0) : (usingTable ? app1 : app0);',
              'auto *pin=engine ? engine0 : app0;')
    check = r'if (!ok) {std::fprintf(stderr,"S2 FAIL package\n");return false;}'
    se = once(se, check, '''if (!ok) {
#if CC_USE_RENDER_INSTANCE_TABLE
            pilot::stop();
#endif
            return false;
        }
#if CC_USE_RENDER_INSTANCE_TABLE
        if (engine && usingTable && !pilot::selectSource(_isolate, source)) return false;
#endif''')
    # Descriptors and getPrototypeOf themselves trap on a Proxy. Supply a
    # non-dispatching predicate only to the authenticated private factory.
    # Keep pilot::install's own VM, script, context and one-shot checks.
    anchor = '#include "scene/instance-table/controlled-jsb/Bootstrap.h"'
    se = once(se, anchor, anchor + '''
static void s3Inspectable(const v8::FunctionCallbackInfo<v8::Value> &args) {
    if (!pilot::SI::active() || !pilot::sameVM(args.GetIsolate()) || !args.Length()) return;
    for (int n = 0; n < args.Length(); ++n) {
        auto v = args[n];
        if (!v->IsObject() || v->IsProxy() || v->IsModuleNamespaceObject()) return;
        auto obj = v.As<v8::Object>();
        if (obj->HasNamedLookupInterceptor() || obj->HasIndexedLookupInterceptor()) return;
    }
    args.GetReturnValue().Set(true);
}
static bool s3Install(v8::Local<v8::Context> ctx, int id, v8::Local<v8::Value> value) {
    auto *iso = ctx->GetIsolate();
    if (pilot::delivered || !pilot::SI::active() || !pilot::sameVM(iso) ||
        !value->IsFunction() || value->IsProxy()) return false;
    auto factory = value.As<v8::Function>();
    if (factory->ScriptId() != id || factory->GetCreationContextChecked() != ctx) return false;
    v8::Local<v8::Function> predicate;
    if (!v8::Function::New(ctx, s3Inspectable, {}, 1, v8::ConstructorBehavior::kThrow).ToLocal(&predicate) ||
        !factory->DefineOwnProperty(ctx, v8::String::NewFromUtf8Literal(iso, "inspectable"), predicate,
                                    v8::PropertyAttribute(v8::ReadOnly | v8::DontEnum | v8::DontDelete)).FromMaybe(false))
        return false;
    return pilot::install(ctx, id, value);
}''')
    install = 'if (!pilot::install(_context.Get(_isolate),v8Script->GetUnboundScript()->GetId(),maybeResult.ToLocalChecked())) return false;'
    se = once(se, install, install.replace('pilot::install', 's3Install').replace('return false;', '{ pilot::stop(); return false; }'))
    failed = '''
#if CC_USE_RENDER_INSTANCE_TABLE
        if (usingTable) pilot::stop();
#endif'''
    branch = '    if (maybeScript.IsEmpty()) {'
    se = once(se, branch, branch + failed)
    run = '        v8::MaybeLocal<v8::Value> maybeResult = v8Script->Run(_context.Get(_isolate));'
    se = once(se, run, run + '''
#if CC_USE_RENDER_INSTANCE_TABLE
        if (usingTable && maybeResult.IsEmpty()) pilot::stop();
#endif''')
    if client_mode is not None:
        if client_mode not in ('Verify', 'Candidate'):
            raise ValueError('unsupported client mode')
        compile_call = 'v8::Script::Compile(_context.Get(_isolate), source.ToLocalChecked(), &origin);'
        se = once(se, compile_call, """
#if CC_USE_RENDER_INSTANCE_TABLE
            (usingTable && !std::strcmp(fileName, "src/cocos-js/_virtual_cc-DYiBCcjw.js") &&
             cc::scene::instanceTableStartup::clientPaired())
                ? pilot::compileSelected(_context.Get(_isolate), source.ToLocalChecked(), &origin)
                :
#endif
            """ + compile_call)
        se = once(se, 'fixture, "' + pin + '");',
                  'fixture, "' + pin + '", cc::scene::instanceTableStartup::Mode::' + client_mode + ');')
    src['ScriptEngine.cpp'] = se
    return src


def prepare(args):
    pins = resources(args.root)
    raw = (args.root / PACK).read_bytes()
    if digest(raw) != pins[PACK]:
        raise ValueError('engine changed')
    body = package(raw.decode('utf8'), args.mode, args.client)
    sources = host_sources(args.signed, digest(body), args.mode if args.client else None)
    args.out.mkdir(exist_ok=False)
    for name, text in sources.items():
        (args.out / name).write_bytes(text.encode())
    (args.out / 'S3Pair.js').write_bytes(body)
    print(json.dumps({p.name: digest(p.read_bytes()) for p in args.out.iterdir()}, sort_keys=True))


def verify(args):
    # The caller supplies an independently reviewed frozen file-to-SHA256
    # manifest. Do not generate expected hashes from the candidate launch.
    resources(args.root)
    frozen = json.loads(args.manifest.read_bytes())
    files = [p for p in args.root.iterdir() if p.suffix.lower() in ('.exe', '.dll')]
    files.append(args.root / 'S3Pair.js')
    actual = {p.name: digest(p.read_bytes()) for p in files}
    if actual != frozen or args.image not in actual or not args.image.lower().endswith('.exe'):
        raise ValueError('image, dependency or package mismatch')
    print(json.dumps({'S2_P2_PACKAGE': OFF, 'S3C_IMAGE_SHA256': actual[args.image]}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    build = sub.add_parser('prepare')
    build.add_argument('root', type=Path)
    build.add_argument('signed', type=Path)
    build.add_argument('out', type=Path)
    build.add_argument('mode', choices=['Maintain', 'Verify', 'Candidate'])
    build.add_argument('--client', action='store_true', help='pair a direct Vulkan client (Verify or Candidate)')
    build.set_defaults(action=prepare)
    check = sub.add_parser('verify')
    check.add_argument('root', type=Path)
    check.add_argument('image')
    check.add_argument('manifest', type=Path)
    check.set_defaults(action=verify)
    options = parser.parse_args()
    options.action(options)
