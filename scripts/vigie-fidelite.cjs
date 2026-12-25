// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
// Lecture dans Chromium, commune aux maquettes autonomes et aux pages servies.
async function mesurer(main) {
  return main.evaluate(async m => {
    await document.fonts.ready;
    const vue = m.getBoundingClientRect();
    const texte = e => (e?.innerText || '').replace(/\s+/g,' ').trim();
    const visible = e => e.checkVisibility({visibilityProperty:true}) && e.getBoundingClientRect().width > 0 &&
      !e.closest('details:not([open]) > :not(summary)');
    const blocs = [];
    for (const e of m.querySelectorAll('.ver, .p, .mes > .me, .plis > details, .tj > li')) {
      if (!visible(e) || e.closest('[hidden]')) continue;
      const r = e.getBoundingClientRect();
      const titre = e.querySelector('h2, .mh b, .bt b, summary, h3, strong, b');
      blocs.push({titre:texte(titre), gauche:r.left-vue.left, largeur:r.width});
    }
    const mots = [];
    const lettres = new Intl.Segmenter('fr',{granularity:'grapheme'});
    const parcours = document.createTreeWalker(m,NodeFilter.SHOW_TEXT);
    const segments = new Intl.Segmenter(document.documentElement.lang || 'fr',{granularity:'word'});
    const plage = document.createRange();
    for (let t; (t=parcours.nextNode());) {
      if (!t.textContent.trim() || !visible(t.parentElement) || t.parentElement.closest('script,style,svg')) continue;
      for (const mot of segments.segment(t.data)) {
        if (!mot.isWordLike || mot.segment.length<2) continue;
        plage.setStart(t,mot.index);
        plage.setEnd(t,mot.index+mot.segment.length);
        const rects = Array.from(plage.getClientRects()).filter(r=>r.width && r.height);
        if (rects.some(r=>Math.abs(r.top-rects[0].top)>1)) {
          // Un fragment de sélection peut comprendre le retour à la ligne.
          // Seule la position des lettres visibles tranche.
          let y;
          for (const lettre of lettres.segment(mot.segment)) {
            const i = mot.index + lettre.index;
            plage.setStart(t,i);
            plage.setEnd(t,i+lettre.segment.length);
            const r = plage.getBoundingClientRect();
            if (!r.width || !r.height) continue;
            if (y!==undefined && Math.abs(y-r.top)>1) { mots.push(mot.segment); break; }
            y=r.top;
          }
        }
      }
    }
    return {blocs,mots};
  });
}
function ecarts(ref,vue) {
  const defauts = vue.mots.map(m=>'mot coupé : '+m);
  if (!ref.blocs.length) defauts.push('référence vide');
  if (ref.blocs.length!==vue.blocs.length) defauts.push('nombre de blocs : '+vue.blocs.length+' au lieu de '+ref.blocs.length);
  for (const [i,r] of ref.blocs.entries()) {
    const v=vue.blocs[i], nom=(i+1)+' « '+r.titre+' »';
    if (!v) { defauts.push(nom+' absent'); continue; }
    if (r.titre!==v.titre) defauts.push(nom+' remplacé par « '+v.titre+' »');
    if (Math.abs(v.largeur-r.largeur)>r.largeur*0.05) defauts.push(nom+' largeur '+v.largeur+' au lieu de '+r.largeur);
    if (Math.abs(v.gauche-r.gauche)>r.largeur*0.05) defauts.push(nom+' colonne '+v.gauche+' au lieu de '+r.gauche);
  }
  return defauts;
}
// Les références restent hors du dépôt. Le bilan conserve toutes les différences.
async function relever(main,nom) {
  const dir=process.env.VIGIE_MESURES;
  if (!dir) return;
  const fichier=require('node:path').join(dir,nom+'.json');
  require('node:fs').writeFileSync(fichier,JSON.stringify(await mesurer(main)));
}
module.exports={mesurer,ecarts,relever};
if (require.main===module) {
  const fs=require('node:fs'),path=require('node:path');
  const [references,captures]=process.argv.slice(2);
  const fichiers=fs.readdirSync(references).filter(f=>f.endsWith('.json')).sort();
  if (!fichiers.length) throw Error('Aucune référence');
  for(const f of fichiers) {
    const lire=dir=>JSON.parse(fs.readFileSync(path.join(dir,f),'utf8'));
    const erreurs=fs.existsSync(path.join(captures,f))?ecarts(lire(references),lire(captures)):['écran absent'];
    if(erreurs.length) process.exitCode=1;
    console.log(JSON.stringify({f,erreurs}));
  }
}
