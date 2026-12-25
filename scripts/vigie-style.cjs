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
      // Comparer chaque commande rendue à la même commande sans style de l'application.
      // Le texte et la police seuls ne suffisent pas à distinguer un bouton du témoin.
      const natifs = new Map();
      const aspect = e => {
        const c = getComputedStyle(e);
        return [c.appearance,c.backgroundColor,c.borderTopStyle,c.borderTopWidth,c.borderRadius,
          c.paddingLeft,c.paddingTop,c.accentColor,c.boxShadow,c.listStyleType].join('|');
      };
      for (const e of m.querySelectorAll('button, input:not([type=hidden]), summary')) {
        if (temoin.contains(e) || !e.checkVisibility({visibilityProperty:true}) ||
            e.closest('details:not([open]) > :not(summary)')) continue;
        const cle = e.tagName+'-'+e.type+'-'+e.disabled+'-'+e.checked;
        if (!natifs.has(cle)) {
          const ref=document.createElement(e.localName);
          if (e.type) ref.type=e.type;
          ref.disabled=e.disabled;
          ref.checked=e.checked;
          ref.style.all='revert';
          temoin.append(ref);
          natifs.set(cle,aspect(ref));
          ref.remove();
        }
        const id=e.id || e.getAttribute('aria-label') || e.className || e.tagName;
        verifier(aspect(e)!==natifs.get(cle), 'style du navigateur pour '+id);
        if(e.matches('button.interrupteur,input.interrupteur')) {
          const c=getComputedStyle(e);
          const rond=e.tagName==='INPUT'?getComputedStyle(e,'::after'):getComputedStyle(e.querySelector('span'));
          verifier(parseFloat(c.width)>parseFloat(c.height)&&parseFloat(c.height)>0, 'forme '+id);
          verifier(rond.width===rond.height && parseFloat(rond.width)>0 &&
            Math.abs(parseFloat(c.height)-parseFloat(rond.height)-2*parseFloat(rond.top))<1, 'centrage '+id);
        }
      }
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
