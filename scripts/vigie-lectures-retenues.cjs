// SPDX-License-Identifier: AGPL-3.0-or-later
// Lectures retenues, pour les essais de chargement de Vigie (avec vigie-ergonomie.cjs).
// Les lectures de l'API d'une page sont retenues et rendues sur commande, au lieu d'être retardées par
// un délai : un essai juge alors l'ordre des lectures (laquelle part avant ou après la réponse de
// laquelle, combien sont en vol ensemble, en combien de vagues), jamais une durée. Le résultat ne
// dépend donc pas de la vitesse de la machine.
//
// Une « vague » est l'ensemble des lectures qu'une page a lancées et qui attendent leur réponse quand
// elle est au repos. Au repos veut dire : toute lecture lancée par la page est arrivée ici, toute
// réponse rendue est arrivée dans la page et son corps y est lu, aucun minuteur court de la page n'est
// en attente, et deux tours complets de la boucle d'événements de la page n'ont lancé aucune lecture de
// plus. Les minuteurs plus longs encore en attente sont comptés et rendus à l'essai, avec leur délai
// demandé : une page au repos ne peut plus rien lire ni afficher sans une nouvelle réponse, une action
// de l'essai ou l'un de ces minuteurs. L'essai juge donc aussi un affichage ou une lecture remis à plus
// tard par un minuteur, par le délai que la page a demandé et non par le temps écoulé.
'use strict';
const { setTimeout: patienter } = require('node:timers/promises');

// Dans la page : compte les lectures parties (fetch), les réponses arrivées, les corps en cours de
// lecture et les minuteurs en attente (setTimeout, setInterval), et garde l'ordre des départs. Rien
// n'est changé à ce que la page reçoit ni au moment où ses minuteurs sonnent.
function compteurs() {
  if (!location.protocol.startsWith('http')) return;
  const etat = { partis: [], arrives: 0, corps: 0 };
  const minuteurs = new Map();
  const poser = window.setTimeout, oter = window.clearTimeout, repeter = window.setInterval, cesser = window.clearInterval;
  const delaiDe = d => { const n = Number(d); return n > 0 ? n : 0; };
  window.setTimeout = function (f, delai, ...reste) {
    if (typeof f !== 'function') return poser.call(window, f, delai, ...reste);
    const id = poser.call(window, function (...a) { minuteurs.delete(id); return f.apply(this, a); }, delai, ...reste);
    minuteurs.set(id, delaiDe(delai));
    return id;
  };
  window.setInterval = function (f, delai, ...reste) {
    const id = repeter.call(window, f, delai, ...reste);
    minuteurs.set(id, delaiDe(delai));
    return id;
  };
  window.clearTimeout = function (id) { minuteurs.delete(id); return oter.call(window, id); };
  window.clearInterval = function (id) { minuteurs.delete(id); return cesser.call(window, id); };
  const vrai = window.fetch;
  window.fetch = function (entree, init) {
    let url = null, methode = (init && init.method) || (entree && typeof entree === 'object' && entree.method) || 'GET';
    try { url = new URL(typeof entree === 'string' ? entree : entree.url || String(entree), location.href); } catch { url = null; }
    const p = vrai.apply(this, arguments);
    if (!url || url.origin !== location.origin || !url.pathname.startsWith('/api/') || String(methode).toUpperCase() !== 'GET') return p;
    etat.partis.push(url.pathname + url.search);
    const fin = () => { etat.arrives++; };
    return p.then(r => { fin(); return r; }, e => { fin(); throw e; });
  };
  for (const nom of ['text', 'json', 'arrayBuffer', 'blob', 'formData']) {
    const lire = Response.prototype[nom];
    Response.prototype[nom] = function () {
      etat.corps++;
      const fin = () => { etat.corps--; };
      return lire.apply(this, arguments).then(v => { fin(); return v; }, e => { fin(); throw e; });
    };
  }
  // Rendu après deux tours de la boucle d'événements : les suites d'une réponse (promesses, rendu
  // différé par un délai nul) sont alors passées.
  window.__lecturesRetenues = () => new Promise(fait => poser.call(window, () => poser.call(window, () => fait({
    partis: etat.partis.slice(), arrives: etat.arrives, corps: etat.corps, minuteurs: Array.from(minuteurs.values()).sort((a, b) => a - b)
  }), 0), 0));
}

// page : la page de l'essai. court : délai demandé (ms) jusqu'auquel un minuteur de la page est attendu
// avant de dire la page au repos (les minuteurs plus longs sont rendus à l'essai, qui les juge).
// garde : durée au bout de laquelle une page qui n'arrive jamais au repos est dite en panne (garde-fou,
// jamais un critère de réussite).
module.exports = async function lecturesRetenues(page, { court = 100, garde = 60000 } = {}) {
  let origine = null, retenir = () => false, recus = 0, rendus = 0, tenues = [];
  await page.addInitScript(compteurs);
  await page.route(url => url.pathname.startsWith('/api/'), route => {
    const req = route.request(), url = new URL(req.url());
    if (req.method() !== 'GET' || url.origin !== origine) return route.fallback();
    const chemin = url.pathname + url.search;
    recus++;
    if (!retenir(url.pathname, chemin)) { rendus++; return route.fallback(); }
    tenues.push({ chemin, nom: url.pathname, route });
    return undefined;
  });

  const porte = {
    // Lectures à retenir : true (toutes), false (aucune), ou une fonction (chemin sans paramètres,
    // chemin complet) → booléen. Ne change rien aux lectures déjà retenues.
    retenir(quoi) { retenir = typeof quoi === 'function' ? quoi : () => !!quoi; },
    // Avant d'ouvrir une page : comptes remis à zéro, lectures encore retenues abandonnées.
    nouvelle(adresse) {
      origine = new URL(adresse).origin;
      for (const t of tenues) t.route.abort().catch(() => {});
      recus = 0; rendus = 0; tenues = [];
    },
    // Attend le repos de la page (auMoins : nombre de lectures qu'elle doit avoir lancées, pour ne pas
    // prendre une page qui n'a pas commencé pour une page au repos). Rend l'ordre des départs, les
    // lectures retenues dans cet ordre, et les délais demandés des minuteurs encore en attente.
    async repos({ auMoins = 0 } = {}) {
      const limite = Date.now() + garde;
      let stable = 0, dernier = -1, e = null;
      for (;;) {
        e = await page.evaluate(() => (window.__lecturesRetenues ? window.__lecturesRetenues() : null));
        const calme = e && e.partis.length >= auMoins && e.partis.length === recus && e.arrives === rendus && e.corps === 0 &&
          !e.minuteurs.some(d => d <= court);
        if (calme && e.partis.length === dernier) stable++; else stable = calme ? 1 : 0;
        dernier = calme ? e.partis.length : -1;
        if (stable >= 2) break;
        if (Date.now() > limite) {
          throw new Error('page jamais au repos : ' + JSON.stringify({ parties: e && e.partis.length, arrivees: e && e.arrives, corps: e && e.corps, minuteurs: e && e.minuteurs, recues: recus, rendues: rendus, auMoins }));
        }
        if (!calme) await patienter(5);
      }
      // Retenues, dans l'ordre où la page les a lancées. Pour une adresse lue plusieurs fois, les
      // lectures déjà rendues sont les premières parties et les retenues suivent, dans l'ordre d'arrivée.
      const rangs = new Map(), vus = new Map();
      e.partis.forEach((c, i) => { if (!rangs.has(c)) rangs.set(c, []); rangs.get(c).push(i); });
      const ordonnees = tenues.map(t => {
        const k = vus.get(t.chemin) || 0, r = rangs.get(t.chemin), encore = tenues.filter(x => x.chemin === t.chemin).length;
        vus.set(t.chemin, k + 1);
        return { t, rang: r[r.length - encore + k] };
      }).sort((x, y) => x.rang - y.rang).map(x => x.t);
      tenues = ordonnees;
      return { parties: e.partis, retenues: ordonnees.map(t => t.chemin), minuteurs: e.minuteurs };
    },
    // Rend les lectures retenues désignées : true (toutes), un nombre (les n premières dans l'ordre du
    // dernier repos), ou une fonction (chemin sans paramètres, chemin complet) → booléen. La réponse
    // est celle du faux hub de l'essai. Rend la liste des chemins rendus.
    liberer(quoi = true) {
      const choisies = [], gardees = [];
      tenues.forEach((t, i) => {
        const oui = typeof quoi === 'function' ? quoi(t.nom, t.chemin) : typeof quoi === 'number' ? i < quoi : !!quoi;
        (oui ? choisies : gardees).push(t);
      });
      tenues = gardees;
      for (const t of choisies) { rendus++; t.route.fallback().catch(() => {}); }
      return choisies.map(t => t.chemin);
    },
    retenues() { return tenues.map(t => t.chemin); }
  };
  return porte;
};
