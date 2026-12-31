"""Run with -I -B. No game launch, no replacement hashes or generated bindings."""
import hashlib
import json
from pathlib import Path
import re
import runpy
import sys
from types import SimpleNamespace

here = Path(sys.argv[1])
source = Path('signed')
adapter = Path('adapter')
a = runpy.run_path(str(here / 'assemble.py'))
sha = lambda b: hashlib.sha256(b).hexdigest()
off = json.loads((source / 'off.json').read_bytes())
bootstrap = (here / 'Bootstrap.h').read_text('utf8')
pins = (source / 'Pins.h').read_text('utf8')
fixed = '8bc68eeda43e5dcab348daae4ad12e1270f7c9928e1a8ceea7075a03162f81d6'


def check(label, actual, expected):
    if actual != expected:
        raise AssertionError(f'FIRST {label} expected={expected!r} actual={actual!r}')
    print(label, actual)


def reject(label, fn, reason):
    try:
        fn()
    except ValueError as err:
        if reason not in str(err):
            raise
        print('DENIED', label, err)
        return
    raise AssertionError('FIRST accepted ' + label)


check('Off count', len(off), 80)
check('Off digest', sha(json.dumps(off, sort_keys=True).encode()), fixed)
check('assembly pin', a['OFF'], fixed)
check('resource pin', f'RESOURCE_SET[] = "{fixed}"' in bootstrap, True)
for key, name, path in [('engine0', 'ORIGINAL_ENGINE', 'Resources/src/cocos-js/_virtual_cc-DYiBCcjw.js'),
                        ('app0', 'ORIGINAL_APP', 'Resources/application.js')]:
    data = re.search(key + r'[^{}]*\{([^{}]+)\}', pins).group(1)
    digest = bytes(int(i.strip(), 0) for i in data.split(',') if i.strip()).hex()
    check(key, off[path], digest)
    check(name, f'{name}[] = "{digest}"' in bootstrap, True)
check('file set', sorted(a['SIGNED']), sorted(['Game.cpp', 'ScriptEngine.cpp', 'Fixture.h', 'Pins.h']))


class WrongFile:
    def __init__(self, name):
        self.name = name

    def __truediv__(self, file):
        if file != self.name:
            return source / file
        return SimpleNamespace(read_text=lambda enc: (source / file).read_text(enc) + ' ')


# Pin of the test controller alone: compile-only adapter, never a verified package.
test_pin = sha((here / 'controller.js').read_bytes())
for name in sorted(a['SIGNED']):
    check(name, sha((source / name).read_bytes()), a['SIGNED'][name])
    reject(name, lambda: a['host_sources'](WrongFile(name), test_pin), 'unexpected signed host input: ' + name)
for mode in ('Off', '', 'verify'):
    reject('mode=' + mode, lambda: a['package']('', mode), 'invalid package mode')
for mode in ('Maintain', 'Verify'):
    reject('no module ' + mode, lambda: a['package']('', mode), 'substring not found')
for bad in ('', 'anchoranchor'):
    reject('missing/ambiguous', lambda: a['once'](bad, 'anchor', ''), 'anchor')
for case in ('missing', 'partial', 'foreign'):
    tmp = Path(case)
    tmp.mkdir()
    if case != 'missing':
        (tmp / 'Resources').mkdir()
        (tmp / 'Resources' / 'application.js').write_bytes(b'not a signed resource')
    if case == 'foreign':
        (tmp / 'Resources' / 'unknown.txt').write_text('extra')
        (tmp / 'S3Pair.js').write_bytes((source / 'controller.js').read_bytes())
    args = SimpleNamespace(root=tmp, mode='Maintain', signed=source, out=tmp / 'out',
                           image='untrusted.exe', manifest=source / 'off.json')
    for fn in ('resources', 'prepare', 'verify'):
        reject(case + ' ' + fn, lambda: a[fn](tmp if fn == 'resources' else args), 'complete signed Off')
    check(case + ' no output', args.out.exists(), False)

result = a['host_sources'](source, test_pin)
for name, part in [('Game.cpp', 's3FirstScript(filePath.c_str()'), ('Game.cpp', 'State::Undecided) { closeWindow(); }'),
                   ('ScriptEngine.cpp', test_pin), ('ScriptEngine.cpp', 'auto *pin=engine ? engine0 : app0;'),
                   ('ScriptEngine.cpp', 'pilot::selectSource(_isolate, source)'),
                   ('ScriptEngine.cpp', 'if (usingTable && maybeResult.IsEmpty()) pilot::stop();')]:
    check(part, result[name].count(part), 1)
adapter.mkdir()
for name, text in result.items():
    (adapter / name).write_bytes(text.encode())
    print('COMPILE_ONLY', name, sha(text.encode()))
for part in ('!v->IsObject()', 'v->IsProxy()', 'v->IsModuleNamespaceObject()',
             'obj->HasNamedLookupInterceptor()', 'obj->HasIndexedLookupInterceptor()',
             's3Install(_context.Get(_isolate)', 'factory->DefineOwnProperty(',
             'return pilot::install(ctx, id, value);'):
    check(part, result['ScriptEngine.cpp'].count(part), 1)
print('PASS input guards only. Candidate Game.h located. Complete Off tree missing; host not run.')
