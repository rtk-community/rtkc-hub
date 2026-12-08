const fs=require('fs'),vm=require('vm'),assert=require('assert');
const s=fs.readFileSync(require('./hub-statique.cjs')('index.html'),'utf8');assert(!s.includes('name="dataset"'));let posts=[],result={textContent:''},decision=true;
const c={SUBMIT:{},S:{gen:1},alive:g=>g===c.S.gen,can:()=>true,bytes:String,num:String,subnav:()=>'',setHTML:()=>{},t:x=>x,toast:()=>{},$:()=>result,crypto:{randomUUID:()=> '00000000-0000-4000-8000-000000000001'},confirmBox:async()=>decision,FormData:class{get(k){return {data_id:'archives',target:'ssd-one'}[k];}},api:async(p,o)=>{posts.push({p,body:o.body});if(o.body.command==='preview')return {plan_token:'a'.repeat(64),files:1,bytes:12};return {phase:'applied',original_retained:true,applied:true};}};
vm.createContext(c);vm.runInContext(s.slice(s.indexOf('async function viewStorage('),s.indexOf('async function loadBasePublicCasters')),c);
(async()=>{
 let field={disabled:false};let f={dataset:{revision:'5'},querySelector:()=>field};
 decision=false;await c.SUBMIT['storage-move'](f);assert.equal(posts.length,1);assert(!field.disabled);
 posts=[];decision=true;await c.SUBMIT['storage-move'](f);assert.equal(posts.length,2);assert.equal(posts[1].body.confirmed,true);assert.equal(posts[1].body.plan_token,'a'.repeat(64));assert(field.disabled);assert.match(result.textContent,/original conservé/);
 await c.SUBMIT['storage-move'](f);assert.equal(posts.length,2);
 posts=[];field={disabled:false};f={dataset:{revision:'5'},querySelector:()=>field};await c.SUBMIT['resource-apply'](f);assert.equal(posts.length,1);assert.equal(posts[0].p,'/host/resources/apply');assert.equal(posts[0].body.expected_revision,5);assert(field.disabled);
 await c.SUBMIT['resource-apply'](f);assert.equal(posts.length,1);
 posts=[];field={disabled:false};c.api=async()=>{throw Error('lost ACK');};await c.SUBMIT['resource-apply'](f);assert(field.disabled);
 console.log('PASS maintenance UI: preview-before-confirm, cancel without action, exact token/revision, no duplicate or retry after lost ACK.');
})().catch(e=>{console.error(e);process.exitCode=1;});
