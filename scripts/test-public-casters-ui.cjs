const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const source=fs.readFileSync(path.join(__dirname,'../crates/hub/static/index.html'),'utf8');
for(const m of source.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g))new vm.Script(m[1]);
const node={innerHTML:''},calls=[],dialogs=[];
const c={S:{gen:1,reload:async()=>{}},I18N:{dict:null},ACT:{},SUBMIT:{},$:()=>node,
 can:()=>true,t:v=>v,fmtWhen:v=>v,enc:encodeURIComponent,busy:async(el,fn)=>fn(),
 alive:g=>c.S.gen===g,confirmBox:async()=>true,toast:()=>{},subnav:()=>'',every:()=>{},
 openDialog:v=>dialogs.push(v),closeDialog:()=>{},api:async(url,options)=>{calls.push({url,options});return {};}};
vm.createContext(c);
vm.runInContext(source.slice(source.indexOf('const ESC_MAP'),source.indexOf('/* ---------- Langue'))+
 source.slice(source.indexOf('function html('),source.indexOf('const attr ='))+
 source.slice(source.indexOf('function setHTML('),source.indexOf('/* ---------- Formats'))+
 source.slice(source.indexOf('async function viewStorage('),source.indexOf('async function viewServer(')),c);
(async()=>{
 c.S.drawerGen=1;c.S.drawerMp='PUBLIC A';
 c.api=async()=>({casters:[{domain:'one.example.org',plain_port:2101,tls_port:443,
 desired_state:'enabled',observed_state:'serving',revision:3,applied_revision:2}]});
 await c.loadBasePublicCasters('PUBLIC A',1);
 assert(node.innerHTML.includes('https://one.example.org:443/PUBLIC%20A'));
 assert(node.innerHTML.includes('http://one.example.org:2101/PUBLIC%20A'));
 assert(node.innerHTML.includes('Disponibilité non confirmée'));assert(!node.innerHTML.includes('En service'));
 const rendered=node.innerHTML;c.S.drawerGen=2;await c.loadBasePublicCasters('PUBLIC A',1);assert.equal(node.innerHTML,rendered);
 c.api=async(url,options)=>{calls.push({url,options});return {};};
 c.renderPublicCasters([{id:'pc_x',domain:'<script>bad</script>',mountpoint_count:101,plain_port:2101,tls_port:443,
   desired_state:'enabled',observed_state:'unconfigured',revision:2,applied_revision:0}]);
 assert(!node.innerHTML.includes('<script>'));assert(node.innerHTML.includes('&lt;script&gt;'));
 assert(node.innerHTML.includes('En attente d’application'));assert(!node.innerHTML.includes('En service'));
 const field={disabled:false},form={querySelector:()=>field,elements:{domain:{value:'CASTER.EXAMPLE.ORG'},plain_port:{value:'2101'},tls_port:{value:'443'},contact_email:{value:'test@example.org'}},reset:()=>{}};
 await c.SUBMIT['public-caster-create'](form);assert.equal(calls[0].options.body.domain,'caster.example.org');assert(!field.disabled);
 field.disabled=true;await c.SUBMIT['public-caster-create'](form);assert.equal(calls.length,1);field.disabled=false;
 c.confirmBox=async()=>false;await c.ACT['public-caster-action']({dataset:{id:'pc_x',revision:'2',action:'enable'}});assert.equal(calls.length,1);
 c.confirmBox=async()=>true;await c.ACT['public-caster-action']({dataset:{id:'pc_x',revision:'2',action:'enable'}});
 assert.equal(calls[1].options.body.expected_revision,2);assert.equal(calls[1].options.body.action,'enable');
 let pages=0;c.api=async()=>{pages++;return {revision:4,mountpoints:pages===1?['A']:['B'],next:pages===1?'A':null};};
 await c.ACT['public-caster-members']({dataset:{id:'pc_x'}});assert.equal(pages,2);assert.equal(dialogs.length,1);
 pages=0;c.api=async()=>{pages++;return {revision:pages,mountpoints:[String(pages)],next:pages===1?'A':null};};
 await assert.rejects(c.ACT['public-caster-members']({dataset:{id:'pc_x'}}));assert.equal(dialogs.length,1);
 c.api=async()=>{c.S.gen++;return {revision:1,mountpoints:[],next:null};};
 await c.ACT['public-caster-members']({dataset:{id:'pc_x'}});assert.equal(dialogs.length,1);
 const dnsfield={disabled:false},dnsform={querySelector:()=>dnsfield,elements:{provider:{value:'cloudflare'},zone:{value:'EXAMPLE.ORG'},api_token:{value:'fixture-only'},application_key:{value:'unused'},application_secret:{value:'unused'},consumer_key:{value:'unused'}},reset:()=>{}};
 let sent;c.api=async(url,options)=>{sent=JSON.parse(JSON.stringify(options.body));throw Error('fixture failure');};
 await assert.rejects(c.SUBMIT['dns-credential-create'](dnsform));
 assert.deepEqual(sent.credentials,{api_token:'fixture-only'});assert.equal(sent.zone,'example.org');
 assert(!dnsfield.disabled);for(const k of ['api_token','application_key','application_secret','consumer_key'])assert.equal(dnsform.elements[k].value,'');
 c.renderDnsCredentials([{id:'dns_x',provider:'cloudflare',zone:'<bad>',revision:1,sealed:'NEVER-SHOW'}]);
 assert(!node.innerHTML.includes('NEVER-SHOW'));assert(node.innerHTML.includes('&lt;bad&gt;'));assert(node.innerHTML.includes('Accès non vérifié'));
 c.renderDnsCredentials([{id:'dns_x',provider:'ovh',zone:'example.org',revision:1,check_result:'read_access_verified',checked_at:'2026-11-08'}]);
 assert(node.innerHTML.includes('Accès en lecture vérifié'));assert(node.innerHTML.includes('OVHcloud EU'));assert(node.innerHTML.includes('2026-11-08'));
 let checked=0;c.api=async(url,options)=>{checked++;assert(url.endsWith('/dns_x/check'));assert.equal(options.body.expected_revision,1);return {};};
 c.confirmBox=async()=>false;await c.ACT['dns-credential-check']({dataset:{id:'dns_x',revision:'1'}});assert.equal(checked,0);
 c.confirmBox=async()=>true;await c.ACT['dns-credential-check']({dataset:{id:'dns_x',revision:'1'}});assert.equal(checked,1);
 c.attr=(v,s)=>v?s:'';c.api=async()=>({credentials:[{id:'good',provider:'cloudflare',zone:'example.org'},{id:'bad',provider:'ovh',zone:'other.org'}]});
 await c.ACT['public-caster-dns']({dataset:{id:'pc_x',domain:'caster.example.org',revision:'4',credential:''}});
 const last=dialogs[dialogs.length-1];assert(String(last).includes('example.org')||JSON.stringify(last).includes('example.org'));assert(!JSON.stringify(last).includes('other.org'));
 c.api=async(url,opts)=>{sent=opts.body;return {};};
 await c.SUBMIT['public-caster-dns']({dataset:{id:'pc_x',revision:'4'},querySelector:()=>dnsfield,elements:{credential_id:{value:''}}});
 assert.equal(sent.credential_id,null);assert.equal(sent.expected_revision,4);
 c.api=async()=>({revision:5,members:1,eligible:false,problems:[{mountpoint:'<bad>',code:'remote_base_requires_relay'}]});
 await c.ACT['public-caster-readiness']({dataset:{id:'pc_x'}});
 const readiness=JSON.stringify(dialogs[dialogs.length-1]);assert(readiness.includes('Préparation bloquée'));assert(readiness.includes('&lt;bad&gt;'));assert(readiness.includes('relais requis'));
 const en=JSON.parse(fs.readFileSync(path.join(__dirname,'../crates/hub/static/i18n/en.json'),'utf8'));
 assert.equal(en['Casters publics'],'Public casters');
 for(const key of ['Domaine','Certificat :','Non configuré','Suspendre','Suspendu','Retiré','DNS en attente','Certificat en attente'])assert(en[key]&&en[key]!==key);
 assert(readiness.includes('dlg-close'));
 console.log('PASS: escaped state rendering, no false serving claim, create/action guards, versioned pagination, stale navigation and EN labels (DOM substitutes).');
})().catch(e=>{console.error(e);process.exitCode=1;});
