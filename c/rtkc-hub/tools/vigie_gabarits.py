#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Gabarits communs des pages Vigie du hub, tirés des maquettes : vigie/gabarits.js.

Usage : python3 -I tools/vigie_gabarits.py DOSSIER_DES_MAQUETTES_DU_HUB > vigie/gabarits.js

Le dossier est docs/maquettes/hub de la branche travail/maquettes-complements (commit 57dbcff4f).
On en tire le balisage exact, en français et en anglais, de ce qui est commun à toutes les pages
du back-office : l'en-tête (barre, horloge, boutons), le panneau « Affichage », les onglets et leurs
icônes, les sous-onglets de chaque onglet, le sous-onglet d'une fonction éteinte et le bandeau
« le hub ne répond plus ». Les valeurs fictives de la maquette (nom du réseau, nombre de bases,
heure, alertes, compte) sont remplacées par des repères {{…}} que coquille.js remplit avec les
données du hub. Le script échoue si la maquette n'a pas la forme attendue : rien n'est deviné.
"""
import json
import re
import sys
from pathlib import Path


def bloc(texte, langue):
    i = texte.find(f'<div data-lang="{langue}"')
    if i < 0:
        sys.exit(f'bloc {langue} introuvable')
    j = texte.find('<div data-lang="en"', i + 1) if langue == 'fr' else len(texte)
    return texte[i:j]


def un(motif, texte, quoi, drapeaux=re.S):
    m = re.findall(motif, texte, drapeaux)
    if len(m) != 1:
        sys.exit(f'{quoi} : {len(m)} correspondance(s) au lieu d\'une')
    return m[0]


def remplacer(texte, ancien, nouveau, quoi):
    if texte.count(ancien) != 1:
        sys.exit(f'{quoi} : « {ancien} » trouvé {texte.count(ancien)} fois')
    return texte.replace(ancien, nouveau)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    d = Path(sys.argv[1])
    lire = lambda n: (d / n).read_text(encoding='utf-8')
    sortie = {'fr': {}, 'en': {}}
    icones = {}
    acc = lire('accueil.html')
    fictif = {
        'fr': {'reseau': 'Réseau Bocage', 'heure': 'dim. 6 déc. 2026 · 10:29', 'alertes': 'Alertes : 3 en cours',
               'compte': 'Compte : Camille (administratrice)'},
        'en': {'reseau': 'Bocage network', 'heure': 'Sun 6 Dec 2026 · 10:29', 'alertes': 'Alerts: 3 active',
               'compte': 'Account: Camille (administrator)'},
    }
    for lg in ('fr', 'en'):
        b = bloc(acc, lg)
        f = fictif[lg]
        entete = un(r'(<header class="top">.*?)<nav class="tabs"', b, 'en-tête')
        entete = remplacer(entete, '>RTKC Hub</div>', '>{{NOM}}</div>', 'nom du hub')
        entete = remplacer(entete, '>' + f['reseau'] + '</span>', '>{{RESEAU}}</span>', 'nom du réseau')
        entete = remplacer(entete, '>148 bases</span>', '>{{BASES}}</span>', 'nombre de bases')
        entete = remplacer(entete, f['heure'] + '</div>', '{{HEURE}}</div>', 'horloge')
        entete = remplacer(entete, 'aria-label="' + f['alertes'] + '"', 'aria-label="{{ALERTES_ARIA}}"', 'alertes')
        pastille = un(r'(<span style="position:absolute;top:-4px[^"]*">3</span>)', entete, 'pastille des alertes')
        entete = remplacer(entete, pastille, '{{PASTILLE}}', 'pastille')
        sortie[lg]['pastille'] = pastille.replace('>3</span>', '>{{N}}</span>')
        entete = remplacer(entete, 'aria-label="' + f['compte'] + '"', 'aria-label="{{COMPTE_ARIA}}"', 'compte')
        sortie[lg]['entete'] = entete
        sortie[lg]['menu'] = un(r'(<div data-menu hidden>.*?</header>)', b, 'panneau Affichage')
        nav = un(r'(<nav class="tabs" aria-label="[^"]*">.*?</nav>)', b, 'onglets')
        sortie[lg]['onglets_aria'] = un(r'<nav class="tabs" aria-label="([^"]*)">', nav, 'nom des onglets')
        onglets = re.findall(r'<a href="([^"]+)" class="(?:on)?"(?: aria-current="page")?>(<svg.*?</svg>)<span>([^<]+)</span></a>', nav, re.S)
        if len(onglets) != 7:
            sys.exit(f'onglets : {len(onglets)} au lieu de 7')
        sortie[lg]['onglets'] = [[h, l] for h, _, l in onglets]
        for h, s, _ in onglets:
            icones.setdefault(h, s)
            if icones[h] != s:
                sys.exit(f'icône de {h} différente selon la langue')
    # Sous-onglets de chaque onglet : lus dans une page de chaque onglet (celle de l'onglet).
    for lg in ('fr', 'en'):
        sous = {}
        for page in ('accueil.html', 'bases.html', 'rovers.html', 'alertes.html', 'statistiques.html', 'caster.html', 'serveur.html'):
            b = bloc(lire(page), lg)
            aria = un(r'<nav class="subs" aria-label="([^"]*)"', b, page + ' : sous-onglets')
            liens = re.findall(r'<a href="([^"]+)" class="(?:on)?"(?: aria-current="page")?>([^<]+)</a>', un(r'<nav class="subs"[^>]*>(.*?)</nav>', b, page), re.S)
            sous[page] = {'aria': aria, 'liens': [[h, l] for h, l in liens]}
        sortie[lg]['sous'] = sous
        sortie[lg]['sous_debut'] = un(r'(<div class="wrap subrow"><nav class="subs" aria-label=")', bloc(acc, lg), 'début des sous-onglets')
        sortie[lg]['sous_style'] = un(r'<nav class="subs" aria-label="[^"]*"( style="[^"]*")>', bloc(acc, lg), 'style des sous-onglets')
        # Sous-onglet d'une fonction éteinte (fonction-eteinte.html, VBS).
        fe = bloc(lire('fonction-eteinte.html'), lg)
        eteint = un(r'(<a href="vbs.html" class="on" aria-current="page" style="[^"]*">.*?</a>)', fe, 'sous-onglet éteint')
        texte = un(r'<span style="position:absolute[^"]*">([^<]*)</span>', eteint, 'texte caché du sous-onglet éteint')
        eteint = eteint.replace('href="vbs.html"', 'href="{{HREF}}"').replace(' class="on" aria-current="page"', '{{ON}}')
        eteint = remplacer(eteint, '<span>VBS</span>', '<span>{{LIBELLE}}</span>', 'libellé éteint')
        eteint = remplacer(eteint, '>' + texte + '</span>', '>{{RAISON}}</span>', 'raison éteinte')
        sortie[lg]['sous_eteint'] = eteint
        # Bandeau « le hub ne répond plus » (accueil-injoignable.html).
        inj = bloc(lire('accueil-injoignable.html'), lg)
        barre = un(r'(<div class="offbar" role="alert">.*?</button></div>)', inj, 'bandeau injoignable')
        recu = {'fr': ('à 10:27 (il y a 2 min)', 'Nouvel essai dans 5 secondes.'),
                'en': ('at 10:27 (2 min ago)', 'Retrying in 5 seconds.')}[lg]
        barre = remplacer(barre, recu[0], '{{RECU}}', 'heure des dernières valeurs')
        barre = remplacer(barre, recu[1], '{{ESSAI}}', 'nouvel essai')
        sortie[lg]['injoignable'] = barre
        sortie[lg]['essai'] = recu[1]
        perime = un(r'(<div class="stale" role="group" aria-label="[^"]*">)', inj, 'zone périmée')
        sortie[lg]['perime'] = remplacer(perime, '10:27', '{{HEURE_RECU}}', 'heure de la zone périmée')
    print('// SPDX-License-Identifier: AGPL-3.0-or-later')
    print('// Fichier produit par tools/vigie_gabarits.py à partir des maquettes du hub (commit')
    print('// 57dbcff4f) : ne pas modifier à la main. Balisage exact des')
    print('// maquettes ; les repères {{…}} sont remplis par coquille.js avec les données du hub.')
    print('"use strict";')
    print('var VIGIE_GABARITS = ' + json.dumps({'icones': icones, 'fr': sortie['fr'], 'en': sortie['en']},
                                              ensure_ascii=False, indent=1) + ';')


if __name__ == '__main__':
    main()
