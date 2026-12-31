'use strict';
const assert=require('node:assert/strict');
const {run,mode,difference}=require('./ExpressionTests.cjs');
const total=stages=>Object.entries(stages).reduce((sum,[k,s])=>{
    if(k==='U')return sum;
    sum.query+=s.query;sum.wrap+=s.wrap;sum.total+=s.wrap+s.query;
    sum.afterStop+=s.offQuery;sum.checks+=s.storeChecks||0;
    return sum;
},{query:0,wrap:0,total:0,checks:0,afterStop:0});
let failures=0;
for(const name of ['attached','complete','nullMesh','exhaust','allOff']){
    const record={mode,name};
    try{
        for(const v of ['old','r6','r7','r8','r9','r10']){
            const z=run(v,name);
            record[v]={...z,counts:total(z.cost),U:z.cost.U};
            assert(!z.live && !z.extra.length);
            assert.equal(difference(record.old,z),null);
            if(v==='old')assert.equal(record[v].counts.total,0);
            else {
                const expected=name==='exhaust'?[]:name==='attached'?[0,4]:name==='allOff'?[0]:[0,1,2,3,0,4];
                assert.deepEqual(z.accepted,expected);
                assert.equal(z.active,name!=='allOff');
                assert.equal(z.cost.U.wrap,0);
                if(!z.active)assert.equal(z.cost.U.offQuery,z.cost.U.query);
            }
        }
        record.pass=true;
    }catch(e){record.pass=false;record.first=e.message;failures++;console.error('FIRST',name,e.stack)}
    console.log(JSON.stringify(record));
}
if(failures)process.exitCode=1;
