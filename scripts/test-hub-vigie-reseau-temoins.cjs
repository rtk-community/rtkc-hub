// SPDX-License-Identifier: AGPL-3.0-or-later
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const window = {};
const src = f => fs.readFileSync(path.join(__dirname,'../c/rtkc-hub/vigie',f),'utf8');
vm.runInNewContext(src('continuite-station.js'), {window});
const v = window.VigieContinuite;
const at = new Date().toISOString();
test('vue groupée dans Signal, plus de bouton ou de fenêtre séparée', () => {
  assert.doesNotMatch(src('bases.js'),/VigieReseau|Rovers témoins/);
  assert.match(src('signal.js'),/bases-live\?continuity=true/);
  assert.match(src('signal.html'),/continuite-station.js/);
});
test('les anomalies de réception restent visibles parmi 500 bases', () => {
  const items = Array.from({length:500},(_,i)=>({mp:'B'+i,hub:{at,recues:10,etat:i%2?'fige':'ok'}}));
  const map = v.reseau({items,at},0);
  assert.equal(map.size,500);
  assert.equal([...map.values()].filter(x=>x==='fige').length,250);
  assert.equal(v.reseau({items,at},25000).get('B1'),'inconnu');
});
test('le format virtuel et les horaires incertains ne produisent pas de panne', () => {
  assert.equal(v.reseau({items:[{mountpoint:'DEMO01'}],at},0).size,0);
  const x={mp:'A',hub:{etat:'retard',at,recues:1}};
  assert.equal(v.reseau({items:[x],at,clock_shift:true},0).get('A'),'horloge');
  assert.equal(v.reseau({items:[x],at},0).get('A'),'retard');
});
