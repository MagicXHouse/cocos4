"""Adversarial linkage inputs for the independent TS fixture only.
Run in a new evidence folder with paths to r9, r10 p2 and the linked fixture."""
import hashlib
import json
import runpy
import sys
from pathlib import Path

def sha(data):
    return hashlib.sha256(data).hexdigest()

inputs = [Path(a) for a in sys.argv[1:]]
base = inputs[2].read_text(encoding='utf-8')
assert sha(base.encode()) == json.loads(inputs[2].with_name('versions.json').read_bytes())['sample']
edits = {
    'hidden-base': ('class To extends ScalableContainer {', 'class To extends fixture.Scalable {'),
    'wrong-singleton': ('= new ScalableContainerManager();', '= fixture.unrelated;'),
    'nested-scope': ('class ScalableContainerManager {', 'const f = () => { return 3; }; class ScalableContainerManager {'),
    'different-manager': ('scalableContainerManager.removeContainer(this);', 'fixture.manager.removeContainer(this);'),
    'no-fast': ('fastRemoveAt(this._pools, pool._poolHandle);', 'this._pools.splice(pool._poolHandle,1);'),
    'wrong-tail': ('this._pools[this._pools.length - 1]', 'this._pools[0]'),
    'bad-swap': ('array[index] = array[length - 1];', 'array[index] = array[0];'),
    'no-truncate': ('array.length = length - 1;', 'array.length = length;'),
    'extra-base': ('class To extends ScalableContainer {', 'class To extends ScalableContainer { /* no */ } class To2 extends ScalableContainer {'),
    'split-ctor': ('constructor(make,n,dtor,threshold){','}\nclass Other extends ScalableContainer { constructor(make,n,dtor,threshold){'),
    'after-super': ('super();this._freePool=[];', 'super(); fixture.business("unexpected");this._freePool=[];'),
    'other-storage': ('this._pools = [];','this._pools = fixture.external;'),
    'before-remove': ('scalableContainerManager.removeContainer(this);','fixture.event();scalableContainerManager.removeContainer(this);'),
    'shadow-fast': ('removeContainer(pool) {','removeContainer(pool) { const fastRemoveAt=fixture.other;'),
}
variants = {'valid':base}
for name,(a,b) in edits.items():
    assert base.count(a)==1, (name,base.count(a))
    variants[name] = base.replace(a,b)
def mutate(key,left,right):
    assert base.count(left)==1,key
    variants[key]=base.replace(left,right)
for kind,cls in [('cache','CachedArray'),('recycle','RecyclePool')]:
    block=inputs[2].with_name(cls+'.linked.js').read_text('utf8')
    for label,match,repl in [
            ('static','    destroy() {','    static destroy() {'),
            ('last','super.destroy();','fixture.extra(); super.destroy();'),
            ('unlinked','extends ScalableContainer','extends fixture.other'),
            ('pre','super();','fixture.unknown();super();')]:
        assert block.count(match)==1
        mutate(kind+'-'+label,block,block.replace(match,repl))
mutate('init','this._poolHandle = -1;', 'fixture.enter();this._poolHandle = -1;')
mutate('add','scalableContainerManager.addContainer(this);','fixture.addContainer(this);')
mutate('append','this._pools.push(pool);','this._pools.unshift(pool);')
mutate('list','this._pools = [];','this._pools = new Array();')
mutate('order','pool._poolHandle = this._pools.length;\n        this._pools.push(pool);',
       'this._pools.push(pool);pool._poolHandle = this._pools.length-1;')
mutate('static-pool', 'class To extends ScalableContainer {', 'class To extends ScalableContainer { static { fixture.danger(); }')
mutate('recycle-without-super','constructor(fn, size, dtor) {\n        super();','constructor(fn, size, dtor) {')
mutate('late-super','super();this._freePool=[];','fixture.change();super();this._freePool=[];')
assert len(variants)==31
for name,src in variants.items():
    with Path(name+'.js').open('xb') as f:
        f.write(src.encode())
pins=[('1c4f7a3b71eb4ba06267f2b9d4ea7a3fce53fa3f2c56226472225b17691f6a32', 'ffa50c12cb47d923fd865f7890ab183cdfc73e222d0e907d339cca4112e5ed44'), ('6f41337d0cdc19f3692be5b9d5b62441144487a3c84da69adab667ea0c936607', 'bac4c854bb592903eae8bd1e269723f1b82a91861e4acf3e1847978ac9c2d201')]
for stage,folder,pin in zip(('r9','r10'),inputs,pins):
    path=folder/'assemble.py'
    assert sha(path.read_bytes())==pin[0]
    assert sha((folder/'controller.js').read_bytes())==pin[1]
    module=runpy.run_path(str(path))
    for mode in ('Maintain','Verify'):
        for label,src in variants.items():
            error=None
            try:
                buf=module['package'](src,mode)
                assert buf.count(module['instrument'](src).encode())==1
            except ValueError as err:
                error=str(err)
            print(json.dumps(dict(stage=stage,mode=mode,label=label,sha=sha(src.encode()),denial=error)))
            if label=='valid':
                assert not error
            else:
                assert error, label
