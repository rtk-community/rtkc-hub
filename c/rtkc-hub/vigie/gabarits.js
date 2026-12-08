// SPDX-License-Identifier: AGPL-3.0-or-later
// Fichier produit par tools/vigie_gabarits.py à partir des gabarits de pages du hub : ne pas modifier à la main. Balisage exact ; les repères {{…}} sont remplis par coquille.js avec les données du hub.
"use strict";
var VIGIE_GABARITS = {
 "icones": {
  "accueil.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M3 11.5 12 4l9 7.5\"/><path d=\"M5.5 10v9.5h13V10\"/><path d=\"M10 19.5v-5h4v5\"/></svg>",
  "bases.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M12 21V11\"/><circle cx=\"12\" cy=\"9\" r=\"2\"/><path d=\"M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13\"/><path d=\"M8 21h8\"/></svg>",
  "rovers.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"8.500\" r=\"3.500\"/><path d=\"M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500\"/></svg>",
  "alertes.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z\"/><path d=\"M10 21h4\"/></svg>",
  "statistiques.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M3 12h4l2.5-7 5 14 2.5-7h4\"/></svg>",
  "caster.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M12 20V12\"/><path d=\"M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0\"/></svg>",
  "serveur.html": "<svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"6\" y=\"6\" width=\"12\" height=\"12\" rx=\"2\"/><path d=\"M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5\"/></svg>"
 },
 "fr": {
  "pastille": "<span style=\"position:absolute;top:-4px;right:-4px;min-width:20px;height:20px;padding:0 5px;border-radius:10px;background:var(--warn);color:var(--onacc);font:600 12px 'IBM Plex Mono',ui-monospace,monospace;display:flex;align-items:center;justify-content:center\">{{N}}</span>",
  "entete": "<header class=\"top\"><div class=\"wrap\"><div class=\"bar\">\n<svg role=\"img\" aria-label=\"RTKC\" width=\"38\" height=\"38\" viewBox=\"0 0 36 36\" style=\"flex:none\"><rect width=\"36\" height=\"36\" rx=\"10\" style=\"fill:var(--ink)\"/><circle cx=\"18\" cy=\"21\" r=\"3\" style=\"fill:var(--bg)\"/><path d=\"M11 21a7 7 0 0 1 14 0M6.500 21a11.500 11.500 0 0 1 23 0\" fill=\"none\" stroke-width=\"2.400\" stroke-linecap=\"round\" style=\"stroke:var(--bg)\"/></svg>\n<div style=\"flex:1 1 0;min-width:0\"><div style=\"font-size:11px;font-weight:600;letter-spacing:.14em;text-transform:uppercase;color:var(--mut)\">{{NOM}}</div>\n<div style=\"display:flex;align-items:center;gap:4px 10px;flex-wrap:wrap\"><span class=\"nm\" style=\"font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-weight:600;letter-spacing:-.01em;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;max-width:100%\">{{RESEAU}}</span>\n<span class=\"code\" style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:12px;padding:2px 8px;border-radius:6px;border:1px solid var(--line);color:var(--ink2)\">{{BASES}}</span></div></div>\n<div class=\"clock\" style=\"align-items:center;gap:8px;font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:13px;color:var(--ink2)\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--mut)\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"M12 7v5l3.500 2\"/></svg>{{HEURE}}</div>\n<div style=\"display:flex;gap:8px;flex:none\">\n<button type=\"button\" class=\"dispb\" aria-expanded=\"false\" aria-controls=\"affichage\" data-act=\"menu\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"3\" y=\"4\" width=\"18\" height=\"12\" rx=\"2\"/><path d=\"M8 20h8M12 16v4\"/><path d=\"M9.500 10h5\"/></svg><span class=\"lg\">Affichage</span></button>\n<button type=\"button\" aria-label=\"{{ALERTES_ARIA}}\" style=\"position:relative;width:44px;height:44px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);display:flex;align-items:center;justify-content:center;cursor:pointer\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z\"/><path d=\"M10 21h4\"/></svg>{{PASTILLE}}</button>\n<button type=\"button\" aria-label=\"{{COMPTE_ARIA}}\" style=\"width:44px;height:44px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);display:flex;align-items:center;justify-content:center;cursor:pointer\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"8.500\" r=\"3.500\"/><path d=\"M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500\"/></svg></button>\n</div></div>\n",
  "menu": "<div data-menu hidden>\n<div id=\"affichage\" class=\"menu\" role=\"dialog\" aria-label=\"Affichage\">\n<div style=\"display:flex;align-items:center;justify-content:space-between;gap:12px\"><span style=\"font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-size:17px;font-weight:600\">Affichage</span>\n<button type=\"button\" class=\"x\" aria-label=\"Fermer\" data-act=\"menu\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M6 6l12 12M18 6 6 18\"/></svg></button></div>\n<div class=\"mrow\"><span class=\"ml\">Langue</span><div class=\"seg\" role=\"group\" aria-label=\"Langue\">\n<button type=\"button\" aria-pressed=\"false\" data-p=\"fr\" data-act=\"fr\">Français</button><button type=\"button\" aria-pressed=\"false\" data-p=\"en\" data-act=\"en\">English</button></div></div>\n<div class=\"mrow\"><span class=\"ml\">Thème</span><div class=\"seg\" role=\"group\" aria-label=\"Thème\">\n<button type=\"button\" aria-pressed=\"false\" data-p=\"dark\" data-act=\"dark\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M20 14.500A8 8 0 1 1 9.500 4a6.500 6.500 0 0 0 10.500 10.500z\"/></svg>Sombre</button><button type=\"button\" aria-pressed=\"false\" data-p=\"light\" data-act=\"light\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"4\"/><path d=\"M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400\"/></svg>Clair</button></div></div>\n<button type=\"button\" class=\"tg\" aria-pressed=\"false\" data-p=\"cb\" data-act=\"cb\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z\"/><circle cx=\"12\" cy=\"12\" r=\"3\"/></svg><span style=\"flex:1;text-align:left\">Couleurs pour daltoniens<small>bleu, jaune et vermillon, avec des motifs</small></span><span class=\"k\" aria-hidden=\"true\"></span></button>\n<button type=\"button\" class=\"tg\" aria-pressed=\"false\" data-p=\"still\" data-act=\"still\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"M10 9v6M14 9v6\"/></svg><span style=\"flex:1;text-align:left\">Arrêter les animations<small>aussi arrêtées si l'appareil le demande</small></span><span class=\"k\" aria-hidden=\"true\"></span></button>\n<p style=\"margin:0;font-size:12px;color:var(--mut)\">Ces choix sont gardés sur cet appareil.</p>\n</div></div></div></header>",
  "onglets_aria": "Rubriques",
  "onglets": [
   [
    "accueil.html",
    "Accueil"
   ],
   [
    "bases.html",
    "Bases"
   ],
   [
    "rovers.html",
    "Rovers"
   ],
   [
    "alertes.html",
    "Alertes"
   ],
   [
    "statistiques.html",
    "Statistiques"
   ],
   [
    "caster.html",
    "Réseau"
   ],
   [
    "serveur.html",
    "Système"
   ]
  ],
  "sous": {
   "accueil.html": {
    "aria": "Sous-rubriques : Accueil",
    "liens": [
     [
      "accueil.html",
      "Vue d'ensemble"
     ]
    ]
   },
   "bases.html": {
    "aria": "Sous-rubriques : Bases",
    "liens": [
     [
      "bases.html",
      "Liste et carte"
     ],
     [
      "signal.html",
      "Signal des bases"
     ],
     [
      "bases-moderation.html",
      "Modération"
     ],
     [
      "appairages.html",
      "Appairages"
     ],
     [
      "banc.html",
      "Banc"
     ],
     [
      "decipede.html",
      "Decipede"
     ]
    ]
   },
   "rovers.html": {
    "aria": "Sous-rubriques : Rovers",
    "liens": [
     [
      "rovers.html",
      "Connectés"
     ],
     [
      "rovers-carte.html",
      "Carte"
     ],
     [
      "rovers-moderation.html",
      "Modération"
     ],
     [
      "appareils.html",
      "Appareils et applications"
     ]
    ]
   },
   "alertes.html": {
    "aria": "Sous-rubriques : Alertes",
    "liens": [
     [
      "alertes.html",
      "Alertes"
     ],
     [
      "rapports.html",
      "Rapports"
     ],
     [
      "agents.html",
      "Agents IA"
     ]
    ]
   },
   "statistiques.html": {
    "aria": "Sous-rubriques : Statistiques",
    "liens": [
     [
      "statistiques.html",
      "Statistiques"
     ]
    ]
   },
   "caster.html": {
    "aria": "Sous-rubriques : Réseau",
    "liens": [
     [
      "caster.html",
      "Caster"
     ],
     [
      "flux.html",
      "Flux de corrections"
     ],
     [
      "sessions.html",
      "Sessions"
     ],
     [
      "transformations.html",
      "Transformations"
     ],
     [
      "vbs.html",
      "VBS"
     ],
     [
      "ssr.html",
      "Calculs GNSS"
     ]
    ]
   },
   "serveur.html": {
    "aria": "Sous-rubriques : Système",
    "liens": [
     [
      "serveur.html",
      "Serveur"
     ],
     [
      "secours.html",
      "Secours"
     ],
     [
      "mises-a-jour.html",
      "Mises à jour"
     ],
     [
      "casters-publics.html",
      "Casters publics"
     ],
     [
      "ressources.html",
      "Ressources"
     ],
     [
      "disques.html",
      "Déplacement SSD"
     ],
     [
      "textes-legaux.html",
      "Textes légaux"
     ],
     [
      "comptes.html",
      "Comptes et droits"
     ],
     [
      "systeme-donnees.html",
      "Données"
     ]
    ]
   }
  },
  "sous_debut": "<div class=\"wrap subrow\"><nav class=\"subs\" aria-label=\"",
  "sous_style": " style=\"flex:1 1 auto;min-width:0\"",
  "sous_eteint": "<a href=\"{{HREF}}\"{{ON}} style=\"gap:7px;position:relative\"><svg aria-hidden=\"true\" width=\"14\" height=\"14\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"5\" y=\"10.500\" width=\"14\" height=\"10\" rx=\"2\"/><path d=\"M8 10.500V8a4 4 0 0 1 8 0v2.500\"/></svg><span>{{LIBELLE}}</span><span style=\"position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%)\">{{RAISON}}</span></a>",
  "injoignable": "<div class=\"offbar\" role=\"alert\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--err)\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z\"/><path d=\"m9 9 6 6M15 9l-6 6\"/></svg><p><strong>Le hub ne répond plus.</strong> Les valeurs à l’écran sont les dernières reçues, {{RECU}}. Rien de ce que vous tapez n’est enregistré pour le moment.</p><span role=\"status\" style=\"font-size:13px;color:var(--mut)\">{{ESSAI}}</span><button type=\"button\" style=\"display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px 'IBM Plex Sans',sans-serif;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--line)\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M20 12a8 8 0 1 1-2.600-5.900\"/><path d=\"M20 4v5h-5\"/></svg>Réessayer</button></div>",
  "essai": "Nouvel essai dans 5 secondes.",
  "perime": "<div class=\"stale\" role=\"group\" aria-label=\"Dernières valeurs reçues à {{HEURE_RECU}}, peut-être dépassées\">"
 },
 "en": {
  "pastille": "<span style=\"position:absolute;top:-4px;right:-4px;min-width:20px;height:20px;padding:0 5px;border-radius:10px;background:var(--warn);color:var(--onacc);font:600 12px 'IBM Plex Mono',ui-monospace,monospace;display:flex;align-items:center;justify-content:center\">{{N}}</span>",
  "entete": "<header class=\"top\"><div class=\"wrap\"><div class=\"bar\">\n<svg role=\"img\" aria-label=\"RTKC\" width=\"38\" height=\"38\" viewBox=\"0 0 36 36\" style=\"flex:none\"><rect width=\"36\" height=\"36\" rx=\"10\" style=\"fill:var(--ink)\"/><circle cx=\"18\" cy=\"21\" r=\"3\" style=\"fill:var(--bg)\"/><path d=\"M11 21a7 7 0 0 1 14 0M6.500 21a11.500 11.500 0 0 1 23 0\" fill=\"none\" stroke-width=\"2.400\" stroke-linecap=\"round\" style=\"stroke:var(--bg)\"/></svg>\n<div style=\"flex:1 1 0;min-width:0\"><div style=\"font-size:11px;font-weight:600;letter-spacing:.14em;text-transform:uppercase;color:var(--mut)\">{{NOM}}</div>\n<div style=\"display:flex;align-items:center;gap:4px 10px;flex-wrap:wrap\"><span class=\"nm\" style=\"font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-weight:600;letter-spacing:-.01em;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;max-width:100%\">{{RESEAU}}</span>\n<span class=\"code\" style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:12px;padding:2px 8px;border-radius:6px;border:1px solid var(--line);color:var(--ink2)\">{{BASES}}</span></div></div>\n<div class=\"clock\" style=\"align-items:center;gap:8px;font-family:'IBM Plex Mono',ui-monospace,monospace;font-size:13px;color:var(--ink2)\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--mut)\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"M12 7v5l3.500 2\"/></svg>{{HEURE}}</div>\n<div style=\"display:flex;gap:8px;flex:none\">\n<button type=\"button\" class=\"dispb\" aria-expanded=\"false\" aria-controls=\"affichage\" data-act=\"menu\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"3\" y=\"4\" width=\"18\" height=\"12\" rx=\"2\"/><path d=\"M8 20h8M12 16v4\"/><path d=\"M9.500 10h5\"/></svg><span class=\"lg\">Display</span></button>\n<button type=\"button\" aria-label=\"{{ALERTES_ARIA}}\" style=\"position:relative;width:44px;height:44px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);display:flex;align-items:center;justify-content:center;cursor:pointer\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z\"/><path d=\"M10 21h4\"/></svg>{{PASTILLE}}</button>\n<button type=\"button\" aria-label=\"{{COMPTE_ARIA}}\" style=\"width:44px;height:44px;border-radius:12px;background:var(--p2);border:1px solid var(--line);color:var(--ink);display:flex;align-items:center;justify-content:center;cursor:pointer\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"8.500\" r=\"3.500\"/><path d=\"M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500\"/></svg></button>\n</div></div>\n",
  "menu": "<div data-menu hidden>\n<div id=\"affichage\" class=\"menu\" role=\"dialog\" aria-label=\"Display\">\n<div style=\"display:flex;align-items:center;justify-content:space-between;gap:12px\"><span style=\"font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif;font-size:17px;font-weight:600\">Display</span>\n<button type=\"button\" class=\"x\" aria-label=\"Close\" data-act=\"menu\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M6 6l12 12M18 6 6 18\"/></svg></button></div>\n<div class=\"mrow\"><span class=\"ml\">Language</span><div class=\"seg\" role=\"group\" aria-label=\"Language\">\n<button type=\"button\" aria-pressed=\"false\" data-p=\"fr\" data-act=\"fr\">Français</button><button type=\"button\" aria-pressed=\"false\" data-p=\"en\" data-act=\"en\">English</button></div></div>\n<div class=\"mrow\"><span class=\"ml\">Theme</span><div class=\"seg\" role=\"group\" aria-label=\"Theme\">\n<button type=\"button\" aria-pressed=\"false\" data-p=\"dark\" data-act=\"dark\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M20 14.500A8 8 0 1 1 9.500 4a6.500 6.500 0 0 0 10.500 10.500z\"/></svg>Dark</button><button type=\"button\" aria-pressed=\"false\" data-p=\"light\" data-act=\"light\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"4\"/><path d=\"M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400\"/></svg>Light</button></div></div>\n<button type=\"button\" class=\"tg\" aria-pressed=\"false\" data-p=\"cb\" data-act=\"cb\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z\"/><circle cx=\"12\" cy=\"12\" r=\"3\"/></svg><span style=\"flex:1;text-align:left\">Colour-blind palette<small>blue, yellow and vermilion, with patterns</small></span><span class=\"k\" aria-hidden=\"true\"></span></button>\n<button type=\"button\" class=\"tg\" aria-pressed=\"false\" data-p=\"still\" data-act=\"still\"><svg aria-hidden=\"true\" width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"M10 9v6M14 9v6\"/></svg><span style=\"flex:1;text-align:left\">Stop animations<small>also stopped when the device asks for it</small></span><span class=\"k\" aria-hidden=\"true\"></span></button>\n<p style=\"margin:0;font-size:12px;color:var(--mut)\">These choices are kept on this device.</p>\n</div></div></div></header>",
  "onglets_aria": "Sections",
  "onglets": [
   [
    "accueil.html",
    "Home"
   ],
   [
    "bases.html",
    "Bases"
   ],
   [
    "rovers.html",
    "Rovers"
   ],
   [
    "alertes.html",
    "Alerts"
   ],
   [
    "statistiques.html",
    "Statistics"
   ],
   [
    "caster.html",
    "Network"
   ],
   [
    "serveur.html",
    "System"
   ]
  ],
  "sous": {
   "accueil.html": {
    "aria": "Subsections: Home",
    "liens": [
     [
      "accueil.html",
      "Overview"
     ]
    ]
   },
   "bases.html": {
    "aria": "Subsections: Bases",
    "liens": [
     [
      "bases.html",
      "List and map"
     ],
     [
      "signal.html",
      "Base signal"
     ],
     [
      "bases-moderation.html",
      "Moderation"
     ],
     [
      "appairages.html",
      "Pairings"
     ],
     [
      "banc.html",
      "Bench"
     ],
     [
      "decipede.html",
      "Decipede"
     ]
    ]
   },
   "rovers.html": {
    "aria": "Subsections: Rovers",
    "liens": [
     [
      "rovers.html",
      "Connected"
     ],
     [
      "rovers-carte.html",
      "Map"
     ],
     [
      "rovers-moderation.html",
      "Moderation"
     ],
     [
      "appareils.html",
      "Devices and apps"
     ]
    ]
   },
   "alertes.html": {
    "aria": "Subsections: Alerts",
    "liens": [
     [
      "alertes.html",
      "Alerts"
     ],
     [
      "rapports.html",
      "Reports"
     ],
     [
      "agents.html",
      "AI agents"
     ]
    ]
   },
   "statistiques.html": {
    "aria": "Subsections: Statistics",
    "liens": [
     [
      "statistiques.html",
      "Statistics"
     ]
    ]
   },
   "caster.html": {
    "aria": "Subsections: Network",
    "liens": [
     [
      "caster.html",
      "Caster"
     ],
     [
      "flux.html",
      "Correction streams"
     ],
     [
      "sessions.html",
      "Sessions"
     ],
     [
      "transformations.html",
      "Transformations"
     ],
     [
      "vbs.html",
      "VBS"
     ],
     [
      "ssr.html",
      "GNSS processing"
     ]
    ]
   },
   "serveur.html": {
    "aria": "Subsections: System",
    "liens": [
     [
      "serveur.html",
      "Server"
     ],
     [
      "secours.html",
      "Standby"
     ],
     [
      "mises-a-jour.html",
      "Updates"
     ],
     [
      "casters-publics.html",
      "Public casters"
     ],
     [
      "ressources.html",
      "Resources"
     ],
     [
      "disques.html",
      "SSD relocation"
     ],
     [
      "textes-legaux.html",
      "Legal texts"
     ],
     [
      "comptes.html",
      "Accounts and rights"
     ],
     [
      "systeme-donnees.html",
      "Data"
     ]
    ]
   }
  },
  "sous_debut": "<div class=\"wrap subrow\"><nav class=\"subs\" aria-label=\"",
  "sous_style": " style=\"flex:1 1 auto;min-width:0\"",
  "sous_eteint": "<a href=\"{{HREF}}\"{{ON}} style=\"gap:7px;position:relative\"><svg aria-hidden=\"true\" width=\"14\" height=\"14\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"5\" y=\"10.500\" width=\"14\" height=\"10\" rx=\"2\"/><path d=\"M8 10.500V8a4 4 0 0 1 8 0v2.500\"/></svg><span>{{LIBELLE}}</span><span style=\"position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%)\">{{RAISON}}</span></a>",
  "injoignable": "<div class=\"offbar\" role=\"alert\"><svg aria-hidden=\"true\" width=\"20\" height=\"20\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--err)\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z\"/><path d=\"m9 9 6 6M15 9l-6 6\"/></svg><p><strong>The hub is no longer answering.</strong> The values on screen are the last ones received, {{RECU}}. Nothing you type is saved for now.</p><span role=\"status\" style=\"font-size:13px;color:var(--mut)\">{{ESSAI}}</span><button type=\"button\" style=\"display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px 'IBM Plex Sans',sans-serif;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--line)\"><svg aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\"><path d=\"M20 12a8 8 0 1 1-2.600-5.900\"/><path d=\"M20 4v5h-5\"/></svg>Try again</button></div>",
  "essai": "Retrying in 5 seconds.",
  "perime": "<div class=\"stale\" role=\"group\" aria-label=\"Last values received at {{HEURE_RECU}}, possibly out of date\">"
 }
};
