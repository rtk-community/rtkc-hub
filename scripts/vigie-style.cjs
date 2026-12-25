// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

// Le témoin est retiré avant la capture. Il n'ajoute aucune règle à la page.
module.exports = async function verifierStyle(main) {
  const erreurs = await main.evaluate(m => {
    const resultats = [];
    const temoin = document.createElement('div');
    temoin.style.cssText = 'position:fixed;left:-2000px;top:0;width:400px;visibility:hidden';
    temoin.innerHTML = '<div class="k-dir"><span class="nic"></span></div><button aria-expanded="false"><span class="ch"></span></button>' +
      '<details class="plus"><summary>Test</summary></details><div class="ver ok">Test</div>';
    m.append(temoin);
    try {
      const verifier = (ok, nom) => { if (!ok) resultats.push(nom); };
      const style = s => getComputedStyle(temoin.querySelector(s));
      const opaque = couleur => !['rgba(0, 0, 0, 0)','transparent'].includes(couleur);
      const n = style('.nic');
      verifier(n.width==='42px' && n.height==='42px' && opaque(n.backgroundColor), 'icône');
      const ch=style('.ch'), avant=ch.transform;
      verifier(parseFloat(ch.width)>0 && parseFloat(ch.height)>0 && ch.borderRightWidth!=='0px', 'chevron');
      temoin.querySelector('button').setAttribute('aria-expanded','true');
      verifier(avant!==ch.transform,'rotation');
      verifier(style('summary').listStyleType==='none' && getComputedStyle(temoin.querySelector('summary'),'::before').content!=='none','pli');
      const v=style('.ver');
      verifier(opaque(v.backgroundColor) && v.backgroundColor!==getComputedStyle(m).backgroundColor,'bandeau');
    } finally { temoin.remove(); }
    return resultats;
  });
  assert.deepEqual(erreurs,[], 'Styles communs de Vigie');
};
