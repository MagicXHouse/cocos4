'use strict';
// Offline mutations of complete traces; no change to the tested controller.
const fs=require('node:fs'), assert=require('node:assert/strict');
const target=['pin','throw-open','step-getter','throw-check'];
function detect(a){
    for(let i=0,off=false;i<a.length;i++){
        const e=a[i];
        if(e.value==='unexpected-getter')return {i,problem:'early-read'};
        if(e.type==='stop')off=true;
        if(e.type==='unknown'&&!off)return {i,problem:'late-stop'};
        if(off&&['inspect','read','issue','register','step'].includes(e.type))return {i,problem:'extra'};
    }
    return null;
}
for(const f of target){
    const raw=fs.readFileSync(process.argv[2]+f+'.stdout','utf8').split(/\r?\n/);
    const r=raw.filter(s=>s.startsWith('{')).map(JSON.parse).at(-1);
    const ev=r.events,index=ev.findIndex(e=>e.type==='stop');
    assert(index>=0);assert.equal(detect(ev),null);
    const before=ev.slice(0,index),after=ev.slice(index);
    for(const [problem,i,event] of [
        ['early-read',index,{type:'read',value:'unexpected-getter'}],
        ['late-stop',index,{type:'unknown',value:'callback'}],
        ['extra',index+1,{type:'read',value:'admission'}]
    ]){
        const altered=ev.slice();altered.splice(i,0,event);
        const actual=detect(altered);
        assert.deepEqual(actual,{i,problem});
        console.log(JSON.stringify({f,expected:{i,problem},actual,event,source:ev[index]}));
    }
}
