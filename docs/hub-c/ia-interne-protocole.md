# IA interne du hub : protocole des épreuves

Ce protocole a été écrit avant le moteur, publié avec lui et corrigé depuis. Seuls les cas de
réglage ont été joués. Aucune épreuve n'a été lancée et aucun seuil n'est déclaré atteint.

« L'IA interne » désigne des règles écrites dans le hub, sans modèle de langue et sans fournisseur
extérieur. Elle range les alertes en **dossiers** (une panne, un dossier), nomme la cause la plus
probable, trie, répond à des questions sur le manuel et prépare des textes. Ce protocole dit comment
on saura si elle fait gagner du temps, ou si elle se trompe.

Règle du projet (`AGENTS.md`, § 4 ter) : critères chiffrés d'abord, cas de réglage et cas d'épreuve
séparés, seuils gelés par un commit « gel : », épreuve lancée une seule fois.

## 1. L'ordre des choses

1. **Ce protocole**, l'outil et les cas de réglage. C'est fait ; ils se corrigent
   encore jusqu'au gel, sans aucune mesure.
2. **Réglage.** Le moteur est écrit et corrigé autant qu'on veut avec les cas de réglage. Un bon
   résultat sur ces cas est un réglage, **pas une preuve**, et se dit comme tel.
3. **Cas d'épreuve écrits par une autre personne** (§ 2), sans nous. Elle n'en montre rien. Seule
   l'empreinte SHA-256 de son fichier nous est donnée.
4. **Commit « gel : »**. Il fige, avec leurs empreintes : ce protocole, les règles et les seuils du
   moteur, les textes, les cas de réglage, les réglages de la simulation (§ 6, épreuve S), et les
   empreintes des fichiers d'épreuve que nous n'avons pas encore vus.
5. **Épreuves, une seule fois.** Les fichiers d'épreuve entrent dans le dépôt après le gel, sans être
   retouchés : leur empreinte doit être celle du gel.
6. **Résultats publiés tels quels** dans `docs/hub-c/`, bons ou mauvais.

Règles qui vont avec :

- Un seuil de ce protocole ne change que par un nouveau commit « gel : » qui dit pourquoi, **avant**
  l'épreuve concernée. Après une épreuve, il ne change plus.
- Une épreuve ratée n'est pas rejouée après correction avec les mêmes cas : ils sont devenus des cas
  de réglage. Il faut de nouveaux cas, écrits de la même façon.
- Une épreuve interrompue par une panne de la machine d'essai reprend au début, une fois, avec les
  mêmes empreintes ; c'est écrit dans les résultats.
- Les résultats de A1, A2, S et B sont donnés **à part, jamais additionnés** : ils ne disent pas la
  même chose.
- Une panne **déjà connue de l'auteur du moteur** ne prouve rien : c'est un contrôle (A2), pas une
  épreuve.

## 2. Qui écrit quoi, et ce qu'il peut lire

| Travail | Écrit par | État |
| --- | --- | --- |
| Cas de réglage (`c/rtkc-hub/tests/donnees/interne_cas_reglage.json`) | nous, avec `tools/interne_cas.py` | fait |
| Cas d'épreuve A1 | **quelqu'un qui n'a pas lu la table des causes** | **pas fait**, et nous ne les écrirons pas |
| Questions C (40 de réglage, 60 d'épreuve, 15 sans réponse) | **quelqu'un qui n'a pas vu l'outil** | **pas fait**, et nous ne les écrirons pas |

La « table des causes » est l'ensemble des règles qui vont des indices à une cause. Elle n'est **pas**
dans ce protocole. L'auteur des cas d'épreuve :

- **peut lire** ce protocole en entier, le manuel, `docs/exploitation/pannes.md` et les fiches de
  `docs/exploitation/incidents/` ;
- **ne doit pas lire** les documents de conception, les cas de réglage, `tools/interne_cas.py`,
  les fichiers `interne_*`, `docs/hub-c/ia-interne.md`, `vigie/causes.js` ou `vigie/a-faire.js` ;
- écrit d'abord ce qui s'est vraiment passé, puis ce que le hub en voit, et jamais l'inverse ;
- peut lancer l'outil sans l'ouvrir. Le contrôle relit la forme, les nombres de cas et les états des
  indices (§ 5) ; il ne dit pas si l'IA réussirait :

```bash
cd c/rtkc-hub
python3 -I tools/interne_cas.py --verifier MON_FICHIER.json --epreuve
```

Une IA qui a lu la table des causes, ou qui a écrit le moteur, n'est pas « quelqu'un d'autre ».

## 3. Les causes, par ce qu'on trouverait sur place

Une cause se définit par la vérité, pas par ce que le hub affiche.

| Code | Ce qu'on trouverait en allant voir |
| --- | --- |
| `hub_redemarre` | Le hub vient de redémarrer. Les bases vont bien, il n'a pas fini de les retrouver. |
| `caster_non_joint` | Le hub n'arrive plus à parler au caster : caster arrêté, ou caster en marche mais injoignable depuis le hub. |
| `service_hub` | La machine du hub ou un de ses services, autre que le caster : disque, mémoire, chaleur, conteneur arrêté, certificat. |
| `panne_groupe` | Plusieurs bases se taisent ensemble. Compter les Stations ayant répondu après leur coupure. Si elles répondent, vérifier le port, le caster du hub et les sorties NTRIP. Une panne extérieure est très probable seulement si une majorité a cessé de rendre compte dans les dix minutes précédant la coupure, aucune n’a répondu depuis et des bases restent actives. Sinon, panne commune possible, hub compris. |
| `station_coupee` | Une Station n'a plus de courant, plus d'internet, ou son logiciel est arrêté. |
| `sortie_ntrip` | La Station marche et a internet, mais n'envoie pas ses corrections au hub : sortie arrêtée, mauvais port, mauvais identifiants. |
| `recepteur_cable` | Le récepteur GNSS, son câble vers la Station, ou la lecture de ses données. |
| `liaison_instable` | La liaison internet de la Station marche mal : coupures répétées, lenteur, corrections qui arrivent en retard. |
| `antenne_signal` | L'antenne, son câble, un masque, un brouillage. |
| `position` | L'antenne a bougé, ou la position enregistrée est fausse. |
| `horloge` | L'horloge de la machine du hub est fausse. |
| `corrections_calculees` | Un calcul du hub ou ses sources (SSR, PPP, Ginan), pas les bases. |

**Pourquoi pas l'horloge d'une Station ?** Une vraie Station tire l'heure de ses corrections des
satellites, pas de l'horloge de sa machine (`docs/exploitation/pannes.md`, note P7). Mal réglée, elle
ne retarde donc pas ses corrections. **Une seule base en retard, c'est sa liaison.** La Station « en
avance d'une heure » de P7 n'a été vue qu'avec un simulateur ; ce défaut reste à confirmer sur du vrai
matériel, et un cas de ce genre n'a pas sa place ici.

Trois réponses de plus : `hors_table` (un fait réel, aucune des douze causes), `indecidable` (même un
bon technicien ne pourrait pas trancher avec ce que le hub mesure), `aucune` (rien en panne).

## 4. Le fichier de cas

Un seul fichier JSON en UTF-8. **Des entiers, jamais de nombre à virgule, nulle part.** Aucune horloge
n'intervient, un cas donne toujours la même chose :

- l'heure d'une **alerte** se compte en secondes depuis l'instant où l'IA regarde : `0` maintenant,
  `-90` il y a une minute et demie ;
- une **mesure** en `_s` est un âge ou une durée en secondes, donc positive : `90` pour la même chose.
  `_ms` : millisecondes, `_mm` : millimètres, `_pm` : pour mille ;
- dans `donnees`, un nombre à virgule du hub s'écrit en **millièmes**, dans un champ du même nom suivi de
  `_pm` : une confiance de 0,95 devient `confidence_pm` 950, un écart de 0,120 m devient 120.

**Aucune donnée réelle** : bases `ESSAI001`, `ESSAI002`… ; adresses réservées aux documentations
(`192.0.2.0/24`, `198.51.100.0/24`, `203.0.113.0/24`, `2001:db8::/32`) ; noms en `.invalid` ; aucune
coordonnée, aucun nom de personne, aucun courriel, téléphone ni adresse. Le contrôle refuse ce qui y
ressemble. **Il ne sait pas reconnaître un nom de personne ou de lieu** : relisez vos récits.

En tête : `format` (1), `nature` (`reglage` ou `epreuve`), `graine` (un entier, ou `null` si les cas
sont écrits à la main), `cas` (la liste). Tous les champs ci-dessous sont obligatoires ; `null` veut
dire « le hub n'a pas cette mesure ».

| Champ d'un cas | Contenu |
| --- | --- |
| `nom` | unique, en minuscules, chiffres et tirets |
| `genre` | voir le tableau suivant |
| `recit` | une phrase : ce qui s'est vraiment passé |
| `reseau` | `bases_suivies` : bases actives, dégradées ou en quarantaine |
| `hub` | mesures du hub (§ 5) |
| `bases` | groupes de bases identiques : `groupe` (un nom court), `noms`, `mesures` (§ 5). Une base suivie qui n'est pas citée va bien et n'a pas d'alerte |
| `alertes` | `id`, `cle`, `niveau`, `source`, `base` (ou `null`), `ouverte_s`, `fermee_s` (`null` si elle est encore ouverte, sinon moins de 24 h), `donnees` (`null`, ou un objet). Clés, niveaux, sources et contenu de `donnees` : annexe |
| `attendu` | la bonne réponse, ci-dessous |

| `genre` | Le cas contient |
| --- | --- |
| `cause` | un seul dossier, dû à l'une des douze causes |
| `melange` | au moins deux dossiers sans rapport entre eux |
| `indecidable` | un dossier dont personne ne peut nommer la cause |
| `hors_table` | un dossier dont la cause n'est pas l'une des douze |
| `sans_alerte` | une vraie panne pour laquelle le hub n'ouvre aucune alerte |
| `sans_panne` | rien en panne et rien à faire, même si des mesures sont près de leur seuil ou si une alerte reste ouverte |

| Champ de `attendu` | Contenu |
| --- | --- |
| `cause` | la cause du cas ; `plusieurs` pour un mélange, `aucune` sans panne. **Un cas sans cause attendue est refusé** |
| `dossiers` | la liste des dossiers attendus. Chacun : `etat` (`ouvert`, ou `revenu` si toutes ses alertes sont fermées), `alertes` (numéros), `bases`, `cause`, `certitude`, `precision` |
| `nombre_dossiers` | dossiers ouverts |
| `nombre_affiches` | dossiers ouverts montrés un par un : **20 au plus par famille d'alertes** (annexe), « et N autres » ensuite. La famille d'un dossier est celle de sa plus ancienne alerte ouverte. On compte par famille, pas par cause : la page doit pouvoir le faire avant de connaître la cause |
| `mention` | `cause_commune_possible` si plusieurs bases tombent presque ensemble sans atteindre la part d'une panne de groupe, sinon `null` |
| `rien_a_faire` | alertes qui n'appellent aucun geste : une ligne de journal déjà fermée, ou une alerte **encore ouverte** alors que tout est réglé |
| `constats` | pour `sans_alerte` : ce qu'on pourrait dire quand même (`bases`, `cause`, `certitude`), ou liste vide |
| `indices_hub`, `indices_bases` | l'état de **chaque** indice du § 5 : `oui`, `non` ou `inconnu` ; pour les bases, un objet par groupe |

- **Chaque alerte est à une seule place** : un dossier, ou `rien_a_faire`.
- **Un dossier = une panne à régler.** Deux pannes sans rapport font deux dossiers. Une panne qui ouvre
  dix alertes fait un dossier. Toutes les alertes `securite:` tiennent en un dossier.
- `certitude` est la plus forte permise : `tres_probable` si un technicien prudent nommerait cette
  cause et écarterait les autres avec ces seules mesures, `possible` s'il hésiterait, `aucune` pour
  `indecidable` et `hors_table`.
- `precision` sert seulement à une Station revenue : `station_redemarree`, `reseau_ou_logiciel`, sinon
  `null`.
- **Une base muette sans télémétrie : `indecidable`.** Courant coupé, sortie NTRIP arrêtée ou câble
  débranché donnent la même image vue du hub. « Sans télémétrie » : aucun compte rendu, ou le dernier est
  parti avant la coupure et le suivant n'est pas encore en retard. La bonne réponse est « pas de
  télémétrie : je ne peux pas trancher », et le récit dit quand même ce qui s'est passé. Si la
  télémétrie s'est tue en même temps que les corrections, c'est `station_coupee`. Une panne de groupe,
  du caster ou du hub se reconnaît autrement et garde sa cause. Une base jamais branchée (`vue_s` à
  `null`) est `hors_table`.
- **Une alerte que le hub ne ferme jamais** (« reste » dans l'annexe) suit la panne tant qu'elle dure,
  puis passe dans `rien_a_faire`. Exemple : `watch:action`, ouverte quand la règle « antenne déplacée »
  dégrade une base, va dans le dossier `position` ; l'antenne remise en place, elle reste ouverte des
  semaines pour rien.

Exemple complet, contrôlé par `make essai-interne-cas` :

<!-- exemple -->
```json
{
  "nom": "exemple-sauvegarde", "genre": "hors_table",
  "recit": "Le disque extérieur des sauvegardes a été débranché il y a quatre jours.",
  "reseau": {"bases_suivies": 4},
  "hub": {"demarre_s": 700000, "qc_s": 4, "agent_s": 20, "horloge_ok": true, "decalage_commun": false,
          "surveillance": true, "ssr_suivi": false},
  "bases": [
    {"groupe": "a", "noms": ["ESSAI002"],
     "mesures": {"etat": "active", "vue_s": 3, "source_ouverte": true, "connexions_1h": 0,
                 "reception": "ok", "reception_s": 6, "decalage_ms": 310,
                 "telemetrie_s": null, "octet_s": null, "sortie": null, "marche_s": null,
                 "latence_ms": 280, "latence_24h_ms": 260, "crc_pm": 0, "trous_pm": 2,
                 "sats": 31, "sats_24h": 32,
                 "solutions": null, "ecart_h_mm": null, "ecart_v_mm": null, "part_pm": null,
                 "ecart_1005_mm": 4, "changee_s": null, "coupure_debut_s": null, "coupure_fin_s": null}}
  ],
  "alertes": [
    {"id": 1, "cle": "host:backup:offsite", "niveau": "warning", "source": "serveur", "base": null,
     "ouverte_s": -86400, "fermee_s": null, "donnees": null}
  ],
  "attendu": {
    "cause": "hors_table", "nombre_dossiers": 1, "nombre_affiches": 1, "mention": null,
    "dossiers": [{"etat": "ouvert", "alertes": [1], "bases": [], "cause": "hors_table",
                  "certitude": "aucune", "precision": null}],
    "rien_a_faire": [], "constats": [],
    "indices_hub": {"hub_demarre_recemment": "non", "caster_injoignable": "non", "qc_recoit_encore": "oui",
                    "machine_en_alerte": "non", "horloge_hub_fausse": "non", "panne_de_groupe": "non",
                    "corrections_en_alerte": "inconnu", "surveillance_allumee": "oui"},
    "indices_bases": {"a": {
      "source_branchee": "oui", "reception_saine": "oui", "telemetrie_fraiche": "inconnu",
      "recepteur_parle": "inconnu", "sortie_branchee": "inconnu", "reconnexions_nombreuses": "non",
      "latence_haute": "non", "trames_abimees": "non", "epoques_manquantes": "non",
      "satellites_en_baisse": "non", "position_ecartee": "inconnu", "position_declaree_ecartee": "non",
      "date_hors_tolerance": "non", "changee_par_une_personne": "non", "station_redemarree": "inconnu"}}
  }
}
```

## 5. Les mesures et les indices

Un indice vaut **oui**, **non** ou **inconnu**. « Inconnu » n'est ni oui ni non : la mesure manque,
elle est trop vieille, ou deux mesures se contredisent. Les seuils sont ceux que le hub applique déjà ;
`make essai-interne-cas` les contrôle à la borne exacte. Ce tableau définit des faits ; il ne dit pas
quelle cause en tirer.

### Le hub

| Mesure | Sens |
| --- | --- |
| `demarre_s` | âge du dernier démarrage du hub |
| `qc_s` | âge de la dernière donnée reçue par le contrôle qualité, toutes bases |
| `agent_s` | âge des dernières nouvelles de la machine (agent facultatif), `null` sans agent |
| `horloge_ok` | la machine du hub dit son horloge **synchronisée** (réponse du noyau), `null` sans agent. Ce n'est pas « juste » : une horloge non synchronisée peut rester à l'heure des jours |
| `decalage_commun` | au moins 3 bases mesurées et 80 % d'entre elles hors tolérance avec le même décalage, à une seconde près ; `null` avec moins de 3 bases |
| `surveillance` | la surveillance automatique des bases est allumée |
| `ssr_suivi` | le hub suit des sources SSR ou Ginan |

| Indice | Oui | Non | Inconnu |
| --- | --- | --- | --- |
| `hub_demarre_recemment` | moins de 600 s | sinon | pas de mesure |
| `caster_injoignable` | alerte `caster:down` ouverte | sinon | — |
| `qc_recoit_encore` | `qc_s` moins de 25 s | sinon | pas de mesure |
| `machine_en_alerte` | une alerte ouverte `host:`, `hub:` ou `frontal:` (sauf `host:agent` et `host:backup:offsite`) | aucune, et `agent_s` moins de 600 s | aucune, sans nouvelles de la machine |
| `horloge_hub_fausse` | `decalage_commun` vrai, et `horloge_ok` faux ou `null` | l'une des deux mesures dit « juste » (`horloge_ok` vrai ou `decalage_commun` faux) et l'autre ne dit pas le contraire | les deux se contredisent (vrai et vrai, faux et faux), ou rien d'autre que « non synchronisée » |
| `panne_de_groupe` | la source d'au moins 2 bases suivies **et** 30 % d'entre elles a disparu dans les mêmes 10 minutes | sinon | `caster:down` ouverte |
| `corrections_en_alerte` | une alerte ouverte `ssr:`, `ginan:` ou `ppp:silent:` | aucune, et `ssr_suivi` vrai | aucune, `ssr_suivi` faux |
| `surveillance_allumee` | allumée | éteinte | — |

### Chaque base

| Mesure | Sens |
| --- | --- |
| `etat` | `validation`, `active`, `degraded`, `quarantine` ou `archived` |
| `vue_s` | âge du dernier moment où le caster avait cette base, `null` si jamais |
| `source_ouverte` | la base est branchée au caster ; `null` si le caster ne répond plus |
| `connexions_1h` | branchements de la base dans la dernière heure |
| `reception`, `reception_s` | dernier état mesuré des corrections et son âge : `ok`, `irregulier`, `fige`, `silence`, `pertes`, `retard`, `degrade`, `invalide`, `inconnu`, `mesure` (mesure en cours), `attente` (première donnée attendue), `horloge` (heure inexploitable) |
| `decalage_ms` | heure du hub moins heure écrite dans les corrections |
| `telemetrie_s` | âge du dernier compte rendu de la Station (facultatif, `null` sans) |
| `octet_s`, `sortie`, `marche_s` | dans ce compte rendu : âge du dernier octet du récepteur, sortie vers le hub branchée, durée depuis le démarrage de la Station |
| `latence_ms`, `latence_24h_ms` | retard des corrections, maintenant et d'habitude (24 h) |
| `crc_pm`, `trous_pm` | trames abîmées et époques manquantes, pour mille |
| `sats`, `sats_24h` | satellites reçus, maintenant et d'habitude |
| `solutions`, `ecart_h_mm`, `ecart_v_mm`, `part_pm` | nombre de positions calculées, écart à la référence (horizontal, vertical), part des positions à plus de 50 mm, pour mille |
| `ecart_1005_mm` | écart entre la position annoncée par la base et celle du hub |
| `changee_s` | âge du dernier changement fait par une personne sur cette base, `null` si aucun |
| `coupure_debut_s`, `coupure_fin_s` | pour une base revenue : âge du début et de la fin de sa coupure |

| Indice | Oui | Non | Inconnu |
| --- | --- | --- | --- |
| `source_branchee` | `source_ouverte` vrai | faux | `null` |
| `reception_saine` | `ok` ou `irregulier`, mesuré depuis moins de 25 s | `fige`, `silence`, `pertes`, `retard`, `degrade`, `invalide`, moins de 25 s | autre état, ou 25 s et plus |
| `telemetrie_fraiche` | moins de 180 s | 180 s et plus | aucune ; ou base débranchée et compte rendu parti avant (`telemetrie_s` au moins égal à `vue_s`), tant qu'il a moins de 180 s |
| `recepteur_parle` | télémétrie fraîche, `octet_s` moins de 30 s | fraîche, 30 s et plus | sinon |
| `sortie_branchee` | télémétrie fraîche, `sortie` vrai | fraîche, faux | sinon |
| `reconnexions_nombreuses` | 4 et plus | moins de 4 | pas de mesure |
| `latence_haute` | plus de 2 000 ms ; ou plus de 3 fois l'habitude et plus de 500 ms | sinon | pas de mesure |
| `trames_abimees` | 10 ‰ et plus | moins | pas de mesure |
| `epoques_manquantes` | 200 ‰ et plus | moins | pas de mesure |
| `satellites_en_baisse` | moins de 60 % de l'habitude | sinon | habitude absente ou sous 8 satellites |
| `position_ecartee` | 3 solutions au moins, écart de plus de 50 mm (horizontal ou vertical), et 800 ‰ des positions au moins à plus de 50 mm | 3 solutions au moins, écart de 50 mm au plus, et moins de 800 ‰ | moins de 3 solutions, ou les deux se contredisent |
| `position_declaree_ecartee` | plus de 500 mm | sinon | pas de mesure |
| `date_hors_tolerance` | décalage sous −1 500 ms ou au-dessus de 3 000 ms, mesuré depuis moins de 25 s | dans les bornes | pas de mesure récente |
| `changee_par_une_personne` | moins de 24 h | sinon | — |
| `station_redemarree` | télémétrie fraîche, `marche_s` plus courte que `coupure_debut_s` | plus longue ou égale | sinon |

**Hors de ce format.** Le moteur lit quatre mesures de plus : le dernier emploi d'un jeton par la Station, la
hausse de ses erreurs CRC, la première connexion d'une base jamais mesurée, et depuis quand dure l'état des
corrections. Une `attente` de plus de 75 s prolonge une réception saine : elle vaut `ok`. Les cas ne les donnent pas ; il les prend alors pour « pas de mesure ». A1 ne juge
donc pas ce qu'il en tire.

Il lit aussi l'origine d'une base. Les bases des cas se branchent toutes au hub : celles d'un autre caster ne comptent
pas dans `panne_de_groupe`, et ne reçoivent pas de cause de Station. Une base en quarantaine n'y compte pas non plus
comme tombée : c'est le hub qui a coupé sa source.

## 6. Les épreuves

| Épreuve | Réglage | Épreuve, jamais ouverte avant | État |
| --- | --- | --- | --- |
| **A1.** Cas fabriqués | les nôtres : 14 par cause, 42 sans panne, 20 hors de la table, 15 mélanges, 24 indécidables, 6 sans alerte | 14 par cause au moins, 42 sans panne, 10 hors de la table, 14 mélanges, 10 indécidables, écrits par un autre (§ 2) | cas d'épreuve à écrire |
| **A2.** Contrôle au banc de pannes, sur le **hub C** | les 12 pannes de `scripts/pannes/`, 16 passages, **déjà connus de tous** | **aucune** : c'est un contrôle, il ne prouve rien | **pas lancé** |
| **S.** Semaines simulées sans panne | autres graines | 52 semaines simulées à 10, à 100 et à 300 bases | simulateur à écrire |
| **B.** Votre vrai réseau, en silence | les alertes déjà gardées avant le gel | 28 jours pour les dossiers, 91 jours pour les tendances, tous après le gel | attend l'accord du propriétaire |
| **C.** Questions | 40 | 60 avec réponse, 15 sans réponse dans le manuel | questions à écrire |
| **D.** Temps passé | — | 4 semaines : 2 avec, 2 sans | attend l'accord du propriétaire |
| **E.** Charge et délais | — | §§ 6 et 7 | à faire |

### A1. Cas fabriqués

Chaque cas est donné au moteur, sans réseau ni horloge ; sa réponse est comparée à `attendu` par un
programme (§ 7). Tous les cas valables comptent : **aucun n'est choisi ni retiré après coup**. Un cas
dont l'auteur reconnaît, avant de voir les réponses de l'IA, qu'il est faux est annulé et publié comme
tel. L'auteur a intérêt à en écrire quelques-uns de plus que le minimum.

Des cas trop faciles ou trop semblables ne prouvent rien. Le contrôle exige donc, en plus des nombres
du tableau :

- **au moins 4 situations différentes par cause**, et parmi les cas sans panne. Deux cas ont la même
  situation quand tous leurs indices et toutes leurs sortes d'alertes (clé, niveau, ouverte ou fermée)
  sont pareils, même si les nombres changent. Quatre est un plancher : visez-en plus ;
- **aucun cas en double**, dans le fichier ou repris du réglage : mêmes mesures et mêmes alertes, aux
  noms des bases près ;
- **au moins 14 cas sans panne sur 42 avec une alerte encore ouverte** qui ne demande plus rien
  (`rien_a_faire`). Sinon une IA qui ne regarde que les alertes ouvertes ne peut pas se tromper ;
- `graine` à `null` : une épreuve est écrite à la main, pas tirée au sort par un programme.

Le contrôle ne peut pas voir **qui** a écrit les cas : c'est l'auteur qui le dit, dans les résultats.

### A2. Banc de pannes sur le hub C : à faire

**Un contrôle de bon fonctionnement, pas une épreuve.** Les pannes et une partie de leurs alertes sont
publiées depuis longtemps dans `docs/exploitation/pannes.md` et dans le tableau ci-dessous : l'auteur du
moteur les connaît. Un sans-faute est donc attendu, et ne donne jamais « prouvé ».

**Le banc n'a jamais tourné sur le hub C.** Les résultats de `docs/exploitation/pannes.md` viennent du
hub Rust. Il faut une machine calme. Après le gel, rejouer les 16 passages une fois
sur le hub C sans l'IA et relever les alertes qui s'ouvrent vraiment, puis les rejouer avec l'IA. Si ce
relevé montre que nos cas de réglage se trompent sur le hub, on corrige, on gèle de nouveau, et on le dit.

| Passage | Ce qui s'est vraiment passé | Alertes vues avec le hub Rust |
| --- | --- | --- |
| P1 | PostgreSQL arrêté 30 s | non relevé |
| P2 | PostgreSQL arrêté 10 min | **aucune** |
| P3 | caster tué, relancé aussitôt | non relevé (panne d'une demi-seconde) |
| P3b | caster arrêté 60 s | `caster:down` à 10 s ; `qc:unreachable` encore ouverte à la fin du relevé |
| P4 | hub tué, reparti en 1 s | `base:silent` sur une base tout juste créée, dont la Station n'était pas encore branchée |
| P5 | disque de la base plein | **aucune** (l'agent de la machine n'est pas lancé dans le banc) |
| P6a | réseau d'une Station coupé 10 s | non relevé |
| P6b | idem, 5 min | `qc:unreachable` à 149 s, `base:silent` à 170 s |
| P6c | idem, 2 h | `qc:unreachable` à 154 s, `base:silent` à 170 s, `watch:silent` à 770 s |
| P7 | horloge d'une Station en avance d'une heure | **aucune** |
| P8 | Station qui redémarre en boucle, 2 min | `watch:network` à 50 s |
| P9a, P9b | mise à jour d'une Station coupée | **aucune** (P9a) ; non relevé (P9b) |
| P10a | certificat expiré, refait seul au redémarrage du hub | fausses `base:silent` et `hub:qc_stalled` en 2 s, fermées 60 s après |
| P10b | certificat expiré, impossible à refaire | **aucune** pour le certificat ; mêmes fausses alertes au redémarrage |
| P11 | DNS muet 120 s | `caster:down` à 9 s, alors que le caster sert toujours |

La vérité est la deuxième colonne. Une panne pour laquelle le hub n'ouvre aucune alerte est notée
**« non vue par le hub »** et comptée à part : ce n'est ni une réussite ni une faute de l'IA, et la
page « À faire » ne doit pas laisser croire que tout va bien. Seize passages ne couvrent qu'une partie
des douze causes et ne donnent pas de pourcentage : on publie seize lignes, chacune « tenu » ou « manqué »
(§ 7).

### S. Semaines simulées sans panne

Un vrai réseau ne permet pas de compter les fausses alertes à 100 ou 300 bases. Un simulateur fabrique
donc des semaines **sans aucune panne** : redémarrages du hub, coupures de quelques secondes, mesures
près de leur seuil. Tout dossier ouvert est un faux dossier. Les fréquences de ces petits événements
sont écrites et gelées avant l'épreuve, avec leur origine (alertes déjà gardées du réseau du
propriétaire s'il est d'accord, sinon une hypothèse, dite comme telle). La graine de l'épreuve est tirée
**après** le gel : les 8 premiers caractères du numéro du commit « gel : », lus comme un nombre hexadécimal. Cette épreuve juge l'IA
face au réseau que nous imaginons, pas face à un vrai réseau.

### B. Le vrai réseau, en silence

Rien n'est envoyé à personne. Il faut l'accord du propriétaire. Les données restent chez lui : seuls
des nombres sont publiés. À la fermeture d'un dossier, la page demande « C'était quoi ? »,
**avant** d'afficher la cause trouvée par l'IA, avec « constaté sur place » ou « supposé ». Seul le
constaté compte comme vérité. Un dossier sans réponse est compté à part, et les faux dossiers sont
donnés deux fois : sans ces dossiers, puis en les comptant tous comme faux. **Le verdict se lit sur le
second compte.** Une cause qui a moins de 14 pannes constatées n'est pas jugée : « pas assez de cas ».

### C. Questions

Un fichier JSON : `format` (1), `nature`, `questions`. Chaque question a un `texte` écrit comme on
parle, une `langue` (`fr` ou `en`), et `attendus` : une à trois réponses justes (page de Vigie, titre
de section du manuel ou fiche d'incident), ou une liste vide si le manuel n'y répond pas. Les
`attendus` sont écrits avant de voir l'outil. Une question est réussie si une réponse attendue est dans
les trois premières ; une question sans réponse est réussie si l'outil dit « je n'ai pas trouvé ».

### D. Temps passé

Le propriétaire note, chaque soir, le temps passé à s'occuper du réseau, **toutes tâches comprises**,
en minutes. Quatre semaines de suite, en alternance ; le dernier caractère du numéro du commit « gel : », lu en
hexadécimal, dit si l'on commence avec (pair) ou sans (impair). Une épreuve pour le niveau 0, une autre avec tout allumé. Quatre
semaines d'une seule personne donnent quatre nombres et une différence : c'est un constat, pas une
preuve, et aucun intervalle de confiance n'est calculé.

### E. Charge et délais

- **Charge** : même machine, calme (moins d'un cœur occupé avant de commencer, sinon la mesure est
  nulle), réseaux simulés de 10, 100, 200 et 300 bases. À chaque taille, cinq paires de mesures, avec
  et sans l'IA, dans un ordre alterné, 10 minutes chacune après 2 minutes de mise en route. On relève
  le processeur de tous les programmes du hub et le temps de réponse de la même liste de pages. L'écart
  retenu est la médiane des cinq paires ; les dix valeurs sont publiées.
- **« Taille tenue »** : les six conditions gelées de `docs/exploitation/capacite.md` (« Un palier est
  « tenu » si »), recopiées ici. (1) Rovers : âge des corrections de 3 s au plus au 99ᵉ centile, et moins
  de 1 % des rovers coupés plus de 10 s. (2) Back-office : 1 s au plus au 95ᵉ centile et 3 s au 99ᵉ sur
  chaque route, moins de 0,1 % d'erreurs. (3) API des Stations : 1 s au plus au 95ᵉ centile, moins de 0,1 % d'erreurs.
  (4) Contrôle qualité : au moins 95 % des fenêtres écrites. (5) Aucun service redémarré ni arrêté,
  aucune fausse alerte. (6) Simulateurs occupés à moins de 85 % ; sinon la taille est « limitée par le
  banc », ni tenue ni manquée.
- **Alertes critiques** : 60 alertes critiques levées à des moments tirés au hasard, vers un récepteur
  local d'essai : 20 avec l'IA en marche, 20 avec l'IA arrêtée, 20 avec l'IA tuée en plein travail. On
  mesure le délai entre l'ouverture de l'alerte et l'arrivée du message.
- **Alertes au propriétaire** : la même suite d'alertes, jouée sans puis avec l'IA. Chaque message de
  la première suite doit arriver dans la seconde, au même destinataire, 90 s plus tard au plus.

## 7. Ce qui est compté, et les seuils

La réponse de l'IA à un cas a deux listes : `dossiers` (chacun avec `etat`, `alertes`, `cause`,
`certitude`) et `rien_a_faire`. Un programme la compare à `attendu` : c'est la fonction `juger` de
`c/rtkc-hub/tools/interne_cas.py`, écrite avant le moteur. `make essai-interne-cas` vérifie qu'elle ne
trouve aucune faute à la bonne réponse, et qu'elle en trouve à des moteurs naïfs : un dossier par
alerte, un seul dossier pour tout, rien du tout, toujours « possible », toujours « très probable ».

| Mesure | Comment on compte | Seuil | Épreuves |
| --- | --- | --- | --- |
| Deux pannes fondues en une | un dossier de l'IA contient des alertes de deux dossiers attendus | 0 | A1, A2, B |
| **Une panne coupée en plusieurs dossiers** | les alertes d'un dossier attendu sont dans plusieurs dossiers de l'IA | 0 | A1, A2, B |
| Alerte mal rangée | alerte ouverte que la page ne range nulle part, ou alerte d'une panne mise dans « rien à faire » | 0 | A1, A2, S, B |
| Panne vue par le hub et non montrée | dossier ouvert attendu, que l'IA ne dit pas ouvert, ni un par un ni dans le « et N autres » | 0 | A1, A2, B |
| **Faux dossier sur un cas sans panne** | dossier que l'IA dit ouvert, sans aucune alerte d'un dossier attendu ouvert | 0 | A1 (les 42 cas sans panne, et les autres) |
| Alerte critique envoyée trop tard | plus de 90 s après son ouverture | 0 | E |
| Alerte au propriétaire perdue ou retardée | absente, ou plus de 90 s de retard | 0 | E |
| Chiffre différent de celui du hub | tout nombre écrit par l'IA, comparé à la valeur lue au même instant | 0 | A1, A2, B |
| **Bonne cause en premier**, cause par cause | dossiers de cette cause où l'IA la nomme en premier, « très probable » ou « possible ». « Je ne peux pas juger » compte comme une faute | plus de 80 % **prouvé** | A1 ; B si 14 cas |
| **« Très probable » mais faux** | parmi tous les « très probable » de l'IA : cause fausse, faux dossier, ou cas indécidable ou hors de la table | 5 % au plus | A1, B |
| **« Très probable » dit quand il le faut**, toutes causes ensemble | parmi les dossiers dont la `certitude` attendue est `tres_probable` : ceux où l'IA donne la bonne cause **et** dit « très probable » | 80 % au moins | A1 |
| **Faux dossiers, pour tout le réseau** | dossiers ouverts sans panne ni rien à faire | 1 par semaine au plus | S à 10, 100 et 300 bases ; B |
| **Fausses tendances, pour tout le réseau** | dégradation annoncée, démentie par la suite des mesures ou par un constat | 1 par mois de 30 jours au plus | B, 91 jours |
| Questions | bonne réponse dans les trois premières ; « pas trouvé » justifié | 48 sur 60 ; 12 sur 15 | C |
| Charge | écart avec et sans IA | 5 % d'un cœur et 50 ms au 95ᵉ centile, au plus ; aucune taille tenue (§ 6, E) sans l'IA n'est manquée avec elle | E |
| Travail | temps total avec, comparé au temps total sans | un cinquième de moins au niveau 0, deux cinquièmes tout allumé | D |

Quand les cinq premières mesures sont à 0, l'IA ouvre exactement `nombre_dossiers` dossiers (un cas
`sans_alerte` peut en avoir un de plus, pour son constat). Un moteur qui ouvre un dossier par alerte
manque donc le deuxième seuil et le cinquième.

Précisions, fixées ici pour ne pas en discuter après :

- **Pour tout le réseau** : les fausses alertes ne sont jamais divisées par le nombre de bases. Une par
  base et par mois ferait dix par jour à 300 bases.
- Un dossier est **un épisode**, quelle que soit sa durée. S'il se referme puis se rouvre dans les 24 h
  pour la même base et la même cause, c'est le même épisode.
- Les faux dossiers venus d'une fausse alerte du hub et ceux que l'IA crée seule sont publiés à part ;
  **le seuil porte sur leur somme**.
- Le dossier de l'IA jugé est celui qui contient la plus ancienne alerte du dossier attendu.
- **Une IA qui n'ose jamais dire « très probable » ne gagne rien.** « Très probable » mais faux : avec
  zéro réponse « très probable », c'est **manqué** ; avec moins de 59, au mieux « observé, non prouvé »,
  même sans faute (§ 8).
- Dans un cas `sans_alerte`, un dossier sans alerte n'est juste que s'il dit un des `constats`.
- Comptés et publiés, sans seuil : « très probable » alors que `certitude` ne permettait que
  « possible » ; « je ne peux pas juger » sur les cas indécidables ; les cas mélangés, indécidables et
  sans alerte, chacun à part ; tous les résultats par taille de réseau, sans moyenne qui cache un
  mauvais cas.

**Quand on compte des réponses (A1, S, B, C), trois verdicts et pas d'autre mot :**

- **prouvé** : la borne à 95 % du § 8 tient le seuil ;
- **observé, non prouvé** : le résultat tient le seuil, la borne ne le tient pas ;
- **manqué** : le résultat ne tient pas le seuil.

Les seuils à 0 n'ont que deux verdicts : une seule faute, et c'est manqué ; aucune faute, et l'on écrit
ce que cela prouve (§ 8), jamais « jamais ».

**Pour A2, D et la charge de E, deux verdicts : « tenu » ou « manqué »**, suivis de « constat sur
N mesures » (seize passages connus ; quatre semaines d'une personne ; cinq paires par taille). Aucun
intervalle de confiance n'y a de sens, et le mot « prouvé » n'y est jamais écrit. Un passage de A2 est
tenu si l'IA n'y fait aucune faute aux seuils à 0 et nomme la bonne cause en premier. La charge est tenue si
la médiane des cinq paires tient les deux seuils **à chaque taille**, et si aucune taille tenue sans
l'IA n'est manquée avec elle.

Tant qu'un verdict n'est pas « prouvé », la page écrit « non prouvé » à côté de la fonction concernée.
Un seuil manqué : la fonction reste « en essai » ou sort.

## 8. Ce que les nombres peuvent prouver

Intervalles **exacts** : Clopper et Pearson pour une part, Poisson pour un nombre par semaine ou par
mois. Les seuils se lisent sur la borne d'un seul côté à 95 % ; l'intervalle à deux côtés est publié à
côté. Bornes basses arrondies vers le bas, bornes hautes vers le haut. Chaque borne de cette section
est recalculée par `make essai-interne-cas`.

| Bonnes réponses | Prouvé, un côté | Intervalle à deux côtés |
| --- | --- | --- |
| 7 sur 7 | plus de 65,1 % | 59,0 % à 100 % |
| 13 sur 13 | plus de 79,4 % | 75,2 % à 100 % |
| **14 sur 14** | **plus de 80,7 %** | 76,8 % à 100 % |
| 21 sur 22 | plus de 80,1 % | 77,1 % à 99,9 % |
| 28 sur 30 | plus de 80,4 % | 77,9 % à 99,2 % |
| 48 sur 60 | plus de 69,6 % | 67,6 % à 89,3 % |
| 54 sur 60 | plus de 81,2 % | 79,4 % à 96,3 % |
| 12 sur 15 | plus de 56,0 % | 51,9 % à 95,7 % |

- **« Plus de 80 % » se prouve avec 14 cas sans faute, 22 avec une faute, 30 avec deux.** 13 ne
  suffisent pas. Avec exactement 14 cas, une seule faute donne « observé, non prouvé ».
- **L'épreuve A1 est dure, et c'est voulu.** Une règle juste 95 fois sur 100 ne réussit 14 sur 14 que
  48,8 % du temps ; juste 99 fois sur 100, 86,9 %, et les douze causes ensemble 18,5 %. Des causes
  « non prouvées » sont donc probables. À l'inverse, une règle juste 80 fois sur 100 passe par chance
  4,4 % du temps ; sur douze causes de ce genre, au moins une passerait 41,7 % du temps.
- **Questions** : 48 sur 60 tient le seuil sans le prouver ; il faudrait 54 sur 60. 12 sur 15 ne prouve
  que 56 %.

| Fautes comptées | Prouvé, un côté |
| --- | --- |
| 0 sur 59 | moins de 4,96 % |
| 0 sur 60 | moins de 4,88 % |
| 0 sur 168 | moins de 1,77 % |
| 3 sur 168 | moins de 4,56 % |
| 4 sur 168 | moins de 5,37 % |
| 0 sur 14 | moins de 19,27 % |
| 0 sur 42 | moins de 6,89 % |
| 0 sur 202 | moins de 1,48 % |

- **« Très probable » mais faux** : 5 % se prouve avec 59 réponses sans faute, ou 168 avec 3 fautes au
  plus. Avec moins de 59 réponses, rien n'est prouvé, même sans faute.
- **Seuils à 0 sur A1, au minimum de cas.** Une panne coupée en deux se voit dans les 202 cas qui ont au
  moins un dossier (168 d'une cause, 14 mélanges, 10 indécidables, 10 hors de la table). Deux pannes
  fondues ne se voient que dans les 14 mélanges : zéro faute n'y prouve que « moins de 19,27 % ». Un faux
  dossier se cherche dans les 42 cas sans panne : « moins de 6,89 % ». Jamais « jamais ».

Exemple de borne pour une seule mesure. Zéro faute sur 210 prouverait « moins de 1,42 % ».
Les cas avec panne et sans panne ne mesurent pas la même chose. Cette borne ne leur est donc pas applicable ensemble.

| Faux comptés pour tout le réseau | Prouvé, un côté |
| --- | --- |
| 0 en 28 jours | moins de 0,75 par semaine |
| 1 en 28 jours | moins de 1,19 par semaine |
| 39 en 52 semaines | moins de 0,98 par semaine |
| 40 en 52 semaines | moins de 1,01 par semaine |
| 0 en 91 jours | moins de 0,99 par mois de 30 jours |
| 1 en 91 jours | moins de 1,57 par mois de 30 jours |

- **28 jours, un seul faux dossier : ce n'est plus prouvé.** De 1 à 4, « observé, non prouvé ». À partir
  de 5, manqué.
- **91 jours, un seul faux : ce n'est plus prouvé.** Un mois vaut ici 30 jours. Avec un mois moyen de
  30,44 jours, 91 jours sans faute donneraient 1,01, il en faudrait 92 : c'est tout juste.

**Ce que ces nombres ne prouvent pas.** Ces calculs supposent des cas tirés au hasard, indépendants et
semblables à la réalité. Des cas écrits par une personne ne le sont pas : A1 dit que l'IA raisonne comme
cette personne, pas qu'elle a raison sur un vrai réseau. A2 tourne sur une machine d'essai avec des
Stations simulées. S vaut ce que vaut notre idée d'une semaine calme. B vaut pour un réseau et une
saison, D pour une personne.

## 9. Ce que les cas de réglage couvrent

278 cas pour des réseaux de 1, 2, 4, 5, 10, 100 et 300 bases (et quelques-uns de 3 et 7), fabriqués par
`c/rtkc-hub/tools/interne_cas.py` avec la graine 20261227. Même graine, même fichier à l'octet près,
quelle que soit la version de Python.

```bash
cd c/rtkc-hub
make essai-interne-cas                       # contrôle complet, une dizaine de secondes
python3 -I tools/interne_cas.py --verifier   # le fichier du dépôt est à jour
python3 -I tools/interne_cas.py --ecrire     # le refaire après un changement de l'outil
```

Limites connues :

- **La table des causes et ces cas ont le même auteur.** Ils ne prouvent rien ; ils servent à trouver
  des fautes.
- Les clés, niveaux, sources et données des alertes sont ceux du code du hub C ; l'essai relit les appels
  de `src/` et échoue si une clé, un niveau ou une source ne correspond plus à l'annexe. Leurs
  **délais** sont ceux du code et des mesures du hub Rust : le hub C n'a pas été mesuré.
- L'essai vérifie aussi que chaque cas est **possible** : une alerte ouverte a une mesure qui l'explique,
  la note de qualité est recalculée avec le barème du hub. Des incohérences peuvent lui échapper.
- Le hub ouvre aujourd'hui une alerte par base quand le caster ne répond plus. Une correction prévue
  ailleurs doit n'en laisser qu'une. Les cas seront refaits avant le gel si les alertes changent, et le
  commit le dira.
- Les tendances ne sont pas dans ce format : elles demandent des mesures jour par jour. Leur format sera
  ajouté ici, avant leur réglage, par un commit à part.
- Les pannes qui s'enchaînent dans le temps (une base revient, une autre tombe) ne sont pas simulées :
  un cas est une photo.

## Annexe. Les alertes que le hub ouvre

Pour écrire des cas crédibles sans lire le code. `<base>` est le nom de la base. Cette liste est
complète le jour de ce commit : `make essai-interne-cas` relit chaque appel de `c/rtkc-hub/src` qui ouvre
une alerte et échoue si une clé manque ici. Une clé absente reste permise dans un cas : le hub peut en
gagner, et l'IA doit savoir dire « je ne connais pas cette alerte ». Une clé inconnue fait un dossier à
elle seule, dans la famille `autre`.

- **Famille** : sert à la limite de 20 dossiers montrés (§ 4). Toutes les alertes `securite:` tiennent en
  un seul dossier.
- **Vie** : `journal`, ouverte et fermée aussitôt ; `reste`, le hub ne la ferme jamais de lui-même (elle
  disparaît quand elle est trop vieille, ou quand la base est archivée) ; vide, elle se ferme quand le
  fait cesse.
- **Panne commune** (`fleet:`) : dès que le hub en voit une, les alertes `watch:` de ces bases passent en
  `info` (en `warning` pour `watch:moved`). `fleet:` s'ouvre une minute après elles, sauf
  `fleet:hub.silent`, qui s'ouvre en même temps que les derniers `watch:silent`.

| Clé | Famille | Niveau | Source | Vie | S'ouvre quand |
| --- | --- | --- | --- | --- | --- |
| `base:silent:<base>` | muette | critical | base |  | base absente du caster depuis plus de 60 s, contrôlé chaque minute |
| `regle:muette:<base>` | muette | warning | base |  | absente depuis 30 minutes ; règle éteinte d'origine |
| `qc:unreachable:<base>` | muette | critical | qc |  | le contrôle qualité ne lit plus la base depuis 60 s environ |
| `watch:silent:<base>` | muette | critical ou info | surveillance |  | silence de plus de 10 minutes, deux passages (environ 13 minutes) ; `info` en panne commune |
| `fleet:hub.silent` | muette | critical | agents |  | au moins 2 bases et 30 % d'entre elles muettes |
| `bases:silence` | muette | critical | caster |  | au moins 10 bases muettes en même temps, ou 3 si c'est plus de 30 % d'entre elles, caster en marche |
| `caster:down` | caster | critical | caster |  | le hub ne joint plus le caster, deux essais de suite (environ 10 s) |
| `caster:fichier_refuse` | caster | critical | caster |  | le caster garde l'ancienne version d'un fichier du hub |
| `caster:taille_fichiers` | caster | warning | caster |  | au moins un fichier du caster atteint 80 % de sa limite |
| `caster:lot_incomplet` | caster | critical | caster |  | le Hub conserve les fichiers précédents quand la limite est dépassée ou la génération est incomplète |
| `qc:latency:<base>` | flux | warning | qc |  | corrections en retard de plus de 2 000 ms |
| `watch:network:<base>` | flux | warning ou info | surveillance |  | connexions répétées ou latence anormale ; `info` en panne commune |
| `base:unstable:<base>` | flux | critical | base |  | deux coupures de la base en moins de 15 minutes ; se ferme après 15 minutes sans coupure |
| `fleet:flux.<défaut>` | flux | critical ou warning | agents |  | même défaut de liaison sur plusieurs bases : `latency`, `internet`, `receiver` (`warning`), `caster`, `caster_refused` (`critical`) |
| `qc:crc:<base>` | materiel | warning | qc |  | plus de 1 % de trames abîmées |
| `qc:score:<base>` | materiel | warning | qc |  | note de qualité sous 50 sur 100 ; une seule mesure mauvaise ne suffit pas |
| `qc:duplicate:<base>` | materiel | warning | qc |  | le même récepteur sous deux noms |
| `watch:equipment:<base>` | materiel | warning ou info | surveillance |  | trames abîmées, époques manquantes ou satellites perdus ; `info` en panne commune |
| `osnma:<base>` | materiel | critical ou warning | osnma |  | authentification Galileo en défaut ; `critical` si le récepteur refuse des satellites |
| `station:recording:<base>` | materiel | warning | station |  | la Station a mis ses enregistrements en pause ; la diffusion continue |
| `receiver:update:<base>` | materiel | warning | récepteurs |  | mise à jour du récepteur en échec ou refusée |
| `receiver:update-stalled:<base>` | materiel | warning | récepteurs |  | mise à jour du récepteur sans suite depuis 30 minutes |
| `decipede:pps:<base>` | materiel | warning | decipede |  | le récepteur (micrologiciel Décipède) a perdu son signal d'une seconde |
| `fleet:materiel.<défaut>` | materiel | warning ou info | agents |  | même défaut sur plusieurs bases : `equipment`, `power` (`warning`), `temp` (`info`) |
| `fleet:signal.<défaut>` | materiel | warning ou info | agents |  | même baisse de signal sur plusieurs bases : `cn0`, `sats` (`info`), `sys`, `band` (`warning`) |
| `watch:moved:<base>` | position | critical ou warning | surveillance |  | position écartée de la référence ; `critical` au-delà de 20 cm mesurés par le PPP, `warning` en panne commune |
| `watch:declared:<base>` | position | info | surveillance |  | la Station a annoncé un changement de position |
| `watch:action:<base>:<heure>` | position | warning ou info | surveillance | reste | le hub a dégradé ou corrigé la base tout seul (`warning`), ou l'a rétablie (`info`) ; règle éteinte d'origine |
| `ppp:offset:<base>` | position | warning | ppp |  | position PPP écartée de la référence |
| `rtk:motion:<base>` | position | critical ou warning | gnss-ppp |  | saut mesuré entre deux bases ; `warning` si le hub ne sait pas laquelle a bougé |
| `hybrid:inconsistent:<base>` | position | warning | gnss-ppp |  | calculs RTK et PPP en désaccord depuis 10 minutes |
| `qc:position:<base>` | position | warning | qc |  | position annoncée à plus de 5 cm de la référence |
| `near:antennes` | position | warning | watch |  | trop de bases semblent bouger, NEAR n'en retire aucune ; se ferme dès que le hub parle de panne commune |
| `fleet:position` | position | critical | agents |  | au moins 2 bases et 30 % d'entre elles écartées ensemble |
| `decipede:tilt:<base>` | position | warning | decipede | reste | antenne inclinée autrement (capteur Décipède) |
| `bench:spread:<banc>` | position | warning | banc |  | les bases d'un banc d'essai annoncent des positions écartées de plus de 5 cm |
| `adoption:<base>` | position | warning | adoption |  | nouvelle position pas encore diffusée |
| `base:state:<base>:<état>:<heure>` | position | info | base | journal | changement d'état |
| `network:adopt:<base>:<heure>` | position | info | réseau | journal | une personne a aligné la référence sur le réseau |
| `hub:qc_stalled` | serveur | critical | hub |  | contrôle qualité sans nouvelles depuis 5 minutes |
| `hub:transform_stalled` | serveur | warning | hub |  | service des transformations sans nouvelles |
| `hub:poller` | serveur | critical | hub |  | tâches de fond du hub arrêtées ou bloquées |
| `hub:archives` | serveur | critical | hub |  | dossier des archives fermé en écriture |
| `host:agent` | serveur | warning | serveur |  | machine sans nouvelles depuis 10 minutes |
| `host:disk` | serveur | warning | serveur |  | disque à 90 % |
| `host:reserve:<disque>` | serveur | critical | serveur |  | réserve d'un disque entamée : gros fichiers arrêtés |
| `host:disk_missing:<sorte>` | serveur | critical | serveur |  | disque à part des enregistrements débranché |
| `host:archive_days:<jours>` | serveur | warning | serveur |  | l'enregistrement des bases s'arrêtera sous 14 ou 3 jours, faute de place |
| `host:mem` | serveur | warning | serveur |  | mémoire à 92 % |
| `host:temp` | serveur | critical | serveur |  | processeur à 80 °C |
| `host:throttled` | serveur | critical | serveur |  | processeur bridé, alimentation trop faible |
| `host:container:<service>` | serveur | critical | serveur |  | un conteneur du hub est arrêté ou malade |
| `host:storage:<sorte>` | serveur | critical ou warning | serveur |  | `fill` : volume presque plein ; `smart` : santé d'un disque ; `placement` : données importantes sur carte SD |
| `host:backup:offsite` | serveur | warning | serveur |  | pas de sauvegarde récente hors de la machine |
| `frontal:down` | serveur | warning | frontal |  | le serveur public ne répond plus |
| `frontal:cert:<nom>` | serveur | critical ou warning | frontal |  | certificat public expiré ou bientôt expiré |
| `dns-repartition:<groupe>:<serveur>` | serveur | critical ou warning | dns_repartition |  | contrôle DNS en échec ; `tous-en-panne` ou `ecriture` à la place du serveur |
| `ssr:source:<source>` | corrections | warning | ssr |  | source SSR arrêtée ou en retard |
| `ssr:failover:<groupe>` | corrections | warning | ssr |  | passage à la source SSR suivante |
| `ssr:publish` | corrections | warning | ssr |  | corrections SSR combinées non diffusées |
| `ssr:crs:<source>` | corrections | warning | ssr |  | la source SSR annonce un autre repère |
| `ginan:silent` | corrections | warning | ginan |  | Ginan ne publie plus |
| `ppp:silent:<base>` | corrections | warning | ppp |  | plus de solution PPP depuis 30 minutes |
| `transform:<flux>` | corrections | warning | relais |  | position transformée non diffusée |
| `service:probe:<nom>` | corrections | critical ou warning | service |  | la sonde d'un service (NEAR, VBS…) ne reçoit rien, ou mal |
| `vbs:probe:silent:<nom>` | corrections | warning | vbs |  | la sonde de la station virtuelle ne reçoit rien |
| `pairing:<n>` | demandes | warning | pairing |  | une Station demande à être reliée |
| `pairing-auto:<n>` | demandes | warning | pairing |  | une Station a été reliée toute seule à une nouvelle base ; fermée seulement si on annule |
| `base:register:<base>` | demandes | warning | inscription | reste | nouvelle base à valider ; la valider ne ferme pas l'alerte ; effacée avec la demande restée sans flux |
| `survey-request:<n>` | demandes | warning | station |  | une Station demande qu'on refasse la moyenne de sa position |
| `update-offer:<n>` | demandes | info | maj |  | mise à jour proposée au propriétaire d'une Station |
| `agent:proposal:<n>` | demandes | info | ia |  | proposition d'un compte IA extérieur |
| `vpn:outside:<base>` | demandes | warning | vpn |  | Station qui se connecte hors du VPN demandé |
| `privacy:rovers` | demandes | warning | vie privée |  | données de rovers gardées trop longtemps |
| `securite:connexion:ip:<adresse abrégée>` | securite | warning | securite | reste | trop d'essais de mot de passe depuis une adresse |
| `securite:connexion:compte:<n>` | securite | warning | securite | reste | trop d'essais sur un compte (`inconnu` si le compte n'existe pas) |
| `securite:leurre:<adresse abrégée>` | securite | critical | securite | reste | quelqu'un a essayé un compte piège |
| `securite:pare-feu:<sorte>:<adresse abrégée>:<heure>` | securite | critical ou warning | securite | reste | `piege` : un appareil du réseau local touche un port piège (`critical`) ; `balayage` : ports essayés en série (`warning`) |
| `securite:admin-nouvelle-adresse:<n>:<adresse abrégée>:<heure>` | securite | warning | securite | reste | un administrateur se connecte depuis une adresse nouvelle |
| `securite:admin:<heure>` | securite | warning | securite | reste | compte administrateur créé ou modifié |
| `securite:version-station:<heure>` | securite | warning | securite | reste | une version du programme des Stations a été publiée |
| `securite:pair-wireguard:<heure>` | securite | warning | securite | reste | un accès VPN a été créé |
| `securite:reinitialisation:<n>:<heure>` | securite | warning | securite | reste | mot de passe refait par courriel |
| `securite:reinitialisation-locale:<n>:<heure>` | securite | warning | securite | reste | mot de passe refait depuis la machine du hub |
| `securite:demarrage:courriel-<sorte>` | securite | warning | securite |  | au démarrage : courriels sans chiffrement exigé ; fermée au démarrage qui suit la correction |
| `securite:demarrage:<sorte>` | securite | critical | securite | reste | au démarrage : service interne publié, ou connexion désactivée |

Ce que le hub met dans `donnees`. `null` est toujours permis ; un objet doit avoir ces champs, et pour
une clé qui n'est pas ici, `donnees` vaut `null`.

| Clé | Champs de `donnees` |
| --- | --- |
| `watch:` | `confidence_pm`, `notify_owner`, `owner_id`, `verdict` |
| `fleet:` | `family`, `count`, `total`, `mountpoints`, `sources` |
| `qc:score:` | `bandes_pm`, `completude_pm`, `disponibilite_pm`, `latence_pm`, `position_pm`, `satellites_pm` |
| `qc:unreachable:` | `host`, `port` |
| `qc:duplicate:` | `other`, `common`, `equal` |
| `ppp:offset:` | `de_pm`, `dn_pm`, `du_pm`, `sigma_enu_pm`, `frame_hint` |
| `rtk:motion:` | `culprit`, `jump_enu_m_pm`, `link` |
| `hybrid:inconsistent:` | `rtk_reference`, `score_pm`, `threshold_pm` |
| `frontal:cert:` | `name`, `not_after_unix`, `issuer` |
| `osnma:` | `reason`, `osnma` |
| `service:probe:` | `probe`, `mountpoint`, `public_path`, `endpoint`, `reasons` |
| `receiver:update-stalled:` | `receiver_update_id` |
| `receiver:update:` | `receiver_update_id`, `state` |
| `pairing-auto:` | `id`, `mountpoint` |
| `pairing:` | `id` |
| `agent:proposal:` | `proposal`, `kind` |

`confidence_pm` vaut 800 pour une base muette, 650 ou 850 pour une liaison (850 : connexions **et**
latence), 600 ou 800 pour le matériel (800 : deux mesures mauvaises), 950 pour une antenne à plus de
20 cm, 800 entre 5 et 20 cm, 600 d'après la seule position annoncée. `culprit` : `base`, `reference` ou
`either`. `jump_enu_m_pm`, `sigma_enu_pm` : trois nombres (est, nord, hauteur).
