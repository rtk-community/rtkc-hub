const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').join(__dirname, '../crates/station-core/src/ui/system.js'), 'utf8');
const start = source.indexOf('  async function loadHistory()');
const end = source.indexOf('  async function load()', start);
const assert = require('assert');
async function run(body, ok = true) {
  const node = () => ({ textContent: '', children: [], appendChild(n) { this.children.push(n); } });
  const box = node();
  const context = { root: () => ({querySelector: () => box}), document: {createElement: node, createTextNode: text => ({textContent: text})}, fetch: async () => ({ok, json: async () => body}) };
  vm.createContext(context);
  await vm.runInContext(source.slice(start, end) + '\nloadHistory()', context);
  return box;
}
(async () => {
 let b = await run({history: ['<img src=x onerror=alert(1)>'], history_partial: true});
 assert(b.textContent.includes('partielle'));
 assert.strictEqual(b.children[b.children.length-1].children[0].textContent, '<img src=x onerror=alert(1)>');
 b = await run({history: [], history_error: 'error'}); assert(b.textContent.includes('illisible')); assert(!b.textContent.includes('Aucun'));
 b = await run({history: []}); assert(b.children.some(x => x.textContent.includes('Aucun')));
 b = await run({}, false); assert(b.textContent.includes('indisponible'));
 b = await run({history: 'bad'}); assert(b.textContent.includes('indisponible'));
 b = await run({history: Array(100).fill('proof')}); assert.strictEqual(b.children[b.children.length-1].children.length, 8);
 console.log('PASS: history partial/error/empty/refusal/schema/text escaping and 8-item bound');
})().catch(e => {console.error(e); process.exitCode = 1;});
