const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const source=fs.readFileSync(path.join(__dirname,'../crates/hub/static/index.html'),'utf8');
for(const match of source.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g))new vm.Script(match[1]);
const node={innerHTML:''},ctx={ACT:{},t:s=>s,can:()=>false,I18N:{dict:null},$:()=>node,num:v=>v==null?'—':String(v)};
vm.createContext(ctx);
vm.runInContext(source.slice(source.indexOf('const ESC_MAP'),source.indexOf('/* ---------- Langue'))+
 source.slice(source.indexOf('function html('),source.indexOf('const attr ='))+
 source.slice(source.indexOf('function setHTML('),source.indexOf('/* ---------- Formats'))+
 source.slice(source.indexOf('function renderRedundancy('),source.indexOf('function renderServer(')),ctx);
const report={node:'site-test',hub:{role:'active',generation:1,authority_revoked:false,replication_lag_seconds:null},ginan:{phase:'converging',generation:1,worker:'test-worker'}};
let checks=0;
for(const state of ['unconfigured','unavailable','invalid','stale']) {
 ctx.renderRedundancy({state,report}); assert(!node.innerHTML.includes('site-test'));checks++;
}
ctx.renderRedundancy(null);assert(node.innerHTML.includes('Rapport indisponible'));checks++;
ctx.renderRedundancy({state:'recent',report});assert(node.innerHTML.includes('Convergence à froid'));assert(node.innerHTML.includes('Principal'));checks++;
report.hub.authority_revoked=true;
ctx.renderRedundancy({state:'recent',report});assert(node.innerHTML.includes('Bloqué'));assert(!node.innerHTML.includes('Principal'));checks++;
report.node='<script>bad</script>';report.ginan.worker='<img src=x>';
ctx.renderRedundancy({state:'recent',report});assert(!node.innerHTML.includes('<script>'));assert(!node.innerHTML.includes('<img'));checks++;
assert(!node.innerHTML.includes('<button'));checks++;
const en=JSON.parse(fs.readFileSync(path.join(__dirname,'../crates/hub/static/i18n/en.json'),'utf8'));
assert.equal(en['Redondance Hub et calcul'],'Hub and compute redundancy');checks++;
console.log(`PASS ${checks} redundancy rendering checks (DOM substitutes; no browser claim)`);
(async()=>{
 const dialogs=[],calls=[];let confirmed=false;
 Object.assign(ctx,{S:{gen:1},alive:g=>g===ctx.S.gen,busy:(_el,f)=>f(),openDialog:x=>dialogs.push(String(x)),closeDialog:()=>{},toast:()=>{},confirmBox:async()=>confirmed,crypto:{randomUUID:()=> '00000000-0000-4000-8000-000000000001'}});
 ctx.api=async(url,opts)=>{calls.push({url,opts});return {available:true,status:{role:'standby',generation:4}};};
 await ctx.ACT['failover-control-open']({});assert(dialogs[0].includes('data-generation="4"'));
 await ctx.ACT['failover-command']({dataset:{command:'promote',generation:'4'}});assert.equal(calls.length,1);
 confirmed=true;ctx.api=async(url,opts)=>{calls.push({url,opts});return {outcome:'uncertain'};};
 await ctx.ACT['failover-command']({dataset:{command:'promote',generation:'4'}});
 assert.equal(calls.length,2);assert.equal(calls[1].opts.body.expected_generation,4);assert.equal(calls[1].opts.body.command,'promote');assert(calls[1].opts.body.request_id);
 await ctx.ACT['failover-command']({dataset:{command:'shell',generation:'4'}});assert.equal(calls.length,2);
 ctx.api=async()=>{ctx.S.gen++;return {available:true,status:{role:'active',generation:5}};};
 await ctx.ACT['failover-control-open']({});assert.equal(dialogs.length,1);
 console.log('PASS: failover confirmation, exact generation/UUID, no uncertain retry, stale navigation (DOM/API substitutes)');
})().catch(e=>{console.error(e);process.exitCode=1;});

