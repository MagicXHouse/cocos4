'use strict';
// No calls to pin/ready. Export constructors and the post-execute continuation
// as data. The only pin call in this VM is inserted by the real assembler.
const fs=require('node:fs'),assert=require('node:assert/strict'),path=require('node:path');
const root=path.resolve(__dirname,'../../../../..');
const ts=require(path.join(root,'node_modules/typescript/lib/typescript.js'));
const get=(file,l,r)=>fs.readFileSync(path.join(root,file),'utf8').split(/\r?\n/).slice(l-1,r).join('\n');
const src=get('cocos/core/event/callbacks-invoker.ts',34,173);
const render=get('cocos/rendering/custom/define.ts',861,881);
const texts={
 none:'',
 first:src.slice(0,src.indexOf('32);')+4),
 callback:src,
 custom:render,
 cache:'const ordinaryCache=new CachedArray(2);',
 mixed:src+'\n'+render+'\nconst ordinaryCache=new CachedArray(2);'
};
for(const [name,s] of Object.entries(texts)){
    const js=ts.transpileModule(s,{compilerOptions:{target:ts.ScriptTarget.ES2020,module:ts.ModuleKind.ESNext,removeComments:true},
        reportDiagnostics:true});
    assert.deepEqual(js.diagnostics,[]);
    const bound=js.outputText.replace(/^export /gm,'').replace(/\bnew Pool\(/g,'new To(');
    fs.writeFileSync(name+'.source.ts',s,{flag:'wx'});
    fs.writeFileSync(name+'.compiled.js',js.outputText,{flag:'wx'});
    fs.writeFileSync(name+'.bound.js',bound,{flag:'wx'});
    console.log(name,bound.match(/new (To|CachedArray|RecyclePool)\(.+/g));
}
