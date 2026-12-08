const fs=require('fs'),vm=require('vm'),assert=require('assert');
const s=fs.readFileSync('crates/station-core/src/ui/system.js','utf8');
const c={};vm.createContext(c);
vm.runInContext(s.slice(s.indexOf('  const esc ='),s.indexOf('  const S ='))+s.slice(s.indexOf('  function storagePanel'),s.indexOf('  function render()')),c);
assert.match(c.storagePanel(null),/indisponible/);
const out=c.storagePanel({available:true,disks:[{device:'<disk>',kind:'SD',size_bytes:1073741824,smart:'unknown',volumes:[{mount:'/data',free_bytes:0,total_bytes:1073741824,alert:'critical'}]}],placements:[{data:'<archive>',sd_with_ssd_available:true}]});
assert.match(out,/&lt;disk&gt;/);assert.match(out,/&lt;archive&gt;/);assert.match(out,/SMART : inconnu/);assert.match(out,/Remplissage critique/);assert.match(out,/1.0 Gio/);assert.doesNotMatch(out,/<button/);
console.log('PASS storage UI: escaped disk/role, unknown SMART, critical fill, SD placement, no unsupported migration action.');
