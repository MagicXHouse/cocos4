"""Transform one independent business fixture using each actual assembler.
Run from a fresh evidence directory. No signed assets, game launch, or pin changes.
"""
from pathlib import Path
import json
import runpy
import sys
import hashlib

sample = Path('linked.js').read_text('utf8')
# Optional cost comparison only. Keep real inheritance and omit five engine lighting
# helpers, bounding and world updates. The full correctness fixture is untouched.
if '--meter' in sys.argv:
    import re
    sample = re.sub(r'if\(this\._mesh\)\{const info=.*?\n', '', sample)
    for key in ['_updateUseReflectionProbeType','_onUpdateLightingmap','_onUpdateLocalShadowBiasAndProbeId',
                '_onUpdateReflectionProbeDataMap','_onUpdateLocalReflectionProbeData']:
        sample = sample.replace('this.' + key + '()', '')
        sample = re.sub(key + r'\(\)\{[^}]*\}', '', sample)
    Path('meter-source.js').write_bytes(sample.encode())

def digest(data):
    return hashlib.sha256(data).hexdigest()

print(json.dumps({'sample': digest(sample.encode())}))
import json
pins = {
    'r5': ('3871eaa082a97df29d215cc0db0cbc7e06e73b4e3ffbb04db92b76ddc3a6525e',
           '9aab5d9a8074a9192230158085cf2e3a0e2d437b9df30f94041ebeb5753c1b1c'),
    'r6': ('ffa396a4ff318d0fea4425ca06bd122423e875aad268375fea248f85d6b5490a',
           'd21fdf0836e360563fff846de95d0198611858618f4727651fc1f5b08d10be03'),
    'r7': ('9a08f57970cff0a2ba728f594c2d00214b60fa4426d0aaf730ae0e1b53fa0ddb',
           '4e1fe2cffab77a1e2b7db52df0b876c45398f97d7b486936acbb310285cbcfe3'),
    'r8': ('1cc129d80803b945304996669aeb593bcff0fdf52b1787827362b339fb074c3f',
           'dc5fc5211a5682e4d2f1714c45ab6ce820b05663e3ae4d7980ab4de19b6a168b'),
    'r9': ('ffa50c12cb47d923fd865f7890ab183cdfc73e222d0e907d339cca4112e5ed44',
           '1c4f7a3b71eb4ba06267f2b9d4ea7a3fce53fa3f2c56226472225b17691f6a32'),
    'r10': ('bac4c854bb592903eae8bd1e269723f1b82a91861e4acf3e1847978ac9c2d201', '6f41337d0cdc19f3692be5b9d5b62441144487a3c84da69adab667ea0c936607'),
    'p1': ('34d53aa514eca50c49a389e69a4b8eb8aef9a0fbf626c11ddbac606893915693', 'f0a6d2a089b3d19f97b0696f98db877d5d618a8ec66019c9eb885584e071347a'),
}
verified = {}
for version, directory in [('r5', Path('r5')), ('r6', Path('r6')), ('r7', Path('r7')), ('r8', Path('r8')), ('r9',Path('r9')), ('p1',Path('p1')), ('r10',Path(sys.argv[1]))]:
    pair = tuple(digest((directory / f).read_bytes()) for f in ('controller.js', 'assemble.py'))
    if pair != pins[version]:
        raise ValueError('unverified version ' + version)
    verified[version] = directory
if 'super.destroy()' not in sample or 'extends Scalable' not in sample:
    raise ValueError('missing real manager path')
versions = {'sample':digest(sample.encode()), 'sources':pins, 'outputs':{}}
for version, directory in verified.items():
    src = directory / 'assemble.py'
    a = runpy.run_path(str(src))
    assert a['HERE'] == directory.resolve()
    instrumented = a['instrument'](sample)
    assert sample != instrumented
    with Path(version + '-instrumented.js').open('xb') as f:
        f.write(instrumented.encode())
    for mode in ('Maintain', 'Verify'):
        buf = a['package'](sample, mode)
        assert buf.count(instrumented.encode()) == 1
        assert buf.count(b'// END S3 PEER\n') == 1
        name = version + '-' + mode + '.js'
        with Path(name).open('xb') as f:
            f.write(buf)
        versions['outputs'][name] = digest(buf)
        print(json.dumps(dict(name=name, sha256=digest(buf), assembler=digest(src.read_bytes()),
                              controller=digest((directory / 'controller.js').read_bytes()))))

with Path('versions.json').open('x',encoding='utf8') as f:
    json.dump(versions, f, indent=2)
