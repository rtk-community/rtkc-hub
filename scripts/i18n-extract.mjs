// Extrait les textes français à traduire d'une page (script principal) : segments de texte des
// gabarits html`…` (hors balises), attributs title/placeholder/aria-label/alt, et chaînes
// littérales contenant du français (valeurs interpolées : libellés, états, messages fixes).
// Usage : (npm i acorn acorn-walk dans un dossier d'outils) node i18n-extract.mjs page.html > cles.json
// Les clés nouvelles sont à traduire puis à ajouter à crates/hub/static/i18n/en.json
// (ou crates/station-core/src/ui/i18n-en.js pour la station).
import fs from 'node:fs';
import * as acorn from 'acorn';
import * as walk from 'acorn-walk';

const html = fs.readFileSync(process.argv[2], 'utf8');
const scripts = [...html.matchAll(/<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
// Partie HTML statique (hors scripts et styles).
const markup = html.replace(/<script[\s\S]*?<\/script>/g, '').replace(/<style[\s\S]*?<\/style>/g, '');

const keys = new Map();
const FR = /[a-zA-ZÀ-ÿ]{2,}/;
const norm = (s) => s.replace(/\s+/g, ' ').trim();
function add(s, where) {
  const k = norm(s.replace(/&nbsp;/g, ' ').replace(/&amp;/g, '&').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"'));
  if (!k || !FR.test(k)) return;
  if (/^[\w.-]+$/.test(k) && !/[À-ÿ]/.test(k) && k.length < 4) return;
  if (/^(https?:|\/|#|\.|--)/.test(k)) return;
  if (!keys.has(k)) keys.set(k, where);
}
// Découpe un morceau de gabarit : textes hors balises et valeurs d'attributs lisibles.
function chunk(s, where) {
  for (const m of s.matchAll(/\b(?:title|placeholder|aria-label|alt|data-confirm)="([^"$]*)"/g)) add(m[1], where);
  // Morceau commençant au milieu d'une balise (après une interpolation d'attribut).
  const gt = s.indexOf('>'), lt = s.indexOf('<');
  if (gt >= 0 && (lt < 0 || gt < lt) && /^[^>]*(["'=]|\s[\w-]+=)/.test(s.slice(0, gt + 1))) s = s.slice(gt + 1);
  let inTag = false, buf = '';
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    if (!inTag && c === '<') { add(buf, where); buf = ''; inTag = true; continue; }
    if (inTag && c === '>') { inTag = false; continue; }
    if (!inTag) buf += c;
  }
  if (!inTag) add(buf, where);
  for (const m of s.matchAll(/\b(?:title|placeholder|aria-label|alt|data-confirm)="([^"$]*)"/g)) add(m[1], where);
}
chunk(markup, 'html');
for (const code of scripts) {
  const ast = acorn.parse(code, { ecmaVersion: 'latest', sourceType: 'script', allowHashBang: true });
  const inTagged = new Set();
  walk.full(ast, (n) => {
    if (n.type === 'TaggedTemplateExpression' && n.tag.type === 'Identifier' && n.tag.name === 'html') {
      for (const q of n.quasi.quasis) { inTagged.add(q); chunk(q.value.cooked ?? q.value.raw, 'html``'); }
    }
  });
  walk.full(ast, (n) => {
    if (n.type === 'Literal' && typeof n.value === 'string') {
      if (/[<>]/.test(n.value)) chunk(n.value, 'chaîne'); else if (/\s/.test(n.value.trim()) || /[À-ÿ]/.test(n.value) || /^[A-ZÉ][a-zé]+$/.test(n.value)) add(n.value, 'chaîne');
    }
    if (n.type === 'TemplateElement' && !inTagged.has(n)) {
      const v = n.value.cooked ?? n.value.raw;
      if (/[<>]/.test(v)) chunk(v, 'gabarit'); else add(v, 'gabarit');
    }
  });
}
const out = {};
for (const [k] of [...keys].sort((a, b) => a[0].localeCompare(b[0], 'fr'))) out[k] = '';
process.stdout.write(JSON.stringify(out, null, 1) + '\n');
console.error(`${keys.size} textes`);
