// Table des antennes de l'IGS (crates/station-core/src/ui/antennes-igs.js) et son générateur
// (tools/antennes_igs.py) : table lisible, valeurs connues, antennes de satellite et calibrations
// individuelles écartées. Lancer : node scripts/test-station-antennes-igs.cjs
const fs = require('node:fs'), vm = require('node:vm'), assert = require('node:assert/strict'), path = require('node:path');
const { execFileSync } = require('node:child_process');
const os = require('node:os');

const src = fs.readFileSync(path.join(__dirname, '../crates/station-core/src/ui/antennes-igs.js'), 'utf8');
const ctx = vm.createContext({ window: {} });
vm.runInContext(src, ctx);
const t = ctx.window.RtkcAntennesIGS;
const n = Object.keys(t).length;
assert(n > 300, `${n} antennes seulement`);
assert.match(src, /SHA-256 [0-9a-f]{64}, \d+ antennes/);
assert.equal(Number(src.match(/, (\d+) antennes/)[1]), n, 'nombre annoncé = nombre de la table');
// Antenne courante des bases Centipède : valeurs G01 de igs20.atx.
assert.deepEqual([...t['TWIVSP6037L     NONE']], [0.35, -0.7, 48.82]);
for (const [k, v] of Object.entries(t)) {
  assert(k.length <= 20 && /^[ -~]+$/.test(k), `nom ${JSON.stringify(k)}`);
  assert(!/^(BLOCK|GLONASS|BEIDOU|GALILEO|QZSS|IRNSS)/.test(k), `satellite ${k}`);
  assert(v.length === 3 && v.every(Number.isFinite), `${k} : ${v}`);
}

// Générateur sur un petit ANTEX : antenne générique gardée (G01 seulement), calibration
// individuelle (numéro de série) et satellite écartés.
const L = (txt, lab) => txt.padEnd(60) + lab;
const antex = [
  L('     1.4            M', 'ANTEX VERSION / SYST'), L('', 'END OF HEADER'),
  L('', 'START OF ANTENNA'), L('ESSAI-1         NONE', 'TYPE / SERIAL NO'),
  L('   G01', 'START OF FREQUENCY'), L('      1.10      -2.20     33.30', 'NORTH / EAST / UP'), L('   G01', 'END OF FREQUENCY'),
  L('   G02', 'START OF FREQUENCY'), L('      9.00       9.00      9.00', 'NORTH / EAST / UP'), L('   G02', 'END OF FREQUENCY'),
  L('', 'END OF ANTENNA'),
  L('', 'START OF ANTENNA'), L('ESSAI-2         NONE12345', 'TYPE / SERIAL NO'),
  L('   G01', 'START OF FREQUENCY'), L('      5.00       5.00      5.00', 'NORTH / EAST / UP'), L('   G01', 'END OF FREQUENCY'),
  L('', 'END OF ANTENNA'),
  L('', 'START OF ANTENNA'), L('BLOCK IIR-M         G05', 'TYPE / SERIAL NO'),
  L('   G01', 'START OF FREQUENCY'), L('      7.00       7.00      7.00', 'NORTH / EAST / UP'), L('   G01', 'END OF FREQUENCY'),
  L('', 'END OF ANTENNA'),
].join('\n') + '\n';
const f = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'atx-')), 'essai.atx');
fs.writeFileSync(f, antex);
const out = execFileSync('python3', ['-I', path.join(__dirname, '../tools/antennes_igs.py'), f], { encoding: 'utf8' });
const c2 = vm.createContext({ window: {} });
vm.runInContext(out, c2);
assert.deepEqual(JSON.parse(JSON.stringify(c2.window.RtkcAntennesIGS)), { 'ESSAI-1         NONE': [1.1, -2.2, 33.3] });
console.log(`PASS : table de ${n} antennes, valeurs connues, générateur (G01, sans série ni satellite)`);
