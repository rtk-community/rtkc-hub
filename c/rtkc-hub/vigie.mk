# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Interface Vigie du hub C (décision du propriétaire du 15/12/2026 : l'interface est celle des
# programmes C23). Les fichiers servis au navigateur (feuille de style, scripts, polices) sont
# intégrés au programme à la construction par c_port/vigie/embarquer.c (C23, sans #embed) : rien
# n'est lu sur le disque à l'exécution, rien ne vient de crates/. Liste fermée ci-dessous (le contenu
# du dossier vigie/ à la construction).
# Inclus par le Makefile juste après la définition de B.

.DEFAULT_GOAL := all

comma := ,
VIGIE_COMMUN = ../../c_port/vigie
CPPFLAGS += -I$(VIGIE_COMMUN)

VIGIE_POLICES = BricolageGrotesque-variable.ttf IBMPlexSans-variable.ttf IBMPlexMono-Regular.ttf \
                IBMPlexMono-Medium.ttf IBMPlexMono-SemiBold.ttf
VIGIE_LICENCES = OFL-BricolageGrotesque.txt OFL-IBMPlex.txt
# Fichiers de l'interface : tout ce qui est dans vigie/ (pages .html, scripts .js, feuilles .css),
# plus la liste des pages faites (pages.js, écrite ici) et les polices. Liste fermée à la
# construction : rien d'autre n'est servi. nom servi sous /vigie/ : type : fichier
VIGIE_HTML := $(sort $(notdir $(wildcard vigie/*.html)))
VIGIE_JS := $(sort $(notdir $(wildcard vigie/*.js)))
VIGIE_CSS := $(sort $(notdir $(wildcard vigie/*.css)))
ifneq ($(filter pages.js,$(VIGIE_JS)),)
$(error vigie/pages.js est écrit à la construction : ce nom est réservé)
endif
VIGIE_FICHIERS = $(foreach f,$(VIGIE_HTML),'$(f):text/html; charset=utf-8:vigie/$(f)') \
                 $(foreach f,$(VIGIE_JS),'$(f):text/javascript; charset=utf-8:vigie/$(f)') \
                 $(foreach f,$(VIGIE_CSS),'$(f):text/css; charset=utf-8:vigie/$(f)') \
                 'pages.js:text/javascript; charset=utf-8:$(B)/gen/vigie/pages.js' \
                 $(foreach f,$(VIGIE_POLICES),'polices/$(f):font/ttf:$(VIGIE_COMMUN)/polices/$(f)') \
                 $(foreach f,$(VIGIE_LICENCES),'polices/$(f):text/plain; charset=utf-8:$(VIGIE_COMMUN)/polices/$(f)')
VIGIE_DEPS = $(addprefix vigie/,$(VIGIE_HTML) $(VIGIE_JS) $(VIGIE_CSS)) vigie $(B)/gen/vigie/pages.js \
             $(addprefix $(VIGIE_COMMUN)/polices/,$(VIGIE_POLICES) $(VIGIE_LICENCES)) $(VIGIE_COMMUN)/vigie_fichiers.h

# Pages faites, pour les liens de la coquille (coquille.js) : une page pas encore faite ouvre
# l'ancienne interface. Récrit quand une page est ajoutée ou retirée (date du dossier vigie/).
# Toutes les pages Réseau chargent pages.js après gabarits.js. Embarquer les
# ajouts ici préserve les gabarits et le HTML des pages existantes.
$(B)/gen/vigie/pages.js: vigie vigie.mk vigie/menus-ajoutes.js
	@mkdir -p $(B)/gen/vigie
	printf '%s\n' '// SPDX-License-Identifier: AGPL-3.0-or-later' '// Écrit par vigie.mk : pages Vigie intégrées au programme.' \
	  'var VIGIE_PAGES = [$(subst $(eval) ,$(comma),$(foreach f,$(VIGIE_HTML),"$(f)"))];' > $@.tmp
	cat vigie/menus-ajoutes.js >> $@.tmp
	mv $@.tmp $@

# Outil de construction (compilé avec les mêmes exigences que le hub).
$(B)/embarquer: $(VIGIE_COMMUN)/embarquer.c | $(B)
	$(CC) $(WARN) $(HARDEN) -O2 $< -o $@

# Table produite : écrite à côté puis renommée, jamais laissée à moitié.
$(B)/gen/vigie_fichiers.c: $(B)/embarquer $(VIGIE_DEPS) vigie.mk
	@mkdir -p $(B)/gen
	$(B)/embarquer mh_vigie $(VIGIE_FICHIERS) > $@.tmp
	mv $@.tmp $@

$(B)/gen/vigie_fichiers.o: $(B)/gen/vigie_fichiers.c src/vigie.h
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) -include src/vigie.h -c $< -o $@

# Route et table : liées au seul serveur (mh-backoffice et sa version aux assainisseurs) ; vigie_entetes.c
# est lié à tout le hub (HUB_SRC, Makefile), la compression des réponses de l'API s'en sert aussi.
VIGIE_UI_SRC = src/routes_vigie.c $(B)/gen/vigie_fichiers.c
VIGIE_UI_OBJ = $(B)/routes_vigie.o $(B)/gen/vigie_fichiers.o

# En-têtes de cache et de compression (vigie_entetes.c, venus du client) : essai et fuzz.
$(B)/test-vigie-entetes-san: tests/test_vigie_entetes.c src/vigie_entetes.c src/vigie_entetes.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_vigie_entetes.c src/vigie_entetes.c -o $@
$(B)/test-vigie-entetes-vg: tests/test_vigie_entetes.c src/vigie_entetes.c src/vigie_entetes.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_vigie_entetes.c src/vigie_entetes.c -o $@
$(B)/fuzz_vigie_entetes: fuzz/fuzz_vigie_entetes.c src/vigie_entetes.c src/vigie_entetes.h | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/vigie_entetes.c -o $@
.PHONY: vigie-entetes-check vigie-entetes-valgrind
vigie-entetes-check: $(B)/test-vigie-entetes-san
	$(B)/test-vigie-entetes-san
vigie-entetes-valgrind: $(B)/test-vigie-entetes-vg
	valgrind -q --error-exitcode=9 --leak-check=full $(B)/test-vigie-entetes-vg
check: vigie-entetes-check
valgrind: vigie-entetes-valgrind
# De bout en bout : ETag, 304, gzip, Vary, HEAD sur le vrai serveur (base jetable, 127.0.0.1).
.PHONY: essai-vigie-cache
essai-vigie-cache: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vigie_cache.py --c $(B)/mh-backoffice-san
check: essai-vigie-cache

# Essai : chaque fichier servi est le fichier source, octet pour octet, et rien d'autre n'est servi.
$(B)/test-vigie-fichiers-san: tests/test_vigie_fichiers.c $(B)/gen/vigie_fichiers.c src/vigie.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -include src/vigie.h tests/test_vigie_fichiers.c $(B)/gen/vigie_fichiers.c -o $@
$(B)/test-vigie-fichiers-vg: tests/test_vigie_fichiers.c $(B)/gen/vigie_fichiers.c src/vigie.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) -include src/vigie.h tests/test_vigie_fichiers.c $(B)/gen/vigie_fichiers.c -o $@

.PHONY: vigie-ui-check
vigie-ui-check: $(B)/test-vigie-fichiers-san
	cd $(CURDIR) && $(B)/test-vigie-fichiers-san
.PHONY: vigie-ui-valgrind
vigie-ui-valgrind: $(B)/test-vigie-fichiers-vg
	valgrind -q --error-exitcode=9 --leak-check=full $(B)/test-vigie-fichiers-vg
check: vigie-ui-check
valgrind: vigie-ui-valgrind

# De bout en bout : le vrai serveur (assainisseurs) sur une base jetable, sur 127.0.0.1.
.PHONY: essai-vigie-ui
# L'audit du groupe Réseau (dans essai_vigie_ui.py) lance aussi mh-poller-san et faux-caster : construits
# ici, pour qu'un dossier de travail neuf n'ait rien à construire avant (VIGIE_AUDIT_BINS).
VIGIE_AUDIT_BINS = $(B)/mh-poller-san $(B)/faux-caster
essai-vigie-ui: $(B)/mh-backoffice-san $(VIGIE_AUDIT_BINS)
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vigie_ui.py --c $(B)/mh-backoffice-san
check: essai-vigie-ui

# Comparaison des pages Vigie à leurs maquettes (protocole gelé), version 2 par défaut (design mesuré,
# écarts de données listés dans le champ « ecarts » des jeux, partie ajoutée après <!-- vigie:ajouts -->) :
# MAQUETTES = dossier des maquettes du hub (docs/maquettes/hub de la branche travail/maquettes-complements,
# hors de main pour le moment). « essai-vigie-maquettes-v2 » : même chose (ancien nom).
.PHONY: essai-vigie-maquettes essai-vigie-maquettes-v2
essai-vigie-maquettes essai-vigie-maquettes-v2: $(B)/mh-backoffice-san $(VIGIE_AUDIT_BINS)
	@test -n "$(MAQUETTES)" || { echo "MAQUETTES=dossier des maquettes du hub" >&2; exit 2; }
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vigie_ui.py --c $(B)/mh-backoffice-san --maquettes $(MAQUETTES)

# Version 1 du protocole (HTML identique, 0,1 % de pixels au plus) : même paramètre MAQUETTES.
.PHONY: essai-vigie-maquettes-v1
essai-vigie-maquettes-v1: $(B)/mh-backoffice-san $(VIGIE_AUDIT_BINS)
	@test -n "$(MAQUETTES)" || { echo "MAQUETTES=dossier des maquettes du hub" >&2; exit 2; }
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vigie_ui.py --c $(B)/mh-backoffice-san --maquettes $(MAQUETTES) --v1

# Essais de l'outil de comparaison lui-même (petites pages fabriquées, fichiers locaux, Chromium).
.PHONY: vigie-comparer-check
vigie-comparer-check:
	node ../../scripts/test-vigie-comparer.cjs
check: vigie-comparer-check

# Essai de la coquille sans hub (Vigie.occupe() : panneau « Affichage », dialogues, saisie), Chromium.
.PHONY: vigie-coquille-check
vigie-coquille-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-coquille.cjs vigie $(B)/gen/vigie
check: vigie-coquille-check

.PHONY: vigie-chargement-check
vigie-chargement-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ergonomie-chargement.cjs vigie $(B)/gen/vigie
check: vigie-chargement-check

.PHONY: vigie-fonctions-check
vigie-fonctions-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ergonomie-fonctions.cjs vigie $(B)/gen/vigie
check: vigie-fonctions-check

.PHONY: vigie-mobile-check
vigie-mobile-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ergonomie-mobile.cjs vigie $(B)/gen/vigie
check: vigie-mobile-check

.PHONY: vigie-commandes-check
vigie-commandes-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-commandes.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-comptes-onglets.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-appairages-onglets.cjs vigie $(B)/gen/vigie
check: vigie-commandes-check

.PHONY: vigie-rapport-critere-check
vigie-rapport-critere-check:
	node ../../scripts/test-vigie-rapport-critere.cjs
check: vigie-rapport-critere-check

.PHONY: vigie-complement-check
vigie-complement-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-complement.cjs vigie $(B)/gen/vigie
check: vigie-complement-check

.PHONY: vigie-reprise-check
vigie-reprise-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-boutons-reprise.cjs vigie $(B)/gen/vigie
check: vigie-reprise-check

.PHONY: vigie-statistiques-check
vigie-statistiques-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-statistiques-chargement.cjs vigie $(B)/gen/vigie
check: vigie-statistiques-check

.PHONY: vigie-trafic-check
vigie-trafic-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-statistiques-trafic.cjs vigie $(B)/gen/vigie
check: vigie-trafic-check

.PHONY: vigie-pics-check
vigie-pics-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-statistiques-pics.cjs vigie $(B)/gen/vigie
check: vigie-pics-check

.PHONY: vigie-courbes-check
vigie-courbes-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-accueil-courbes.cjs vigie $(B)/gen/vigie
check: vigie-courbes-check

.PHONY: vigie-cadence-check
vigie-cadence-check:
	node ../../scripts/test-vigie-cadence.cjs
check: vigie-cadence-check

# Donnée absente ou contradictoire (accueil, statistiques, rovers, signal) : jamais zéro ni vert.
.PHONY: vigie-affichages-check
vigie-affichages-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-affichages-vrais.cjs vigie $(B)/gen/vigie
check: vigie-affichages-check

.PHONY: vigie-etats-reseau-check
vigie-etats-reseau-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-etats-reseau.cjs vigie $(B)/gen/vigie
check: vigie-etats-reseau-check

.PHONY: vigie-details-systeme-check
vigie-details-systeme-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-details-systeme.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-progression.cjs vigie $(B)/gen/vigie
	node ../../scripts/test-vigie-sauvegarde.cjs vigie $(B)/gen/vigie
check: vigie-details-systeme-check

.PHONY: vigie-acquittements-check
vigie-acquittements-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-acquittements.cjs vigie $(B)/gen/vigie
check: vigie-acquittements-check

# Actions des pages Ginan, secours et sources SSR, refus simulés compris, dans Chromium.
.PHONY: vigie-actions-calculs-check
vigie-actions-calculs-check: $(B)/gen/vigie/pages.js
	set -e; for t in ginan secours ssr; do node ../../scripts/test-vigie-$$t-actions.cjs vigie $(B)/gen/vigie; done
check: vigie-actions-calculs-check

.PHONY: vigie-details-rovers-check
vigie-details-rovers-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-details-rovers.cjs vigie $(B)/gen/vigie
check: vigie-details-rovers-check

.PHONY: vigie-rapport-relecture-check
vigie-rapport-relecture-check:
	node ../../scripts/test-vigie-rapport-relecture.cjs
check: vigie-rapport-relecture-check

.PHONY: vigie-details-bases-check
vigie-details-bases-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-details-bases.cjs vigie $(B)/gen/vigie
check: vigie-details-bases-check

.PHONY: vigie-icones-check
vigie-icones-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-icones.cjs vigie $(B)/gen/vigie
check: vigie-icones-check

.PHONY: vigie-accueil-proprietaire-check
vigie-accueil-proprietaire-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-accueil-proprietaire.cjs vigie $(B)/gen/vigie
check: vigie-accueil-proprietaire-check

.PHONY: vigie-cartes-check
vigie-cartes-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-temps-cartes.cjs controle
check: vigie-cartes-check

.PHONY: vigie-carte-actualisations-check
vigie-carte-actualisations-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-carte-actualisations.cjs
check: vigie-carte-actualisations-check

# Page « Météo et ionosphère » contre un faux hub (127.0.0.1) : éteinte d'origine, un PUT par interrupteur,
# une phrase par état de la source, liste blanche des modules, essai sans champ libre, mention d'origine.
.PHONY: vigie-meteo-check
vigie-meteo-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-meteo.cjs vigie $(B)/gen/vigie
check: vigie-meteo-check

# Interrupteur d'ensemble de la même page : rien n'est envoyé avant « Allumer », les PUT attendus dans
# l'ordre et pas un de plus, jamais l'accord d'une base, arrêt au premier refus, « Réessayer ce qui reste ».
.PHONY: vigie-meteo-maitre-check
vigie-meteo-maitre-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-meteo-maitre.cjs vigie $(B)/gen/vigie
check: vigie-meteo-maitre-check

# Transformations : GLONASS et MSM7 se coupent l'un sans l'autre, un changement de nom rend les règles telles
# quelles, flux sans observation signalé. Réponses fabriquées, 127.0.0.1 seulement.
.PHONY: vigie-transformations-check
vigie-transformations-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-transformations.cjs vigie $(B)/gen/vigie
check: vigie-transformations-check

# Un seul endroit pour les réglages météo : Système › Données n'en a plus aucun, une ligne mène à la page.
.PHONY: vigie-donnees-meteo-check
vigie-donnees-meteo-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-donnees-meteo.cjs vigie $(B)/gen/vigie
check: vigie-donnees-meteo-check

# Panneau « Bases couvertes » : compteur, filtre, bases distantes, rappel aux propriétaires (jamais un accord) ;
# rien tant qu'Open-Meteo est éteint. Réponses fabriquées, 127.0.0.1 seulement.
.PHONY: vigie-meteo-bases-check
vigie-meteo-bases-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-meteo-bases.cjs vigie $(B)/gen/vigie
check: vigie-meteo-bases-check

# Ionosphère visible : médiane du réseau, base la plus agitée, Kp avec l'échelle de la NOAA, courbe de 24 h
# dans la fiche d'une base ; rien tant que c'est éteint. Réponses fabriquées, 127.0.0.1 seulement.
.PHONY: vigie-meteo-iono-check
vigie-meteo-iono-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-meteo-iono.cjs vigie $(B)/gen/vigie
check: vigie-meteo-iono-check

# Fiche d'une base et page Bases : accord du propriétaire pour la météo, valeurs et courbes du modèle (équipe
# seulement, rien si la source est éteinte, une lecture par heure au plus). Réponses fabriquées, 127.0.0.1 seulement.
.PHONY: vigie-base-meteo-check
vigie-base-meteo-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-base-meteo.cjs --faux vigie $(B)/gen/vigie
check: vigie-base-meteo-check

# Fiche d'une base : comparaison avec une station EPN (éteinte d'origine), avec tous les rôles. Réponses
# fabriquées, 127.0.0.1 seulement.
.PHONY: vigie-base-epn-check
vigie-base-epn-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-base-epn.cjs --faux vigie $(B)/gen/vigie
	node ../../scripts/test-hub-vigie-enregistrement.cjs --faux vigie $(B)/gen/vigie
check: vigie-base-epn-check

.PHONY: vigie-base-enregistrement-check
vigie-base-enregistrement-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-base-enregistrement.cjs vigie $(B)/gen/vigie

check: vigie-base-enregistrement-check

.PHONY: vigie-interrupteurs-check
vigie-interrupteurs-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ergonomie-interrupteurs.cjs vigie $(B)/gen/vigie
check: vigie-interrupteurs-check

# Fiche d'une base : en-tête et onglets dès la première vague de lectures, fiche complète en deux vagues,
# blocs remplis à l'arrivée de leur lecture, lectures limitées à l'onglet affiché, hub muet pendant une
# lecture tardive. Lectures retenues puis rendues sur commande : l'ordre est jugé, jamais un temps écoulé
# (seule mesure : le calcul des scripts à l'ouverture, en temps processeur de la page).
.PHONY: vigie-base-chargement-check
vigie-base-chargement-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-base-chargement.cjs vigie $(B)/gen/vigie
check: vigie-base-chargement-check

# Page Ressources : titre et panneaux sans attendre la lecture des ressources (délais simulés).
.PHONY: vigie-ressources-chargement-check
vigie-ressources-chargement-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-ressources-chargement.cjs vigie $(B)/gen/vigie
check: vigie-ressources-chargement-check

# Accueil : fiche d'une base en deux clics au plus (base sans position, groupe d'une base, pastille de
# bases proches), repère d'un groupe au centre de ses bases, noms de base cliquables.
.PHONY: vigie-accueil-fiche-check
vigie-accueil-fiche-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-accueil-carte-fiche.cjs vigie $(B)/gen/vigie
check: vigie-accueil-fiche-check

# Onglets de la fiche lisibles (quatre palettes, 44 px), texte courant en Verdana, rien ne dépasse à 360 px.
.PHONY: vigie-onglets-police-check
vigie-onglets-police-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-onglets-police.cjs vigie $(B)/gen/vigie
check: vigie-onglets-police-check

# Relectures en vol en même temps (coquille.js, charger()) : une relecture partie avant un
# enregistrement et qui répond après la suivante est ignorée (réponses retenues puis libérées), Chromium.
.PHONY: vigie-relectures-check
vigie-relectures-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-coquille-relectures.cjs vigie $(B)/gen/vigie
check: vigie-relectures-check

# Licence et lien vers le code source : connexion et invitation (sans compte, sans JavaScript), bas de chaque
# page de la coquille, français et anglais, Chromium.
.PHONY: vigie-licence-check
vigie-licence-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-licence.cjs vigie $(B)/gen/vigie
check: vigie-licence-check

# Page « Bases › Liste et carte » et carte de l'Accueil avec un faux hub de 1 452 bases (Chromium) :
# cadre d'un pays sans son outre-mer, zones Monde › continent › pays et retour, rendu partiel, relecture
# (rien de redessiné si rien n'a changé, onglet caché), lisibilité, zoom des cartes.
.PHONY: vigie-bases-carte-check
vigie-bases-carte-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-bases-carte.cjs vigie $(B)/gen/vigie
check: vigie-bases-carte-check

# Banc de vitesse du changement de page (docs/hub-c/vigie-vitesse-criteres.md) : une mesure, pas un
# essai (hors de check). Base jetable remplie par tools/base_vigie_vitesse.sql, hub optimisé, Chromium
# ralenti 4 ×. Résultat brut dans $(BANC_VITESSE_SORTIE).
BANC_VITESSE_SORTIE ?= $(B)/banc-vigie-vitesse.json
.PHONY: banc-vigie-vitesse
banc-vigie-vitesse: $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/banc_vigie_vitesse.py --c $(B)/mh-backoffice --sortie $(BANC_VITESSE_SORTIE)

# Garde-fou de la vitesse des pages (sans seuil de temps) : requêtes et octets reçus de
# chaque page au plus ceux de tests/vigie-vitesse/plafonds.json, JSON de l'API compressé, réponse
# courte de bases-compact sous le seuil ; même jeu de données que le banc, Chromium sans ralentissement.
.PHONY: essai-vigie-vitesse
essai-vigie-vitesse: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vigie_vitesse.py --c $(B)/mh-backoffice-san
check: essai-vigie-vitesse

# Captures d'écran du README (docs/captures/hub-*.png), refaites d'une commande : vrai hub en mode
# démonstration sur une base jetable, Chromium. À la main seulement (hors de check) ; seule sortie :
# le fond de carte OpenFreeMap.
.PHONY: captures-readme
captures-readme: $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/captures_readme.py --c $(B)/mh-backoffice

# Chaque page et chaque essai doit rester analysable, même si aucun scénario de ce poste ne l'ouvre.
.PHONY: vigie-syntaxe-check
vigie-syntaxe-check:
	@set -e; for page in vigie/*.js ../../scripts/*.cjs tests/*.cjs; do node --check "$$page"; done
check: vigie-syntaxe-check

# Répartition par type RTCM dans les relevés récents du réseau.
.PHONY: vigie-part-rtcm-check
vigie-part-rtcm-check:
	node ../../scripts/test-vigie-part-rtcm.cjs
check: vigie-part-rtcm-check

# Trajet des corrections, de la Station au lecteur du Hub.
.PHONY: vigie-continuite-check essai-vigie-continuite
check: vigie-continuite-check essai-vigie-continuite
vigie-continuite-check: $(B)/mh-interne-essai-san
	MH_INTERNE_ESSAI=$(abspath $(B)/mh-interne-essai-san) node --test ../../scripts/test-hub-vigie-continuite-station.cjs \
	  ../../scripts/test-hub-vigie-diagnostic-station.cjs ../../scripts/test-hub-vigie-reseau-temoins.cjs
	$(PYTHON) -I -B -m unittest discover -s ../../scripts/temoin_rtcm -p test_suivi.py
essai-vigie-continuite: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I -B tools/essai_continuite.py $<

.PHONY: vigie-base-pays-check
vigie-base-pays-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-hub-vigie-base-pays.cjs vigie $(B)/gen/vigie
check: vigie-base-pays-check
