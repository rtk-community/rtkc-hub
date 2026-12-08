const fs=require('fs'),vm=require('vm'),assert=require('assert');
const source=fs.readFileSync(require('path').join(__dirname,'../crates/hub/static/index.html'),'utf8');
for(const match of source.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g))new vm.Script(match[1]);
const start=source.indexOf('function parseInvitationBatch('),end=source.indexOf("SUBMIT['pairing-accept']",start);
assert(start>0&&end>start);
const entry={id:'si-test',station_id:'station-1',mountpoint:'TEST',secret_sha256:'a'.repeat(64),scopes:['status:read'],expires_at:'2026-11-09T00:00:00Z'};
const batch={id:'sb-test',entries:[entry]};
let checks=0;
function setup(){
 const field={disabled:false},result={textContent:''},calls=[];
 const ctx={S:{gen:1,token:'synthetic',reload:async()=>{}},SUBMIT:{},SCOPE_FR:{'status:read':'read'},Set,Date,JSON,Object,Number,Error,
  alive:g=>ctx.S.gen===g,t:s=>s,$:()=>result,api:async(path,options)=>{calls.push({path,options});}};
 vm.createContext(ctx);vm.runInContext(source.slice(start,end),ctx);
 const form={elements:{batches:{files:[]}},querySelector:()=>field,reset(){this.resetCalled=true;}};
 return {ctx,form,field,result,calls};
}
function file(value){return {size:JSON.stringify(value).length,text:async()=>JSON.stringify(value)};}
(async()=>{
 let x=setup();assert.equal(x.ctx.parseInvitationBatch(JSON.stringify(batch)).id,batch.id);checks++;
 for(const bad of [{...batch,secret:'private'}, {secret:'private'}, {...batch,entries:[]}, {...batch,entries:[{...entry,secret:'private'}]}, {...batch,entries:[{...entry,scopes:['bad']}]}, {...batch,entries:[entry,entry]}, {...batch,entries:[{...entry,secret_sha256:'bad'}]}]){
  assert.throws(()=>x.ctx.parseInvitationBatch(JSON.stringify(bad)));checks++;
 }
 x.form.elements.batches.files=[file(batch),file({...batch,id:'second',entries:[{...entry,id:'si-second',station_id:'station-2'}]})];
 await x.ctx.SUBMIT['invitations-import'](x.form);assert.equal(x.calls.length,2);assert(x.form.resetCalled);assert(!x.field.disabled);checks++;
 for(const files of [[file(batch),file({secret:'private'})],[file(batch),file(batch)],[file(batch),file({...batch,id:'second'})],[{size:131073,text:async()=>JSON.stringify(batch)}]]){
  x=setup();x.form.elements.batches.files=files;await x.ctx.SUBMIT['invitations-import'](x.form);assert.equal(x.calls.length,0);assert(!x.field.disabled);checks++;
 }
 x=setup();x.form.elements.batches.files=[file(batch),file({...batch,id:'second',entries:[{...entry,station_id:'station-2'}]})];
 x.ctx.api=async()=>{if(x.calls.length)throw new Error('synthetic failure');x.calls.push({});};
 await x.ctx.SUBMIT['invitations-import'](x.form);assert(x.result.textContent.includes('1.'));assert(!x.form.resetCalled);assert(!x.field.disabled);checks++;
 x=setup();x.form.elements.batches.files=[{size:10,text:async()=>{x.ctx.S.gen++;return JSON.stringify(batch);}}];
 await x.ctx.SUBMIT['invitations-import'](x.form);assert.equal(x.calls.length,0);checks++;
 x=setup();x.field.disabled=true;x.form.elements.batches.files=[file(batch)];await x.ctx.SUBMIT['invitations-import'](x.form);assert.equal(x.calls.length,0);checks++;
 // Exercise actual templates and pagination with API/DOM substitutes, not a browser qualification.
 const nodes={},paths=[];const node=s=>nodes[s]||(nodes[s]={innerHTML:'',disabled:false,contains:()=>false});
 const c={S:{gen:1,hooks:{}},ACT:{},I18N:{dict:null},BASES_TABS:[],can:r=>r==='operator'||r==='admin',pageTabs:()=>{},document:{activeElement:null},
  pairingCard:()=>'',pairingAutoForm:()=>'',pairingStateBadge:()=>'',mpLink:v=>v,
  $:node,alive:g=>c.S.gen===g,subnav:()=>'',fmtWhen:v=>v,relTime:v=>v,enc:encodeURIComponent,
  qs:o=>'?'+new URLSearchParams(o),every:()=>{},confirmBox:async()=>true,busy:async(el,fn)=>fn(),
  api:async(path,options)=>{
   paths.push(path);
   if(path==='/pairing')return {requests:[]};
   if(path==='/pairing/auto')return {policy:{enabled:false},auto_today:0,can_edit:true};
   if(options?.method==='DELETE')return {};
   if(path.includes('after=cursor'))return {invitations:[],next:null};
   return {invitations:[{...entry,state:'issued',station_id:'<script>bad</script>',token_id:'id-only'}],next:'cursor'};
  }};
 vm.createContext(c);
 vm.runInContext(source.slice(source.indexOf('const ESC_MAP'),source.indexOf('/* ---------- Langue'))+
  source.slice(source.indexOf('function html('),source.indexOf('const $ ='))+
  source.slice(source.indexOf('function setHTML('),source.indexOf('/* ---------- Formats'))+
  source.slice(source.indexOf('async function viewPairing('),start),c);
 await c.viewPairing(node('view'),1);
 assert(node('#invitations-list').innerHTML.includes('&lt;script&gt;bad&lt;/script&gt;'));
 assert(!node('#invitations-list').innerHTML.includes('<script>'));checks++;
 await c.ACT['invitations-next']();assert(paths.some(p=>p.includes('after=cursor')));assert(node('#invitations-next').disabled);checks++;
 await c.ACT['invitations-first']();assert(!node('#invitations-next').disabled);checks++;
 await c.ACT['invitation-revoke']({dataset:{id:'si-test'}});assert(paths.includes('/station-invitations/si-test'));checks++;
 console.log(`PASS ${checks} UI checks: script syntax, strict public schema, whole-selection validation, sequential import, partial failure, navigation and duplicate submission.`);
})().catch(e=>{console.error(e);process.exitCode=1;});
