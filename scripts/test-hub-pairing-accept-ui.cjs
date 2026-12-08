// Page du hub, Bases › Appairages : le code n'est pas affiché au hub ; l'opérateur tape celui lu sur
// la Station, le serveur le compare (contrat 20, § 20.5) ; « créer la base » part avec.
// Lancer : node scripts/test-hub-pairing-accept-ui.cjs   (doublures du DOM et de l'API)
const fs=require('fs'),vm=require('vm'),assert=require('assert');
const source=fs.readFileSync(require('path').join(__dirname,'../crates/hub/static/index.html'),'utf8');
const start=source.indexOf("SUBMIT['pairing-accept']"),end=source.indexOf("SUBMIT['pairing-refuse']",start);
assert(start>0&&end>start);
function setup(){
 const calls=[],toasts=[];
 const ctx={SUBMIT:{},S:{reload:async()=>{ctx.reloaded=true;}},enc:encodeURIComponent,run:()=>{},refreshAlertCount:()=>{},
  toast:(text,tone)=>toasts.push([text,tone]),busy:async(el,fn)=>fn(),api:async(path,options)=>{calls.push({path,options});}};
 vm.createContext(ctx);vm.runInContext(source.slice(start,end),ctx);
 const form=(typed,names=[' ESSAI54 '])=>({dataset:{id:'pr1.essai/1'},elements:{code:{value:typed},create:{checked:true}},querySelector:()=>({}),querySelectorAll:()=>names.map(value=>({value}))});
 return {ctx,calls,toasts,form};
}
(async()=>{
 // Rien de tapé : rien ne part au serveur.
 for(const typed of ['','  ']){
  const x=setup();await x.ctx.SUBMIT['pairing-accept'](x.form(typed));
  assert.equal(x.calls.length,0,typed);assert.deepEqual(x.toasts,[['Tapez le code affiché sur la Station.','crit']]);assert(!x.ctx.reloaded);
 }
 // Le code de la demande n'est pas dans la page (sinon l'opérateur le recopierait).
 assert(!/data-code="\$\{r\.code\}"|Code à comparer/.test(fs.readFileSync(require('path').join(__dirname,'../crates/hub/static/index.html'),'utf8')));
 // Bon code (casse et espaces libres) : acceptation envoyée avec le point de montage et le code saisi.
 for(const typed of ['K7Q2-9XMP',' k7q2-9xmp ']){
  const x=setup();await x.ctx.SUBMIT['pairing-accept'](x.form(typed));
  assert.equal(x.calls.length,1);
  assert.equal(x.calls[0].path,'/pairing/pr1.essai%2F1/accept');
  assert.equal(x.calls[0].options.method,'POST');
  assert.deepEqual(JSON.parse(JSON.stringify(x.calls[0].options.body)),{mountpoints:['ESSAI54'],code:typed.trim(),create:true});
  assert.deepEqual(x.toasts,[['Appairage accepté.','good']]);assert(x.ctx.reloaded);
 }
 // Trois récepteurs, un seul code : un nom de base par récepteur (pré-remplis, modifiables).
 {const x=setup();x.ctx.api=async(path,options)=>{x.calls.push({path,options});return {created_base:true,mountpoints:['STN','STN2','STN4']};};
  await x.ctx.SUBMIT['pairing-accept'](x.form('K7Q2-9XMP',['STN',' STN2','STN4 ']));
  assert.deepEqual(JSON.parse(JSON.stringify(x.calls[0].options.body)),{mountpoints:['STN','STN2','STN4'],code:'K7Q2-9XMP',create:true});
  assert.deepEqual(x.toasts,[['Appairage accepté : bases STN, STN2, STN4 (en validation).','good']]);}
 // Refus du serveur (code faux, demande expirée) : pas de « accepté ».
 const x=setup();x.ctx.api=async()=>{throw new Error('409');};
 await assert.rejects(x.ctx.SUBMIT['pairing-accept'](x.form('K7Q2-9XMP')));assert.deepEqual(x.toasts,[]);
 console.log('PASS: page du hub, acceptation d\'un appairage : code non affiché, code tapé envoyé au serveur avec un nom de base par récepteur, refus du serveur non annoncé comme accepté (doublures DOM/API).');
})().catch(e=>{console.error(e);process.exitCode=1;});
