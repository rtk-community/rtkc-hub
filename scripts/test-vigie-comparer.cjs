// SPDX-License-Identifier: AGPL-3.0-or-later
// Essais de l'outil scripts/vigie-comparer.cjs lui-même (version 2 du protocole, par défaut, et la
// version 1, option --v1) sur de petites pages fabriquées ici : une maquette et des « pages » qui en
// diffèrent d'une seule chose. Squelette (en-tête, menu « Affichage ») pris de la page
// c/rtkc-hub/vigie/connexion.html, avec hub.css et affichage.js du même dossier. Tout est en
// fichiers locaux, dans un dossier temporaire ; rien ne sort de la machine.
// Attendu :
//   - page identique : conforme (v2 par défaut ou --v2, et v1 avec --v1) ;
//   - différence de couleur (feuille de la page, même balisage) : échec en C2, rien en C1 ;
//   - liste de 50 lignes contre 14 lignes de même structure (textes différents) : conforme ;
//   - graphique svg aux données différentes (tracé, points, largeur) : conforme ;
//   - icône différente : échec en C1 ;
//   - panneau plus étroit (max-width, compté « N » en C1) : échec en C3 ;
//   - partie ajoutée trop large à 360 px : échec en C5 (défilement), pas en C3 ;
//   - partie ajoutée avec une classe inconnue : échec en C5 ; avec une couleur en dur (code ou nom) : échec en C5 ;
//     avec transparent, currentColor, color-mix de variables : conforme (amendement C5 du 16/12) ;
//     avec des classes des maquettes et des couleurs var(--…) : conforme ;
//   - différences couvertes par des écarts listés : conforme, différences rendues comme listées, écart
//     inutile signalé ; écart mal écrit : refusé (code 2) ; écart trop large (« main », « main * ») : non conforme ;
//   - partie ajoutée : couleur en dur dans le repli de var(), couleur système, élément <style> : échec en C5 ;
//   - élément affiché hors du bloc de langue (bandeau sur body) : échec en C1 ;
//   - deuxième amendement : text-align, visibility, ::before, largeur d'un bouton (hub.css de la page
//     modifiée) : échec en C2 ; ce qui est en plus sous un élément listé, svg ajouté en fill="#…",
//     feuille de style en plus : échec en C5 ;
//   - troisième amendement : hub.css de la page avec filter, transform, text-shadow, order ou une autre
//     propriété que cursor dans le bloc final, une règle hors du bloc, un @media : échec en C5 ; bloc final
//     de règles cursor seulement : conforme ;
//   - quatrième amendement : bloc <!-- vigie:ajouts-haut --> sur une autre page qu'alertes.html ou
//     rapports.html, deux blocs, couleur en dur dans le bloc : échec en C5 ; bloc conforme sur alertes.html :
//     conforme (retiré avant C1 à C3) ;
//   - cinquième amendement : style réécrit (guillemets, espaces) : conforme ; une déclaration changée : échec
//     en C1, et la différence rendue est cette déclaration seulement ;
//   - sixième amendement : frère absent au milieu, frère en plus au milieu : une seule différence C1 ;
//     frère absent et attribut changé sur un frère apparié : les deux, et rien d'autre ;
//   - septième amendement (pages de la Station) : feuille de référence vigie.css (--feuille vigie.css) :
//     conforme ; la même avec une autre propriété que cursor dans son bloc final : échec en C5 ; page
//     servie sur 127.0.0.1 dont le bandeau « injoignable » n'apparaît qu'après des réponses 503 (champ
//     « muet » du jeu) : conforme. Les deux essais « conforme » échouent avec l'outil d'avant (2fcfb4953).
//   - capture sans toucher au balisage : une page qui refait un champ <input> pendant la capture (comme une
//     page qui se redessine) reste conforme ; la capture ne laisse aucun attribut style sur les champs.
//   - amendement de l'outil (16/12 soir) : maquette avec une fenêtre ouverte (voile sur l'en-tête et
//     son menu « Affichage »), comparée à elle-même : conforme (l'outil d'avant ne pouvait pas cliquer
//     dans le menu et s'arrêtait en erreur) ; page qui ne suit pas l'affichage demandé (sans le script du
//     menu) : arrêt sans mesure, code 3. Champs « cibles » et « statuts » (repris de l'outil du hub,
//     4c657be39) : bloc d'un catalogue d'états contre le même bloc rangé autrement dans la page : conforme ;
//     icône d'état différente, cible absente : échec en C1 ; page qui montre un refus quand le jeu donne
//     401 : conforme, échec si la réponse est 200 ; champ mal écrit : refusé (code 2).
//   - huitième amendement de la Station (17/12/2026) : panneau de trois lignes d'interrupteur identiques (textes
//     différents) contre deux : échec en C1, une seule différence (« lignes d'interrupteur répétées »),
//     rattachée à la première ligne ; trois contre trois : conforme ; trois contre deux avec l'écart
//     listé sur la première ligne : conforme ; trois contre deux avec role="switch" dans la page (écart
//     du rôle listé) : échec en C1. Le premier et le dernier sont conformes avec l'outil d'avant (ab3ca58cc).
//   - huitième amendement du hub (16/12/2026, pages publiques, option --publiques, maquettes <page>.html et <page>.en.html,
//     publiques.css du hub) : page identique : conforme en 8 combinaisons (clair et sombre par la
//     préférence de l'appareil) ; règle sous prefers-color-scheme:dark : échec en C2 dans le thème sombre
//     seulement ; pied réel absent : échec en C1 (seul le <span> « Maquette : » est retiré) ; publiques.css
//     changée hors du bloc final : échec en C5 ; --telephone avec --publiques : refusé (code 2). Les quatre
//     premiers rendent le code 2 avec l'outil d'avant (c365b9538), qui ne connaît pas l'option.
// Usage : node scripts/test-vigie-comparer.cjs   (lancé par « make vigie-ui-check » du hub C)
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn } = require('child_process');
const http = require('http');

const RACINE = path.resolve(__dirname, '..');
const VIGIE = path.join(RACINE, 'c', 'rtkc-hub', 'vigie');
const OUTIL = path.join(RACINE, 'scripts', 'vigie-comparer.cjs');
// Un motif en argument ne lance que les essais dont le nom le contient (mise au point).
const motif = process.argv[2];

// Squelette : connexion.html sans son script, son <main> remplacé par le contenu de chaque essai.
const SQUELETTE = fs.readFileSync(path.join(VIGIE, 'connexion.html'), 'utf8')
  .replace('<script src="connexion.js" defer></script>\n', '')
  .replace('href="hub.css"', 'href="../hub.css"')
  .replace('src="affichage.js"', 'src="../affichage.js"');
if ((SQUELETTE.match(/<main class="main wrap">[\s\S]*?<\/main>/g) || []).length !== 2) throw new Error('squelette : deux <main> attendus');

function page(contenu, tete = '', corps = '', o = {}) {
  let n = 0, m = 0;
  let h = SQUELETTE.replace('</head>', tete + '</head>').replace('</body>', corps + '</body>')
    .replace(/<main class="main wrap">[\s\S]*?<\/main>/g, () => `<main class="main wrap">\n${contenu(n++ === 0 ? 'fr' : 'en')}\n</main>`);
  // Fenêtre ouverte, placée comme dans les maquettes : après </main>, dans le bloc .app de la langue.
  if (o.fenetre) h = h.replace(/<\/main><\/div>/g, () => `</main>${FENETRE(m++ === 0 ? 'fr' : 'en')}</div>`);
  if (o.sansAffichage) h = h.replace('<script src="../affichage.js" defer></script>\n', '');
  return h;
}

// Fenêtre ouverte (amendement de l'outil, 16/12 soir) : voile (.voile de hub.css, fixe, sur toute la page,
// en-tête et menu « Affichage » compris) et sa boîte de dialogue.
const FENETRE = (langue) => `<div class="voile"><div class="dlg" role="dialog" aria-modal="true" aria-labelledby="dlgT-${langue}"><h2 id="dlgT-${langue}">${langue === 'fr' ? 'Relancer la liaison ?' : 'Restart the link?'}</h2><p>${langue === 'fr' ? 'La liaison est fermée puis rouverte.' : 'The link is closed and opened again.'}</p><div class="pied"><button type="button" style="min-height:44px;padding:0 18px;border-radius:10px;background:var(--ink);color:var(--onacc);border:1px solid var(--ink)">OK</button></div></div></div>`;

// Valeur entre guillemets dans un style (cinquième amendement) : écrite ici comme dans la maquette.
const STYLE_SPAN = "font-family:'IBM Plex Mono', ui-monospace, monospace;letter-spacing:.02em";
const ICONE = (d) => `<svg aria-hidden="true" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" style="flex:none"><path d="${d}"/></svg>`;
function contenu(o = {}) {
  const lignes = o.lignes || 14;
  const h2 = o.h2Style || 'margin:0;font-size:18px;color:var(--ink)';
  return (langue) => {
    const tr = Array.from({ length: lignes }, (_, i) => `<tr><td>${langue} ligne ${i + 1}</td><td style="text-align:right">${(i * 37) % 101}</td></tr>`).join('');
    const graphique = o.graphique
      ? `<svg role="img" aria-label="courbe réelle" width="580" height="120" viewBox="0 0 600 120" style="width:100%;height:120px;display:block"><path d="M0 90 L150 30 L300 60 L600 10" stroke="var(--ok)" fill="none"/><circle cx="150" cy="30" r="3" style="fill:var(--ok)"/><circle cx="300" cy="60" r="3" style="fill:var(--ok)"/></svg>`
      : `<svg role="img" aria-label="courbe fictive" width="600" height="120" viewBox="0 0 600 120" style="width:100%;height:120px;display:block"><path d="M0 100 L600 20" stroke="var(--ok)" fill="none"/></svg>`;
    return (o.haut ? o.haut.map((h) => `<!-- vigie:ajouts-haut -->\n${h}\n<!-- /vigie:ajouts-haut -->\n`).join('') : '')
      + `<section class="p" style="display:flex;flex-direction:column;gap:12px;max-width:${o.largeur || '100%'}"><h2 style="${h2}">${langue === 'fr' ? 'Titre' : 'Title'}${o.dansH2 || ''}</h2>`
      + (o.champ ? `<input id="essai-champ-${langue}" value="valeur">` : '') + (o.avantTbl || '') + (o.sansTbl ? '' : `<div class="tbl"><table><tbody>${tr}</tbody></table></div>`) + graphique
      + (o.sansP ? '' : `<p style="${o.pStyle || 'margin:0;display:flex;gap:6px'}">${ICONE(o.icone || 'M5 12h14M13.500 6.500 19 12')}<span style="${(o.spanStyle || STYLE_SPAN).replace(/"/g, '&quot;')}">texte</span></p>`)
      + `<div><button type="button" style="display:inline-flex;align-items:center;min-height:44px;padding:0 18px;border-radius:10px;background:var(--ink);color:var(--onacc);border:1px solid var(--ink)">OK</button></div></section>`
      + (o.enPlus ? `\n${o.enPlus}` : '')
      + (o.ajouts ? `\n<!-- vigie:ajouts -->\n${o.ajouts}` : '')
      + (o.maquette ? '\n<footer style="font-size:12px;color:var(--mut)">Maquette : toutes les valeurs sont fictives.</footer>' : '');
  };
}

// Pages publiques (huitième amendement) : squelette des maquettes docs/maquettes/publiques/ (pas de
// script, une page par langue, .app, pied .pf dont le dernier <span> est « Maquette : … »).
function pagePub(langue, o = {}) {
  const fr = langue === 'fr';
  return `<!doctype html>\n<html lang="${langue}">\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width,initial-scale=1">\n`
    + `<meta name="color-scheme" content="light dark">\n<title>essai</title>\n<link rel="stylesheet" href="../publiques.css">\n</head>\n<body>\n<div class="app">\n`
    + `<a class="skip" href="#contenu">${fr ? 'Aller au contenu' : 'Skip to content'}</a>\n<header class="top"><div class="wrap"><div class="bar">`
    + `<div style="flex:1 1 0;min-width:0"><div class="nm" style="font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-weight:600">${fr ? 'Réseau' : 'Network'}</div></div>`
    + `<a class="lang" href="#" hreflang="${fr ? 'en' : 'fr'}" lang="${fr ? 'en' : 'fr'}">${fr ? 'English' : 'Français'}</a></div>\n`
    + `<nav class="pnav" aria-label="p"><a href="#" aria-current="page">${fr ? 'État' : 'Status'}</a><a href="#">${fr ? 'Aide' : 'Help'}</a></nav></div></header>\n`
    + `<main class="main wrap" id="contenu">\n<section class="p"><h2 style="margin:0;font-size:18px;color:var(--ink)">${fr ? 'Titre' : 'Title'}</h2>`
    + `<p style="margin:0;font-size:13px;color:var(--mut)">${fr ? 'texte' : 'text'}</p></section>\n`
    + (o.sansPied ? '' : `<footer class="pf"><span>${fr ? 'Relevé' : 'Reading'}</span>\n<span><a href="#">${fr ? 'Vie privée' : 'Privacy'}</a></span>\n`
      + (o.maquette ? `<span>${fr ? 'Maquette : toutes les valeurs sont fictives.' : 'Mock-up: all values are made up.'}</span>` : '') + '</footer>\n')
    + '</main></div>\n</body>\n</html>\n';
}
const ESSAIS_PUB = [
  { nom: 'publiques : page identique : conforme, 8 combinaisons (clair, sombre)', publiques: true, code: 0,
    rapport: (r) => r.conforme && r.resultats.length === 8 && r.resultats.every((x) => ['clair', 'sombre'].includes(x.theme) && x.v2.C5.length === 0) },
  { nom: 'publiques : règle du thème sombre : échec en C2 dans le thème sombre seulement', publiques: true, code: 1,
    css: '@media (prefers-color-scheme:dark){main section.p{border-top-width:5px}}',
    rapport: (r) => r.resultats.filter((x) => x.theme === 'sombre').every((x) => x.v2.C2.non_listees > 0)
      && r.resultats.filter((x) => x.theme === 'clair').every((x) => x.v2.C2.non_listees === 0) },
  { nom: 'publiques : pied réel absent : échec en C1 (seul le span « Maquette » est retiré)', publiques: true, code: 1, sansPied: true,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => d.critere === 'C1' && /absent de la page : « footer\.pf/.test(d.difference))) },
  { nom: 'publiques : publiques.css changée hors du bloc final : échec en C5', publiques: true, code: 1, css: '.zz-rien{cursor:pointer}',
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /différente/.test(t))) },
  { nom: 'publiques : --telephone refusé (code 2)', publiques: true, telephone: true, code: 2 },
];

// Bloc haut (quatrième amendement) : panneau de filtres fait de classes des maquettes et de variables.
const HAUT = '<section class="p" style="display:flex;gap:12px"><p style="margin:0;color:var(--mut)">filtres</p></section>';
// Septième amendement : page qui relit /api/etat chaque seconde et montre le bandeau « injoignable »
// (div.offbar, en tête de main) dès qu'elle reçoit 503 ; la maquette a ce bandeau.
const SCRIPT_MUET = '<script>function relire(){fetch("/api/etat").then(function(r){if(r.status===503){document.querySelectorAll("main").forEach(function(m){if(!m.querySelector(".offbar")){var d=document.createElement("div");d.className="offbar";d.setAttribute("role","alert");m.prepend(d);}});}}).catch(function(){}).finally(function(){setTimeout(relire,1000);});}relire();</script>';
const OFFBAR = '<div class="offbar" role="alert"></div>\n';
// « cibles » (repris des essais de l'outil du hub, 4c657be39) : catalogue d'états (trois états d'un bloc
// côte à côte, comme les maquettes « …-etats-vides ») et page où ce bloc est rangé dans sa grille.
const ICO_VIDE = 'M12 7v5l3 2';
const ICO_INCONNU = 'M9.5 9.5a2.5 2.5 0 1 1 3.5 2.3';
function etatBloc(etiquette, icone, colonne = '') {
  return `<section class="p${colonne}"><div style="display:flex;align-items:center;gap:10px;margin-bottom:14px;min-width:0"><span style="color:var(--mut);display:flex">${ICONE('M4 6h16')}</span>`
    + `<h3 style="margin:0;font-size:17px;font-weight:600;min-width:0">Bloc</h3><span class="etq" style="margin-left:auto">${ICONE(icone)}<span>${etiquette}</span></span></div>`
    + `<div class="vide" role="status"><span class="vi">${ICONE(icone)}</span><div style="min-width:0"><p class="vt">Rien</p><p class="vx">Explication.</p></div></div></section>`;
}
const CATALOGUE = () => '<div class="cath"><h2>Bloc</h2><span>Page</span></div><div class="cat">'
  + etatBloc('Vide', ICO_VIDE) + etatBloc('Désactivé', 'M12 3v8') + etatBloc('Inconnu', ICO_INCONNU) + '</div>';
const PAGE_ETAT = (icone) => () => '<div class="g"><section class="p c4"><h2 style="margin:0">Autre panneau</h2><p style="margin:0">texte</p></section>'
  + etatBloc('Vide', icone, ' c8') + '</div>';
const CIBLE_VIDE = [{ nom: 'bloc vide', maquette: '.cat > section:nth-child(1)', page: 'main .g > section:nth-child(2)' }];
// « statuts » : la page lit /api/etat au chargement et montre un refus si la réponse est 401 (script en fin
// de corps : placé dans <head>, sa réponse pouvait arriver avant que <main> existe, sous charge).
const S_MSG = 'border:1px solid color-mix(in srgb,var(--err) 45%,transparent);background:color-mix(in srgb,var(--err) 10%,transparent);color:var(--ink)';
const REFUS = '<div class="msg" role="alert" style="' + S_MSG + '"><span>Refusé.</span></div>';
const REFUS_MAQ = () => REFUS + '<section class="p"><p style="margin:0">données</p></section>';
const REFUS_PAGE = () => '<section class="p"><p style="margin:0">données</p></section>';
const REFUS_SCRIPT = '<script>fetch("/api/etat").then(function(r){if(r.status!==401)return;document.querySelectorAll("main").forEach(function(m){m.insertAdjacentHTML("afterbegin",' + JSON.stringify(REFUS) + ');});});</script>';
const REFUS_JEU = (statut) => ({ api: { '/api/etat': { error: 'login_required' } }, statuts: { '/api/etat': statut } });
// « actions » (amendement de l'outil, 17/12) : un clic sur un bouton envoie une requête ; la page montre
// l'échec quand la Station répond 507 (comme la fenêtre « sauvegarde en échec »). Sans le clic, ou avec
// une réponse 200, le message manque : échec en C1 (contre-épreuves).
const CLIC_PAGE = () => '<section class="p" style="display:flex;flex-direction:column;gap:12px"><p style="margin:0">données</p><div class="fd"><input value="pourquoi"></div><div><button type="button" data-essai>OK</button></div></section>';
const CLIC_MAQ = () => '<section class="p" style="display:flex;flex-direction:column;gap:12px">' + REFUS + '<p style="margin:0">données</p><div class="fd"><input value="pourquoi"></div><div><button type="button">OK</button></div></section>';
const CLIC_SCRIPT = '<script>document.addEventListener("click",async function(ev){var b=ev.target.closest("[data-lang]:not([hidden]) main button[data-essai]");if(!b)return;var m=b.closest("section");'
  + 'var r=await fetch("/api/essai/sauvegarde",{method:"POST",body:m.querySelector("input")?m.querySelector("input").value:""});if(r.status!==507||m.querySelector("input").value!=="avant mise à jour")return;b.removeAttribute("data-essai");m.insertAdjacentHTML("afterbegin",' + JSON.stringify(REFUS) + ');});</script>';
const CLIC_JEU = (statut, actions) => ({ api: { '/api/essai/sauvegarde': { error: 'backup_no_space' } }, statuts: { '/api/essai/sauvegarde': statut }, actions });
// Huitième amendement : panneau « Fonctions » fait de lignes d'interrupteur (comme Réglages › Avancé du
// dessin de la Station), n lignes allumées, textes différents ; rôle de l'interrupteur au choix.
const LIGNES_SW = (n, role = 'img') => (langue) => '<section class="p"><h2 style="margin:0">' + (langue === 'fr' ? 'Fonctions' : 'Features') + '</h2>'
  + Array.from({ length: n }, (_, i) => '<div style="display:flex;align-items:center;gap:14px;padding:14px 0;border-top:1px solid var(--line)"><div style="flex:1;min-width:0">'
    + `<div style="font-weight:600;font-size:14.5px">${langue} fonction ${i + 1}</div><div style="font-size:13.5px;color:var(--ink2);line-height:1.5">texte ${i + 1}</div></div>`
    + `<span role="${role}" aria-label="fonction ${i + 1} : activée" style="position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;background:var(--ink)">`
    + '<span style="position:absolute;top:3px;left:19px;width:16px;height:16px;border-radius:50%;background:var(--bg)"></span></span></div>').join('') + '</section>';
const SW_LIGNE1 = 'main section.p > div:nth-child(2)';
const ESSAIS = [
  { nom: 'lignes d\'interrupteur 3 contre 2 : échec en C1 (huitième amendement)', maquette: LIGNES_SW(3), page: LIGNES_SW(2), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees === 1
      && x.v2.differences_non_listees.some((d) => d.critere === 'C1' && /^lignes d'interrupteur répétées : 3 dans la maquette, 2 dans la page/.test(d.difference)
        && /section\.p:nth-child\(1\) > div:nth-child\(2\)$/.test(d.element || d.chemin || ''))) },
  { nom: 'lignes d\'interrupteur 3 contre 3 : conforme', maquette: LIGNES_SW(3), page: LIGNES_SW(3), code: 0, rapport: (r) => r.conforme },
  { nom: 'lignes d\'interrupteur 3 contre 2, écart listé sur la première ligne : conforme', maquette: LIGNES_SW(3), page: LIGNES_SW(2), code: 0,
    ecarts: [{ selecteur: SW_LIGNE1, critere: 'C1', raison: 'essai', decision: 'essai' }], rapport: (r) => r.conforme },
  { nom: 'lignes d\'interrupteur 3 contre 2, role=switch dans la page (écart du rôle listé) : échec en C1', maquette: LIGNES_SW(3), page: LIGNES_SW(2, 'switch'), code: 1,
    ecarts: [{ selecteur: 'main [role=img]', critere: 'C1', raison: 'essai', decision: 'essai' }],
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => d.critere === 'C1' && /^lignes d'interrupteur répétées : 3 dans la maquette, 2 dans la page/.test(d.difference))) },
  { nom: 'page identique (v2, option --v2 explicite)', v2explicite: true, page: contenu(), code: 0, rapport: (r) => r.version === 2 && r.conforme && r.conforme_v1 },
  { nom: 'page identique (v1, option --v1)', v1: true, page: contenu(), code: 0, rapport: (r) => r.conforme && r.version === undefined },
  { nom: 'page identique (v2 par défaut)', page: contenu(), code: 0, rapport: (r) => r.version === 2 && r.conforme && r.conforme_v1 },
  { nom: 'couleur différente : échec en C2', page: contenu(), tete: '<style>main h2{color:#ff0000 !important}</style>', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C2.non_listees > 0 && x.v2.C1.non_listees === 0)
      && r.resultats.some((x) => x.v2.differences_non_listees.some((d) => d.critere === 'C2' && /color/.test(d.difference))) },
  { nom: 'liste de 50 lignes contre 14 : conforme (C1)', page: contenu({ lignes: 50 }), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C1.non_listees === 0 && !x.conforme_v1) },
  { nom: 'graphique svg aux données différentes : conforme', page: contenu({ graphique: true }), code: 0, rapport: (r) => r.conforme },
  { nom: 'icône différente : échec en C1', page: contenu({ icone: 'M5 12h10' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0) },
  { nom: 'panneau plus étroit (taille « N » en C1) : échec en C3', page: contenu({ largeur: '300px' }), code: 1,
    rapport: (r) => r.resultats.filter((x) => x.largeur === 'ordinateur').every((x) => x.v2.C3.non_listees > 0 && x.v2.C1.non_listees === 0) },
  { nom: 'partie ajoutée trop large à 360 px : échec en C5', page: contenu({ ajouts: '<section class="p" style="width:900px"><p>ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.filter((x) => x.largeur === 'telephone').every((x) => x.v2.C5.some((t) => /défilement horizontal/.test(t)) && x.v2.C3.non_listees === 0) },
  { nom: 'partie ajoutée, classe inconnue : échec en C5', page: contenu({ ajouts: '<section class="p zz-inconnue"><p>ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /zz-inconnue/.test(t)) && x.v2.C1.non_listees === 0) },
  { nom: 'partie ajoutée, couleur en dur : échec en C5', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:#ff0000">ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /#ff0000/.test(t))) },
  { nom: 'partie ajoutée conforme (classes des maquettes, var(--…), svg en currentColor, var(--…), none)', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:var(--mut)">ajout</p><svg aria-hidden="true" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="var(--ok)"><path d="M5 12h14" stroke="currentColor"/></svg><div class="tbl"><table><tbody><tr><td>a</td></tr></tbody></table></div></section>' }), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C5.length === 0) },
  { nom: 'partie ajoutée avec transparent, currentColor et color-mix de variables : conforme (amendement C5)', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:currentColor;background:transparent;border:1px solid color-mix(in srgb,var(--ok) 33%,transparent)">ajout</p></section>' }), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C5.length === 0) },
  { nom: 'partie ajoutée avec un nom de couleur : échec en C5', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:red">ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /red/.test(t))) },
  { nom: 'deux commentaires vigie:ajouts : échec en C5', page: contenu({ ajouts: '<section class="p"><p>a</p></section>\n<!-- vigie:ajouts -->' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /un seul par page/.test(t))) },
  { nom: 'écarts listés : conforme, rendus, écart inutile signalé', page: contenu({ h2Style: 'margin:0;font-size:20px;color:var(--ink)' }), code: 0,
    ecarts: [
      { selecteur: 'main h2', critere: 'C1', raison: 'essai de l’outil', decision: 'essai' },
      { selecteur: 'main h2', critere: 'C2', raison: 'essai de l’outil', decision: 'essai' },
      { selecteur: 'main .zz-jamais', critere: 'C3', raison: 'essai de l’outil', decision: 'essai' },
    ],
    rapport: (r) => r.conforme && r.ecarts_a_retirer.length === 1 && r.ecarts_a_retirer[0].ecart === 3
      && r.resultats.every((x) => x.v2.C1.listees > 0 && x.v2.C2.listees > 0 && x.v2.C1.non_listees === 0 && x.v2.C2.non_listees === 0)
      && r.resultats.every((x) => x.v2.differences_listees.some((d) => d.critere === 'C2' && /font-size/.test(d.difference) && d.ecarts.includes(2))) },
  { nom: 'même différence sans écart : échec', page: contenu({ h2Style: 'margin:0;font-size:20px;color:var(--ink)' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0 && x.v2.C2.non_listees > 0) },
  { nom: 'écart sans décision : refusé', page: contenu(), code: 2, ecarts: [{ selecteur: 'main h2', critere: 'C1', raison: 'x' }] },
  // Relecture du 16/12/2026 : cas qui passaient à tort avant correction de l'outil.
  { nom: 'écart « main * » (toute la page) : refusé, non conforme', page: contenu({ h2Style: 'margin:0;font-size:20px;color:var(--ink)' }), code: 1,
    ecarts: [
      { selecteur: 'main *', critere: 'C1', raison: 'essai de l’outil', decision: 'essai' },
      { selecteur: 'main *', critere: 'C2', raison: 'essai de l’outil', decision: 'essai' },
    ],
    rapport: (r) => r.resultats.every((x) => x.v2.selecteurs_invalides.length === 2 && x.v2.selecteurs_invalides.every((t) => /trop large/.test(t))) },
  { nom: 'écart « main » : panneau en plus hors de la partie ajoutée, refusé', page: contenu({ enPlus: '<section class="p" style="background:#ff0000"><p>en plus</p></section>' }), code: 1,
    ecarts: [{ selecteur: 'main', critere: 'C1', raison: 'essai de l’outil', decision: 'essai' }],
    rapport: (r) => r.resultats.every((x) => x.v2.selecteurs_invalides.some((t) => /trop large/.test(t)) && x.v2.C1.non_listees > 0) },
  { nom: 'partie ajoutée, couleur en dur dans le repli de var() : échec en C5', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:var(--zz-absente, #ff0000)">ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /#ff0000/.test(t))) },
  { nom: 'partie ajoutée, couleur système (CanvasText) : échec en C5', page: contenu({ ajouts: '<section class="p"><p style="margin:0;color:CanvasText">ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /CanvasText/.test(t))) },
  { nom: 'partie ajoutée, couleur en dur dans un élément <style> : échec en C5', page: contenu({ ajouts: '<style>main section.p:last-of-type p{color:#ff0000}</style><section class="p"><p>ajout</p></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /#ff0000/.test(t))) },
  { nom: 'bandeau affiché hors du bloc de langue : échec en C1', page: contenu(), corps: '<div style="position:fixed;top:0;left:0;right:0;padding:8px;background:var(--bad)">bandeau</div>', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => d.critere === 'C1' && /hors du bloc de langue/.test(d.difference))) },
  // Deuxième amendement du 16/12/2026 : chaque essai échoue (code 0) avec l'outil d'avant (6f34842ca).
  // « css » : hub.css de la page modifiée (même nom de fichier), le balisage restant celui de la maquette.
  { nom: 'C2 étendu : text-align différent : échec en C2', page: contenu(), css: 'main h2{text-align:center}', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C2.non_listees > 0 && x.v2.differences_non_listees.some((d) => /^text-align/.test(d.difference))) },
  { nom: 'C2 étendu : texte caché (visibility) : échec en C2', page: contenu(), css: 'main section.p > p{visibility:hidden}', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => /^visibility/.test(d.difference))) },
  { nom: 'C2 étendu : pseudo-élément ::before en plus : échec en C2', page: contenu(), css: 'main h2::before{content:"*";color:var(--bad)}', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => /^::before content/.test(d.difference))) },
  { nom: 'C2 étendu : bouton plus large : échec en C2', page: contenu(), css: 'main section.p button{min-width:240px}', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => /^largeur de la commande/.test(d.difference))) },
  { nom: 'C4 : ce qui est en plus sous un élément listé est examiné en C5', page: contenu({ dansH2: '<span class="zz-inconnue" style="color:#ff0000">!</span>' }), code: 1,
    ecarts: [{ selecteur: 'main h2', critere: 'C1', raison: 'essai de l’outil', decision: 'essai' }],
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees === 0 && x.v2.C5.some((t) => /zz-inconnue/.test(t)) && x.v2.C5.some((t) => /#ff0000/.test(t))) },
  { nom: 'C5 : svg ajouté avec fill en dur : échec en C5', page: contenu({ ajouts: '<section class="p"><svg aria-hidden="true" width="16" height="16" viewBox="0 0 24 24"><path fill="#ff0000" d="M0 0h24v24H0z"/></svg></section>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /fill="#ff0000"/.test(t))) },
  { nom: 'C5 : feuille de style en plus (lien et <style>) : échec en C5', page: contenu(), tete: '<link rel="stylesheet" href="../zz-autre.css"><style>.zz-rien{color:var(--ink)}</style>', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /zz-autre\.css/.test(t)) && x.v2.C5.some((t) => /élément <style>/.test(t))) },
  // Troisième amendement du 16/12/2026 (contenu de hub.css) : chaque essai en échec rend « conforme »
  // avec l'outil d'avant (089e859d6), sauf le dernier, qui doit rester conforme. Les règles « .zz-rien »
  // ne prennent aucun élément : seul le contrôle de la feuille peut les voir. Une règle cursor sur un
  // élément apparié reste vue par C2 (cursor, deuxième amendement).
  ...[['filter', 'main section.p{filter:invert(1)}'], ['transform', 'main h2{transform:rotate(180deg)}'],
    ['text-shadow', 'main h2{text-shadow:0 0 6px var(--bad)}'], ['order', 'main section.p > p{order:-1}']].map(([n, r]) => (
    { nom: `hub.css : ${n} dans le bloc vigie:ajouts : échec en C5`, page: contenu(), css: `/* vigie:ajouts */\n${r}`, code: 1,
      rapport: (x) => x.resultats.every((y) => y.v2.C5.some((t) => new RegExp('déclaration « ' + n).test(t))) })),
  { nom: 'hub.css : autre propriété que cursor dans le bloc : échec en C5', page: contenu(), css: '/* vigie:ajouts */\n.zz-rien{cursor:pointer;color:var(--ink)}', code: 1,
    rapport: (x) => x.resultats.every((y) => y.v2.C5.some((t) => /déclaration « color/.test(t)) && !y.v2.C5.some((t) => /cursor:pointer/.test(t))) },
  { nom: 'hub.css : règle hors du bloc (même cursor) : échec en C5', page: contenu(), css: '.zz-rien{cursor:pointer}', code: 1,
    rapport: (x) => x.resultats.every((y) => y.v2.C5.some((t) => /hub\.css différente/.test(t))) },
  { nom: 'hub.css : @media dans le bloc : échec en C5', page: contenu(), css: '/* vigie:ajouts */\n@media (min-width:1px){.zz-rien{cursor:pointer}}', code: 1,
    rapport: (x) => x.resultats.every((y) => y.v2.C5.some((t) => /« @ » interdit/.test(t))) },
  { nom: 'hub.css : bloc vigie:ajouts de cursor seulement : conforme', page: contenu(), css: '/* vigie:ajouts */\n/* clic sur le graphique (son contenu est une donnée, hors de C2) */\nmain section.p svg[role=img] path{cursor:pointer}', code: 0,
    rapport: (x) => x.conforme && x.resultats.every((y) => y.v2.C5.length === 0) },
  // Quatrième amendement du 16/12/2026 (bloc vigie:ajouts-haut) : chaque essai rend autre chose avec
  // l'outil d'avant (1d117eb84), qui ne connaît pas ce bloc (il le voit « en plus » en C1, sans rien en C5).
  // « fichier » : nom de la vraie page (le bloc n'est permis que sur alertes.html et rapports.html).
  { nom: 'bloc haut sur une autre page : échec en C5', page: contenu({ haut: [HAUT] }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /n'y a pas droit/.test(t))) },
  { nom: 'deux blocs haut : échec en C5', fichier: 'alertes.html', page: contenu({ haut: [HAUT, HAUT] }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /un seul bloc par page/.test(t))) },
  { nom: 'bloc haut avec une couleur en dur : échec en C5 seulement', fichier: 'rapports.html', page: contenu({ haut: ['<section class="p"><p style="margin:0;color:#ff0000">filtres</p></section>'] }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.length === 1 && /#ff0000/.test(x.v2.C5[0]) && x.v2.C1.non_listees === 0 && x.v2.C2.non_listees === 0 && x.v2.C3.non_listees === 0) },
  { nom: 'bloc haut conforme (alertes.html) : conforme', fichier: 'alertes.html', page: contenu({ haut: [HAUT] }), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C5.length === 0 && x.v2.C1.non_listees === 0) },
  // Cinquième amendement du 16/12/2026 (style analysé) : le premier rend « non conforme » avec l'outil
  // d'avant ; le second y rend aussi « non conforme », mais sa différence y est écrite avec les guillemets
  // et espaces de chaque côté, pas seulement la déclaration changée.
  { nom: 'style réécrit (guillemets, espaces) : conforme', page: contenu({ spanStyle: 'font-family: "IBM Plex Mono",ui-monospace,  monospace ; letter-spacing: .02em ;' }), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C1.non_listees === 0) },
  { nom: 'style réécrit avec une déclaration changée : échec en C1, sur cette déclaration seulement', page: contenu({ spanStyle: 'font-family: "IBM Plex Mono",ui-monospace,  monospace ; letter-spacing: .05em' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => {
      const m = /^description « (.*) » ≠ « (.*) »$/.exec(d.difference);
      return d.critere === 'C1' && m && m[1] !== m[2] && m[1] === m[2].replace('.05em', '.02em');
    })) },
  // Sixième amendement du 16/12/2026 (appariement par plus longue suite commune) : chacun rend autre
  // chose avec l'outil d'avant (68d655083), qui apparie par rang et décale les frères suivants.
  { nom: 'frère absent au milieu : une seule différence C1 (absent)', page: contenu({ sansP: true }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees === 1
      && x.v2.differences_non_listees.filter((d) => d.critere === 'C1').every((d) => /^absent de la page : « p\[/.test(d.difference))) },
  { nom: 'frère en plus au milieu : une seule différence C1 (en plus)', page: contenu({ avantTbl: '<p style="margin:0">en plus</p>' }), code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees === 1 && x.v2.C5.length === 0
      && x.v2.differences_non_listees.filter((d) => d.critere === 'C1').every((d) => /^en plus dans la page, sous cet élément : « p\[style=margin:0\] »$/.test(d.difference))) },
  { nom: 'frère absent et attribut changé sur un frère apparié : les deux différences, rien d\'autre en C1', page: contenu({ sansTbl: true, pStyle: 'margin:0;display:flex;gap:8px' }), code: 1,
    rapport: (r) => r.resultats.every((x) => {
      const c1 = x.v2.differences_non_listees.filter((d) => d.critere === 'C1');
      return x.v2.C1.non_listees === 2 && c1.some((d) => /^absent de la page : « div\.tbl/.test(d.difference))
        && c1.some((d) => /^description « p\[style=margin:0;display:flex;gap:6px\] » ≠ « p\[style=margin:0;display:flex;gap:8px\] »$/.test(d.difference));
    }) },
  // Septième amendement du 16/12/2026 (pages de la Station).
  { nom: 'feuille vigie.css (--feuille vigie.css) : conforme', feuille: 'vigie.css', page: contenu(), code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C5.length === 0) },
  { nom: 'feuille vigie.css avec color dans le bloc final : échec en C5', feuille: 'vigie.css', page: contenu(), css: '/* vigie:ajouts */\n.zz-rien{color:var(--ink)}', code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C5.some((t) => /bloc \/\* vigie:ajouts \*\/ de vigie\.css : déclaration « color/.test(t))) },
  { nom: 'état injoignable (champ « muet » du jeu, page sur 127.0.0.1) : conforme', serveur: true, muet: 1500, tete: SCRIPT_MUET,
    page: contenu(), maquetteAvant: OFFBAR, code: 0, rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C1.non_listees === 0) },
  // Instabilité du 16/12/2026 (textes-legaux.html, une combinaison sur 16 au hasard) : la capture d'écran
  // laissait style="" sur les champs de la maquette ; une page qui refait ses champs après coup différait en C1.
  // Ici la page refait son champ dès qu'un style y est posé : sans caret « initial », échec en C1 à chaque fois.
  { nom: 'capture sans toucher au balisage : champ refait pendant la capture, conforme', maquette: contenu({ champ: true, maquette: true }), page: contenu({ champ: true }),
    corps: '<script>new MutationObserver(() => document.querySelectorAll("input[id^=essai-champ][style]").forEach((e) => { const n = document.createElement("input"); n.id = e.id; n.value = e.value; e.replaceWith(n); })).observe(document, { attributes: true, subtree: true, attributeFilter: ["style"] });</script>',
    code: 0, rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C1.non_listees === 0) },
  // Amendement de l'outil (16/12 soir).
  { nom: 'fenêtre ouverte (voile sur l\'en-tête), maquette comparée à elle-même : conforme', fenetre: true, page: contenu(), code: 0,
    rapport: (r) => r.conforme && r.conforme_v1 && r.resultats.length === 16 && r.resultats.every((x) => x.v2.C1.non_listees === 0 && x.v2.C5.length === 0) },
  { nom: 'page qui ne suit pas l\'affichage demandé (sans le script du menu) : arrêt sans mesure, code 3', sansAffichage: true, page: contenu(), code: 3,
    sortie: /l'affichage demandé \(sombre, en\) n'est pas celui montré/ },
  // Champs « cibles » et « statuts » (amendement de l'outil, 16/12 soir ; essais repris de l'outil du hub).
  { nom: 'cibles : bloc du catalogue d\'états contre le même bloc rangé dans la page : conforme', maquette: CATALOGUE, page: PAGE_ETAT(ICO_VIDE),
    jeu: { cibles: CIBLE_VIDE }, code: 0,
    rapport: (r) => r.conforme && r.resultats.every((x) => x.v2.C1.non_listees === 0 && x.v2.C2.non_listees === 0 && x.v2.C3.non_listees === 0 && x.v2.paires > 10) },
  { nom: 'cibles : icône d\'état différente dans la cible : échec en C1', maquette: CATALOGUE, page: PAGE_ETAT(ICO_INCONNU),
    jeu: { cibles: CIBLE_VIDE }, code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0 && x.v2.differences_non_listees.every((d) => /^\[cible bloc vide\]/.test(d.element))) },
  { nom: 'cibles : cible absente de la page : échec en C1', maquette: CATALOGUE, page: PAGE_ETAT(ICO_VIDE),
    jeu: { cibles: [{ nom: 'absente', maquette: '.cat > section:nth-child(1)', page: 'main .g > section:nth-child(9)' }] }, code: 1,
    rapport: (r) => r.resultats.every((x) => x.v2.differences_non_listees.some((d) => /introuvable dans la page/.test(d.difference))) },
  { nom: 'statuts : la page montre le refus donné par le jeu (401) : conforme', serveur: true, maquette: REFUS_MAQ, page: REFUS_PAGE, corps: REFUS_SCRIPT,
    jeu: REFUS_JEU(401), code: 0, rapport: (r) => r.conforme },
  { nom: 'statuts : même page, la réponse est 200 : échec en C1', serveur: true, maquette: REFUS_MAQ, page: REFUS_PAGE, corps: REFUS_SCRIPT,
    jeu: REFUS_JEU(200), code: 1, rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0) },
  // Champ « actions » (amendement de l'outil, 17/12 ; essais repris de l'outil du hub).
  { nom: 'actions : clic sans remplir le champ attendu : échec en C1', serveur: true, maquette: CLIC_MAQ, page: CLIC_PAGE, corps: CLIC_SCRIPT,
    jeu: CLIC_JEU(507, [{ cliquer: 'main button[data-essai]' }]), code: 1, rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0) },
  { nom: 'actions : remplir puis cliquer (attendre et touche en plus), la Station répond 507, message montré : conforme', serveur: true, maquette: CLIC_MAQ, page: CLIC_PAGE, corps: CLIC_SCRIPT,
    jeu: CLIC_JEU(507, [{ attendre: 'main button[data-essai]' }, { touche: 'Shift' }, { remplir: 'main .fd input', texte: 'avant mise à jour' }, { cliquer: 'main button[data-essai]' }]), code: 0, rapport: (r) => r.conforme },
  { nom: 'actions : même jeu sans le clic : échec en C1', serveur: true, maquette: CLIC_MAQ, page: CLIC_PAGE, corps: CLIC_SCRIPT,
    jeu: CLIC_JEU(507), code: 1, rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0) },
  { nom: 'actions : clic, la Station répond 200 : échec en C1', serveur: true, maquette: CLIC_MAQ, page: CLIC_PAGE, corps: CLIC_SCRIPT,
    jeu: CLIC_JEU(200, [{ remplir: 'main .fd input', texte: 'avant mise à jour' }, { cliquer: 'main button[data-essai]' }]), code: 1, rapport: (r) => r.resultats.every((x) => x.v2.C1.non_listees > 0) },
  ...[['action inconnue', { actions: [{ taper: 'x' }] }], ['deux actions dans une', { actions: [{ cliquer: 'a', touche: 'Tab' }] }],
    ['remplir sans texte', { actions: [{ remplir: 'input' }] }], ['actions qui ne sont pas une liste', { actions: { cliquer: 'a' } }]].map(([n, j]) => (
    { nom: `jeu : ${n} : refusé`, page: contenu(), jeu: j, code: 2 })),
  ...[['statut hors de « api »', { statuts: { '/api/x': 401 } }], ['statut qui n\'est pas un code HTTP', { api: { '/api/x': {} }, statuts: { '/api/x': 42 } }],
    ['cibles vides', { cibles: [] }], ['cible sans sélecteur de page', { cibles: [{ nom: 'x', maquette: 'main' }] }]].map(([n, j]) => (
    { nom: `jeu : ${n} : refusé`, page: contenu(), jeu: j, code: 2 })),
];

function lancer(args) {
  return new Promise((ok) => {
    const p = spawn(process.execPath, [OUTIL, ...args], { cwd: RACINE, stdio: ['ignore', 'pipe', 'pipe'] });
    let sortie = '';
    p.stdout.on('data', (d) => { sortie += d; });
    p.stderr.on('data', (d) => { sortie += d; });
    p.on('close', (code) => ok({ code, sortie }));
  });
}

(async () => {
  const d = fs.mkdtempSync(path.join(os.tmpdir(), 'test-vigie-comparer-'));
  const echecs = [];
  try {
    // Feuille des maquettes : hub.css du hub sans son bloc final « /* vigie:ajouts */ » (règles de
    // curseur propres aux pages, que les maquettes n'ont pas) ; les essais « css » y ajoutent le leur.
    const css = fs.readFileSync(path.join(VIGIE, 'hub.css'), 'utf8').replace(/\r\n/g, '\n');
    const marque = css.split('\n').findIndex((l) => l.trim() === '/* vigie:ajouts */');
    fs.writeFileSync(path.join(d, 'hub.css'), marque < 0 ? css : css.split('\n').slice(0, marque).join('\n') + '\n');
    fs.copyFileSync(path.join(VIGIE, 'affichage.js'), path.join(d, 'affichage.js'));
    fs.mkdirSync(path.join(d, 'maquettes'));
    fs.mkdirSync(path.join(d, 'pages'));
    const maquette = path.join(d, 'maquettes', 'essai.html');
    fs.writeFileSync(maquette, page(contenu({ maquette: true })));
    let k = 0;
    // Petit serveur sur 127.0.0.1 (septième amendement, état « injoignable ») : sert les fichiers du
    // dossier temporaire ; ses /api/ sont donnés par l'outil (jeu), il ne les voit jamais.
    const serveur = http.createServer((q, s) => {
      const f = path.join(d, decodeURIComponent(new URL(q.url, 'http://127.0.0.1').pathname));
      if (!f.startsWith(d + path.sep) || !fs.existsSync(f) || !fs.statSync(f).isFile()) { s.writeHead(404); s.end(); return; }
      s.writeHead(200, { 'content-type': f.endsWith('.css') ? 'text/css' : f.endsWith('.js') ? 'text/javascript' : 'text/html; charset=utf-8' });
      s.end(fs.readFileSync(f));
    });
    await new Promise((ok) => serveur.listen(0, '127.0.0.1', ok));
    const un = async (e) => {
      const n = ++k;
      let fp = path.join(d, 'pages', `page-${n}.html`);
      let maq = maquette;
      const feuille = e.feuille || 'hub.css';
      const lier = (h) => (e.feuille ? h.replace('href="../hub.css"', `href="../${e.feuille}"`) : h);
      if (e.css || e.fichier || e.feuille || e.maquetteAvant || e.fenetre) {
        // Page dans son propre dossier, avec une feuille modifiée ou renommée (--feuille), un nom de page,
        // ou sa propre maquette.
        const dc = path.join(d, `css-${n}`);
        fs.mkdirSync(path.join(dc, 'pages'), { recursive: true });
        fs.mkdirSync(path.join(dc, 'maquettes'), { recursive: true });
        const base = fs.readFileSync(path.join(d, 'hub.css'), 'utf8');
        fs.writeFileSync(path.join(dc, feuille), base + (e.css ? '\n' + e.css + '\n' : ''));
        if (e.feuille) fs.writeFileSync(path.join(dc, 'maquettes', feuille), base);
        fs.copyFileSync(path.join(d, 'affichage.js'), path.join(dc, 'affichage.js'));
        fp = path.join(dc, 'pages', e.fichier || `page-${n}.html`);
        if (e.feuille || e.maquetteAvant || e.fenetre) {
          maq = path.join(dc, 'maquettes', 'essai.html');
          const m = page(contenu({ maquette: true }), '', '', { fenetre: e.fenetre }).replace(/<main class="main wrap">\n/g, '<main class="main wrap">\n' + (e.maquetteAvant || ''));
          fs.writeFileSync(maq, e.feuille ? m.replace('href="../hub.css"', `href="${e.feuille}"`) : m);
        }
      }
      fs.writeFileSync(fp, lier(page(e.page, e.tete, e.corps, { fenetre: e.fenetre, sansAffichage: e.sansAffichage })));
      const jeu = path.join(d, `jeu-${n}.json`);
      const j = { ...(e.jeu || {}), ...(e.ecarts ? { ecarts: e.ecarts } : {}) };
      if (e.muet) { j.muet = e.muet; j.api = { '/api/etat': { ok: true } }; }
      fs.writeFileSync(jeu, JSON.stringify(j));
      const rap = path.join(d, `rapport-${n}.json`);
      if (e.maquette) { maq = path.join(d, 'maquettes', `essai-${n}.html`); fs.writeFileSync(maq, page(e.maquette)); }
      const url = e.serveur ? `http://127.0.0.1:${serveur.address().port}/${path.relative(d, fp).split(path.sep).join('/')}` : 'file://' + fp;
      const args = ['--maquette', maq, '--page', url, '--donnees', jeu, '--sortie', rap, '--maquettes', path.dirname(maquette)];
      if (e.feuille) args.push('--feuille', e.feuille);
      // Version 2 par défaut ; « --v2 » explicite encore accepté ; « --v1 » pour la version 1.
      const r = await lancer(e.v1 ? ['--v1', ...args] : e.v2explicite ? ['--v2', ...args] : args);
      let bon = r.code === e.code && (!e.sortie || e.sortie.test(r.sortie));
      if (bon && e.rapport) {
        try { bon = !!e.rapport(JSON.parse(fs.readFileSync(rap, 'utf8'))); } catch (x) { bon = false; }
      }
      console.log(`${bon ? 'ok    ' : 'ÉCHEC '}${e.nom} (code ${r.code}, attendu ${e.code})`);
      if (!bon) { echecs.push(e.nom); console.log(r.sortie.split('\n').slice(0, 30).map((l) => '      ' + l).join('\n')); }
    };
    // Deux à la fois (machine partagée).
    // Pages publiques : maquettes essai.html et essai.en.html, publiques.css du hub (sans bloc final).
    const cssPub = fs.readFileSync(path.join(VIGIE, 'publiques.css'), 'utf8').replace(/\r\n/g, '\n');
    const mPub = cssPub.split('\n').findIndex((l) => l.trim() === '/* vigie:ajouts */');
    fs.writeFileSync(path.join(d, 'publiques.css'), mPub < 0 ? cssPub : cssPub.split('\n').slice(0, mPub).join('\n') + '\n');
    fs.mkdirSync(path.join(d, 'maquettes-pub'));
    const maqPub = path.join(d, 'maquettes-pub', 'essai.html');
    fs.writeFileSync(maqPub, pagePub('fr', { maquette: true }));
    fs.writeFileSync(path.join(d, 'maquettes-pub', 'essai.en.html'), pagePub('en', { maquette: true }));
    const unPub = async (e) => {
      const n = ++k;
      const dc = path.join(d, `pub-${n}`);
      fs.mkdirSync(path.join(dc, 'pages'), { recursive: true });
      fs.writeFileSync(path.join(dc, 'publiques.css'), fs.readFileSync(path.join(d, 'publiques.css'), 'utf8') + (e.css ? '\n' + e.css + '\n' : ''));
      // Page en fichier local : sa version anglaise est essai.en.html (adresse lang=… sur le hub).
      const fp = path.join(dc, 'pages', 'essai.html');
      fs.writeFileSync(fp, pagePub('fr', e));
      fs.writeFileSync(path.join(dc, 'pages', 'essai.en.html'), pagePub('en', e));
      const jeu = path.join(d, `jeu-${n}.json`);
      fs.writeFileSync(jeu, '{}');
      const rap = path.join(d, `rapport-${n}.json`);
      const r = await lancer(['--publiques', '--maquette', maqPub, '--page', 'file://' + fp, '--donnees', jeu, '--sortie', rap,
        ...(e.telephone ? ['--telephone', maqPub] : [])]);
      let bon = r.code === e.code;
      if (bon && e.rapport) {
        try { bon = !!e.rapport(JSON.parse(fs.readFileSync(rap, 'utf8'))); } catch (x) { bon = false; }
      }
      console.log(`${bon ? 'ok    ' : 'ÉCHEC '}${e.nom} (code ${r.code}, attendu ${e.code})`);
      if (!bon) { echecs.push(e.nom); console.log(r.sortie.split('\n').slice(0, 30).map((l) => '      ' + l).join('\n')); }
    };
    const file = [...ESSAIS, ...ESSAIS_PUB].filter((e) => !motif || e.nom.includes(motif));
    await Promise.all([0, 1].map(async () => { while (file.length) { const e = file.shift(); await (e.publiques ? unPub(e) : un(e)); } }));
    serveur.close();
  } finally {
    fs.rmSync(d, { recursive: true, force: true });
  }
  console.log(`essais de vigie-comparer : ${echecs.length ? echecs.length + ' échec(s)' : 'OK'} (${motif ? 'motif « ' + motif + ' », ' : ''}${ESSAIS.length + ESSAIS_PUB.length} essais)`);
  process.exit(echecs.length ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
