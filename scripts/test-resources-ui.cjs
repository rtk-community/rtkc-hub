const fs=require('fs'),vm=require('vm'),assert=require('assert');
const s=fs.readFileSync(require('./hub-statique.cjs')('index.html'),'utf8');
let rendered='',posts=0,resolveConfirm;
const data={policy:{revision:4,desired:{}},observation:{fresh:true,capacity:{online_cpu_ids:[0,2],memory_bytes:8000000000},services:[{service:'<bad>',state:'running',cpu_pct:20}]}},field={disabled:false};
const c={SUBMIT:{},S:{gen:1},alive:g=>g===c.S.gen,can:()=>true,bytes:x=>String(x??'—'),num:String,subnav:()=>'',setHTML:(_,x)=>rendered=String(x),t:x=>x,toast:()=>{},confirmBox:()=>new Promise(r=>resolveConfirm=r),FormData:class{get(k){return {cpus:'1',memory_mib:'1024',cpuset:'0'}[k];}},api:async(p,o)=>{if(o){posts++;assert.equal(o.body.expected_revision,4);assert.equal(o.body.confirmed,true);return {revision:5,applied:false};}return data;}};
vm.createContext(c);c.I18N={dict:{},patterns:[],cache:new Map()};
vm.runInContext(s.slice(s.indexOf('const ESC_MAP'),s.indexOf('/* ---------- Langue'))+s.slice(s.indexOf('const tNorm'),s.indexOf('async function loadLang'))+s.slice(s.indexOf('function html('),s.indexOf('const attr ='))+s.slice(s.indexOf('async function viewStorage('),s.indexOf('async function loadBasePublicCasters')),c);
(async()=>{
 await c.viewResources({},1);assert.match(rendered,/&lt;bad&gt;/);assert.match(rendered,/Enregistrement seulement/);assert.match(rendered,/Limite CPU observée/);
 const form={dataset:{revision:'4'},querySelector:()=>field};const task=c.SUBMIT['resource-budget'](form);assert(field.disabled);await c.SUBMIT['resource-budget'](form);assert.equal(posts,0);resolveConfirm(true);await task;assert.equal(posts,1);assert.equal(form.dataset.revision,'5');assert(!field.disabled);
 rendered='unchanged';c.S.gen=2;await c.viewResources({},1);assert.equal(rendered,'unchanged');
 console.log('PASS resource UI: escaped telemetry, desired/applied distinction, confirmation, duplicate click exclusion, revision update, stale navigation.');
})().catch(e=>{console.error(e);process.exitCode=1;});
