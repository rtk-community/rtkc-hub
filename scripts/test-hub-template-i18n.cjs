const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const source=fs.readFileSync(path.join(__dirname,'../crates/hub/static/index.html'),'utf8');
const c={I18N:{dict:{connexion:'connection',Connexion:'Connection',Suspendre:'Suspend'},patterns:[],cache:new Map()}};vm.createContext(c);
vm.runInContext(source.slice(source.indexOf('const ESC_MAP'),source.indexOf('/* ---------- Langue'))+
 source.slice(source.indexOf('const tNorm'),source.indexOf('async function loadLang'))+
 source.slice(source.indexOf('function html('),source.indexOf('const attr =')),c);
function render(expression){return vm.runInContext('String('+expression+')',c);}
assert.equal(render('html`<a href="#/${"connexion"}">${"Connexion"}</a>`'),'<a href="#/connexion">Connection</a>');
assert.equal(render('html`<option value="${"connexion"}" data-command="${"Suspendre"}" class="${"connexion"}">${"Connexion"}</option>`'),'<option value="connexion" data-command="Suspendre" class="connexion">Connection</option>');
assert.equal(render('html`<button title="${"Connexion"}" aria-label="${"Connexion"}" data-id="${"connexion"}">${"Suspendre"}</button>`'),'<button title="Connection" aria-label="Connection" data-id="connexion">Suspend</button>');
assert.equal(render('html`<input value="${"connexion"}-${"connexion"}" placeholder="${"Connexion"}">`'),'<input value="connexion-connexion" placeholder="Connection">');
assert.equal(render('html`<a href="${"connexion"}" title="x > ${"Connexion"}">${"Connexion"}</a>`'),'<a href="connexion" title="x > Connection">Connection</a>');
c.bad='"<bad>';assert.equal(render('html`<span data-id="${bad}">${"<bad>"}</span>`'),'<span data-id="&quot;&lt;bad&gt;">&lt;bad&gt;</span>');
console.log('PASS: translated visible labels and readable attributes; route/form/command/class identities preserved, split attributes and escaping protected.');
