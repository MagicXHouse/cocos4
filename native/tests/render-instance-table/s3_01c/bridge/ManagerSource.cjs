'use strict';
// Independent source link, never import another VM's base or singleton.
const fs = require('node:fs');
const crypto = require('node:crypto');
const assert = require('node:assert/strict');
const path = require('node:path');
const root = path.resolve(__dirname, '../../../../..');
const source = (name, digest) => {
    const buf = fs.readFileSync(path.join(root,name));
    assert.equal(crypto.createHash('sha256').update(buf).digest('hex'),digest,name);
    return buf.toString('utf8');
};
const tsName='node_modules/typescript/lib/typescript.js';
source(tsName,'2e78d8d8d3b631646830e478dbee1ca109474840fe5ed7ca6c5b418f2e20b1a2');
const ts=require(path.join(root,tsName));
const array=source('cocos/core/utils/array.ts','bf32133c5738de747af5a98219418b4afd65693118ac8e2a9c6a01ddf69eae7b');
const manager=source('cocos/core/memop/scalable-container.ts','849dd9b0d129e9982a05c4e4f5cef34f7b8dfe11821f8fe1faa57bf78cae4c6c');
const tree=ts.createSourceFile('array.ts',array,ts.ScriptTarget.Latest,true);
const [fn]=tree.statements.filter(n=>ts.isFunctionDeclaration(n)&&n.name?.text==='fastRemoveAt');
assert(fn);
const cache=source('cocos/core/memop/cached-array.ts','6a4c196f92391a097528c99986d4eacaaec8c8a7d4e35ab9ad60ee317811bdfa');
const recycle=source('cocos/core/memop/recycle-pool.ts','d3c9ff466ff780f1f03fcac97a451cb1ac6ef043a59789fb60f3e59e1de4e339');
const outputs={};
function save(file,text) {
    fs.writeFileSync(file,text,{flag:'wx'});
    outputs[file]=crypto.createHash('sha256').update(text).digest('hex');
}
function emit(name,tsSource,imports,decls) {
    save(name+'.ts',tsSource);
    const js=ts.transpileModule(tsSource,{compilerOptions:{target:ts.ScriptTarget.ES2020,
        module:ts.ModuleKind.ESNext,removeComments:true,useDefineForClassFields:false},reportDiagnostics:true});
    assert.deepEqual(js.diagnostics,[]);
    const text=js.outputText.replace(/\r\n/g,"\n");
    save(name+'.compiled.js',text);
    assert.deepEqual(text.match(/^import .+;$/gm)||[],imports);
    const linked=text.replace(/^import .+;\n/gm,'').replace(/^export /gm,'');
    const ast=ts.createSourceFile(name+'.js',linked,ts.ScriptTarget.ES2020,true);
    assert.deepEqual(ast.statements.map(n=>n.name?.text??n.declarationList.declarations[0].name.text),decls);
    save(name+'.linked.js',linked);
    return linked;
}
const fast=emit('fastRemoveAt',fn.getText(tree),[],['fastRemoveAt']);
const base=emit('manager',manager,["import { fastRemoveAt } from '../utils/array';"],
                ['ScalableContainer','ScalableContainerManager','scalableContainerManager']);
const shared=(name,src)=>emit(name,src,["import { ScalableContainer } from './scalable-container';"],[name]);
const other=shared('CachedArray',cache)+shared('RecyclePool',recycle);
const fixture=fs.readFileSync(path.join(__dirname,'ExpressionSample.js'),'utf8');
function insert(text,tag,body) {
    assert.equal(text.split(tag).length,2);
    return text.replace(tag,()=>body);
}
let linked=insert(fixture,'/* QA:manager */',fast+base);
linked=insert(linked,'/* QA:shared */',other);
save('linked.js',linked);
console.log(JSON.stringify({typescript:ts.version,outputs}));
