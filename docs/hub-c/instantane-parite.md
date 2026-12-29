# Dernier instantané de parité du hub C avec le hub Rust

Sortie du Rust, étape 1 (sortie-du-rust.md). Avant que `crates/hub` quitte
le dépôt, ce document garde la preuve que le hub C égalait le hub Rust au moment de son départ :
les derniers résultats des comparaisons, avec leur source et leur date, et ce qui n'a pas pu être
rejoué. Il ne se met plus à jour une fois le Rust parti : les essais du C (`make check`,
`make valgrind`, `make fuzz`) prennent le relais.

Relevé du 16/12/2026, branche `travail/sans-rust-hub-1-autonome` (partie de `travail/vigie-hub`,
`2fcfb4953`).

## Résultats

| Comparaison | Résultat | Source, date, commit |
| --- | --- | --- |
| Routeur : routes du Rust dans la table C (`tools/routes_rust.py --verifier`) | 270 routes du routeur Rust, les 270 dans la table C, même ordre ; 138 routes propres au C, aucune dans le Rust ; 0 écart | rejoué ici le 16/12/2026 (`make routes-check`) |
| Requêtes SQL reprises du Rust (`make sql-rust-check`) | 587 requêtes identiques au caractère près | rejoué ici le 16/12/2026 ; CI `c23-preuves`, [exécution 49822615864](https://github.com/rtk-community/rtkc-hub/actions/runs/49822615864/job/153509076891) (`e2a7bf62`, 16/12/2026) |
| Gabarits des pages HTML (`make pages-check`) | identiques au Rust | idem |
| Outils du serveur MCP (`make mcp-tools-check`) | 18 outils : 16 tirés de `mcp.rs`, 2 corrigés en C (écart voulu : `propose`, `help`). Depuis le 27/12/2026 : 17 outils, `reports` retiré du C (écart voulu : sa route est refusée à un compte IA ; `RETIRES` de `tools/mcp_tools.py`) | idem ; retrait rejoué le 27/12/2026 (`make mcp-tools-check`) |
| Essais d'intégration du Rust rejoués contre les deux hubs (`make verif-integration`) | 33 essais rejoués, 501 contrôles par hub, 446 échanges comparés, **0 écart** Rust / C, 0 défaut de correspondance | CI `c23-preuves`, [exécution 49822615864](https://github.com/rtk-community/rtkc-hub/actions/runs/49822615864/job/153509076891), `e2a7bf62`, 16/12/2026 |
| Politique de sécurité de contenu, parité des pages (`make verif-csp`) | 726 vérifications, 0 échec (dont 180 dans Chromium) | même exécution |
| Banc complet, route par route (`make banc`, tous les scénarios) | 133 scénarios, 4 263 requêtes, **4 263 identiques, 0 écart** (un écart voulu déclaré : `regles.json`, table `alerts`) | CI `c23-preuves` planifiée, [exécution 49669294872](https://github.com/rtk-community/rtkc-hub/actions/runs/49669294872/job/152988789691), `main` `b32f36a7`, 15/12/2026. L'exécution planifiée suivante ([49818196305](https://github.com/rtk-community/rtkc-hub/actions/runs/49818196305), 16/12) n'a pas démarré : tâche en échec en 5 s, aucune étape lancée ; ce n'est pas un écart |
| Essais Rust du hub (`cargo test --all`) | 339 essais du paquet `rtkc-hub` : 324 réussis, 15 ignorés (essais d'intégration qui demandent une base : rejoués par `verif-integration`), 0 échec | CI `ci.yml`, tâche Rust, [exécution 49742488580](https://github.com/rtk-community/rtkc-hub/actions/runs/49742488580), `main` `fd1e5987`, 16/12/2026 |
| Hub C complet avec le vrai caster, à côté du hub Rust complet (`make verif-hub-complet`) | témoin Rust contre Rust 0 écart ; pile Rust contre pile C **0 écart**, 0 défaut | **local, 29/11/2026**. Sur la CI : une seule exécution de la tâche « Chaînes complètes » ([49135582167](https://github.com/rtk-community/rtkc-hub/actions/runs/49135582167), 13/12/2026), **en échec** ; **pas rejouée ici** (voir « Pas rejoué ») |
| Oracles de parité au bit près (`compare`, `compare-qc`, `compare-transform`, `compare-gnss`, `compare-tls`, `compare-frontal`, `compare-markdown`, `compare-mcp`, `compare-host`, `compare-ssr`, `compare-survey`, `compare-gnss-sim*`, `compare-sim-flotte`…) | 0 écart à leur entrée, chacun au nombre de cas noté à cette date | **locaux, à l'entrée de chaque lot** (le journal de suivi n'est pas dans ce dépôt) ; **pas rejoués ici** |

## Décision du 16/12/2026 et dernier passage de `verif-hub-complet`

**Décision du propriétaire du 16/12/2026, mot pour mot : « fige les résultats du Rust et
supprime-le ».** Avant de figer, `make verif-hub-complet` a été relancé une fois avec le Rust
présent (16/12/2026, `c57250c5d`, hub Rust construit à ce commit, sur 127.0.0.1) :

- pile Rust contre pile C : **25 écarts, 0 défaut** ;
- témoin pile Rust contre pile Rust : **4 écarts, 0 défaut**.

Détail et classement dans sortie-du-rust.md (« Étape 4, second essai ») :
17 écarts sont des ajouts propres au C décidés le 16/12 (horloge, version des images, transport des
disques dans `GET /api/v1/host` ; `caster:dernier_rechargement` dans `settings`) que la preuve ne
déclare pas ; 8 viennent d'une session du caster sans point de montage relevée d'un seul côté, que le
témoin Rust contre Rust montre aussi (défaut de la preuve). **Rien n'est figé** : on ne fige pas une
parité qui n'est pas verte. La ligne « Hub C complet » du tableau ci-dessus reste celle du 29/11.

## Troisième essai du 16/12/2026 : preuve verte, résultats figés

Après correction à leur cause des écarts ci-dessus (détail dans sortie-du-rust.md,
« Étape 4, troisième essai ») : témoin pile Rust contre pile Rust **0 écart** deux fois de suite,
puis `make verif-hub-complet` **0 écart, 0 défaut** (un seul passage, Rust à `c57250c5d`). Aux passages de gel, Rust
contre C : `verif-integration` 33 essais, 491 contrôles par hub, 399 échanges, 0 écart (sans IPv6
sur cette machine ; un essai de délais rejoué seul, la machine étant trop chargée) ;
`verif-csp` 726 vérifications, 0 échec ; `verif-hub-complet` 0 écart, 0 défaut.
Ces résultats sont **figés** dans `c/rtkc-hub/tests/reference-rust/` (un `LISEZ-MOI` par jeu :
commande, commit, date, sommes SHA-256) ; les preuves comparent désormais le C à ces fichiers.
La ligne « Hub C complet » du tableau du haut est donc remplacée par ce passage du 16/12.

## Pas rejoué ici, et pourquoi

- **Aucune construction du Rust sur cette machine** : il reste moins de 3 Go de disque, partagés
  avec d'autres chantiers en cours ; un hub Rust en mode débogage en demande plusieurs. Les
  résultats ci-dessus qui viennent de la CI sont ceux de la dernière exécution verte connue.
- **`make verif-hub-complet`** n'a jamais été vert sur la CI : sa seule exécution (13/12) a échoué,
  et la dernière preuve verte est locale (29/11). **Avant de fusionner l'étape 4, il faut la
  relancer une fois** (tâche « Chaînes complètes » de `c23-preuves.yml`, lancement à la main) et
  inscrire son résultat ici.
- **Oracles au bit près** : relancés à l'entrée de chaque lot, pas depuis. Ils restent disponibles
  tant que `crates/hub` existe (`make oracle-…`, `make compare-…`).
- **Ce que `make valgrind` perd sans le Rust** : 14 cibles (`valgrind-ppp`, `-rtk`, `-ssr`,
  `-survey`, `-ppp-live`, `-gnss-ppp`, `-ginan`, `-ginan-sync`, `-gnss-sim`, `-gnss-sim-net`,
  `-sim-flotte`, `-sim-scenarios`, `-exemples`, `-diag`) font tourner les programmes C sous valgrind
  **en les comparant à l'oracle GNSS Rust** (`oracle-gnss`, qui dépend de `crates/hub`). Sans lui,
  cette ligne est sautée et le dit ; leurs essais unitaires C sous valgrind tournent toujours, et
  `make check` (assainisseurs) aussi. **À faire avant l'étape 4** : figer les entrées et sorties de
  l'oracle dans des jeux de référence versionnés, pour que ces 14 passages sous valgrind gardent
  des entrées sans le Rust.

## Les essais du Rust qui partent avec la crate

instantane-parite-essais-rust.tsv liste les 339 essais du
paquet `rtkc-hub` (fichier, nom, résultat de la CI du 16/12/2026). Ce qu'ils deviennent :

| Essais | Nombre | Devenir |
| --- | ---: | --- |
| Essais d'intégration (`crates/hub/tests/` : `audit_exterieur`, `liaison_station`, `securite_comptes`, `flotte_empreinte`) | 36 | **convertis** : rejoués contre le hub C par `make verif-integration` (33 essais, 501 contrôles, 0 écart le 16/12). Sans le Rust, ce rejeu ne peut plus comparer ; il reste le dernier résultat ci-dessus |
| Essais unitaires du code des routes et des services (`api::…`, `castercfg`, `garde`, `mapi`, `rovers`, `reports`, `service_probe`, `updates`, `vbs`…) | 187 | **rangés dans l'instantané** : leur comportement est comparé requête par requête par le banc (4 263 requêtes, 0 écart) et par `verif-integration` ; le hub C a ses propres essais du même code (`tests/test_*.c`, `make check`) |
| Essais unitaires des calculs (`ppk`, `ppp`, `ginan`, `sky`, `ssr`, `survey`, `transform`, `qc`, `sim_flotte`, `sim_scenarios`, `tls`, `mfa`…, et ceux des programmes `gnss-ppp`, `gnss-sim`, `hubctl`, `rtkc-mcp`) | 116 | **rangés dans l'instantané** : chaque calcul a été comparé au bit près par son oracle, qui appelle le vrai code Rust (`oracle*/`) ; les essais C correspondants (`test_ppp`, `test_survey`, `test_sky`, `test_ssr`, `test_transform`, `test_qc`, `test_sim_flotte`, `test_sim_scenarios`, `test_tls`, `test_auth`…) restent dans `make check` et `make valgrind` |

Raison commune : un essai unitaire Rust essaie une fonction Rust ; sans le Rust, il n'a plus rien à
essayer. Ce qu'il protégeait (le comportement) est tenu par les preuves de parité ci-dessus au
moment du départ, puis par les essais du C.
