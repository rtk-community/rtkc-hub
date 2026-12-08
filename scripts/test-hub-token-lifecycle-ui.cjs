const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const source=fs.readFileSync(path.join(__dirname,'../crates/hub/static/index.html'),'utf8');
for(const m of source.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g))new vm.Script(m[1]);
const box={innerHTML:''},calls=[],dialogs=[];
const tokens=[{token_id:'active'}, {token_id:'grace',rotated_to:'replacement'},
 {token_id:'expired',expires_at:'2000-01-01T00:00:00Z'}, {token_id:'revoked',revoked_at:'2020-01-01T00:00:00Z'}];
const ctx={S:{drawerGen:1,drawerMp:'TEST'},I18N:{dict:null},ACT:{},SUBMIT:{},Date,
 location:{hostname:'127.0.0.1'},$:()=>box,enc:encodeURIComponent,t:v=>v,
 fmtWhen:v=>v||'',relTime:v=>v||'',busy:async(el,fn)=>fn(),answer:true,confirmBox:async(v,o)=>{dialogs.push(v);assert(o&&o.danger===true);return ctx.answer;},
 toast:()=>{},run:()=>{},api:async(url,options)=>{
  calls.push({url,options});if(url.endsWith('/station-tokens'))return {tokens};
  if(url==='/meta')return {};return null;
 }};
vm.createContext(ctx);
vm.runInContext(source.slice(source.indexOf('const ESC_MAP'),source.indexOf('/* ---------- Langue'))+
 source.slice(source.indexOf('function html('),source.indexOf('const attr ='))+
 source.slice(source.indexOf('function setHTML('),source.indexOf('/* ---------- Formats'))+
 source.slice(source.indexOf('const SCOPE_FR'),source.indexOf('async function loadReceiver(')),ctx);
(async()=>{
 await ctx.loadStationLink({mountpoint:'TEST'},1);
 for(const id of ['active','grace','expired'])assert(box.innerHTML.includes(`data-act="link-revoke" data-id="${id}"`));
 assert(!box.innerHTML.includes('data-act="link-revoke" data-id="revoked"'));
 assert(box.innerHTML.includes('data-act="link-rotate" data-id="active"'));
 assert(!box.innerHTML.includes('data-act="link-rotate" data-id="grace"'));
 await ctx.ACT['link-revoke']({dataset:{id:'grace'}});
 assert(calls.some(c=>c.url==='/station-tokens/grace'&&c.options.method==='DELETE'));
 assert(dialogs[0].includes('Les autres jetons restent inchangés'));
 const before=calls.length;ctx.answer=false;
 await ctx.ACT['link-revoke']({dataset:{id:'active'}});assert.equal(calls.length,before);
 const en=JSON.parse(fs.readFileSync(path.join(__dirname,'../crates/hub/static/i18n/en.json'),'utf8'));
 assert(en[dialogs[0]].includes('Other tokens remain unchanged'));
 console.log('PASS: active/grace/expired/revoked controls, exact DELETE, cancellation, red dialog confirmation in English (DOM substitutes).');
})().catch(e=>{console.error(e);process.exitCode=1;});
