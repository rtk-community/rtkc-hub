# VBS+ : sortie RTCM, journal des métriques et fichier d'état

Ce document décrit ce que le VBS+ **émet** (étape 4 de la mission) : les trames RTCM envoyées à un
rover, le journal des métriques, et les champs que le VBS+ **ajoute** au fichier d'état du contrat 22
(`docs/contrat-api/22-etat-moteur-reseau.md`). Le contrat lui-même n'est pas modifié ici : ce qui suit
est une **proposition d'ajout**, à reporter dans le contrat par celui qui en a la charge. Les mesures
sont dans `resultats.md` § 8.

Code : `c_port/vbs-plus/src/vp_sortie.c`, `vp_flux.c`, `vp_telemetrie.c`.

## 1. Les trames envoyées au rover (`vp_sortie`)

Une session par rover. À chaque époque, le service dit ce qu'il sert (des mesures et la référence qui
les porte) ; la sortie rend les octets à envoyer.

| Message | Contenu | Quand |
|---|---|---|
| 1005 | position de la référence (point de référence de l'antenne) | au début, toutes les 10 s, et tout de suite quand la référence change |
| 1006 | la même position, avec la hauteur d'antenne | avec le 1005 |
| 1033 | antenne et récepteur | avec le 1005 |
| 1008 | antenne (le même nom que le 1033) | avec le 1005 |
| MSM7 (1077, 1097, 1127…) | mesures, un message par constellation | à chaque époque |

Règles tenues par la sortie, quoi que décide le service :

- **Un seul numéro de station** pour tous les messages d'une époque ; les messages de station sont
  toujours envoyés **avant** les mesures qui s'y rapportent.
- **Une seule convention d'antenne.** Une station virtuelle est un point sans antenne :
  `ADVNULLANTENNA  NONE`, hauteur 0, indicateur « station non physique ». Une base réelle servie telle
  quelle (repli) annonce son antenne, son récepteur et sa hauteur à elle.
- **Horodatage régulier.** Une époque n'est émise que sur la grille de la cadence (une seconde par
  défaut), jamais deux fois, jamais en arrière. Une époque à plus d'une demi-milliseconde de la grille
  n'est pas recalée : elle est omise et comptée (un MSM date à la milliseconde, la recaler fausserait
  les mesures). Rien n'est inventé : quand le service n'a rien à servir, aucun octet ne part, et le
  trou est compté.
- **Les sauts de cycle voyagent par le temps de verrouillage** (champ DF407), le seul moyen qu'offre un
  MSM. Un signal continu a un temps qui croît avec l'horloge du flux ; un saut marqué par la veille, un
  nouveau départ demandé par le service, ou une nouvelle référence le remettent à zéro. Le rover voit
  donc exactement les sauts que le service a décidés.
- **Le dernier message MSM de l'époque ferme l'époque** (bit « d'autres messages suivent » à 0).
- Ce qu'un MSM7 ne sait pas porter (NavIC, signal sans code ni phase) n'est pas émis, et compté.

Le lecteur `vp_flux` relit ces octets comme un récepteur (trames, CRC, 1005/1006, 1033/1008, MSM4 à
MSM7) et compte tout défaut de cohérence. Dans le banc, le rover de la voie VBS+ ne reçoit que ce que
ce lecteur a relu.

## 2. Le journal des métriques

Une ligne JSON par événement (option `--metriques FICHIER` du banc). `t` est l'heure des données, en
UTC.

| `ev` | Champs | Sens |
|---|---|---|
| `regime` | `session`, `de`, `vers`, `motif`, `ancre` | le rover change de régime |
| `ancre` | `session`, `de`, `vers` | la base d'ancrage change, même régime |
| `rupture` | `session` | le service demande au rover d'oublier ses entiers |
| `trou` | `session`, `epoques` | des époques ont manqué dans le flux du rover |
| `saut` | `base`, `sat`, `bande`, `cause` | saut de cycle marqué par la veille |
| `repare` | `base`, `sat`, `bande`, `cause` | saut de cycle réparé : l'entier a été retiré, le signal reste continu |
| `rejet` / `libere` | `base`, `sat`, `bande`, `cause` | signal mis en quarantaine, puis rendu |
| `base_ecartee` / `base_revenue` | `base`, `cause` | base écartée par la veille, puis rendue |
| `temoin` | `zone_retiree`, `ecart_cm` | la station témoin retire ou rend sa zone |
| `bilan` | `session`, `epoques`, `servies`, `fixees`, `taux_fix`, `regime`, `satellites`, `sigma_iono_cm`, `sigma_nondisp_cm`, `octets_par_s` | toutes les 60 s, par rover |

## 3. Le fichier d'état (contrat 22) et les champs ajoutés

Le fichier garde le schéma `rtkc.reseau.etat/1` et **tous** ses champs d'origine (`moteur`,
`ecrit_le`, `epoque`, `cadence_s`, `reglages`, `bases`, `liaisons`, `triangles`, `temoins`, `tuiles`,
`rovers`, `rovers_tronques`, `charge`). Il est écrit toutes les 10 s et à la fin, par remplacement
atomique, en mode `0640`, et borné à 4 Mio (liste des rovers tronquée). Le VBS+ **ajoute** trois
objets `vbs_plus` ; un lecteur qui ignore les champs inconnus lit le fichier comme avant.

### À la racine : `vbs_plus`

| Champ | Sens |
|---|---|
| `champs` | version de ces champs ajoutés (`1`) |
| `rejets[]` | les 64 derniers signaux mis en quarantaine : `base`, `sat`, `bande`, `cause`, `depuis`, `en_cours`, `fin` |
| `rejets_en_cours`, `rejets_total` | nombre de signaux en quarantaine à cet instant, et depuis le démarrage |
| `sauts_marques` | sauts de cycle marqués par la veille depuis le démarrage |
| `sauts_repares` | sauts de cycle réparés depuis le démarrage |
| `bases_ecartees` | mises à l'écart d'une base depuis le démarrage |
| `fermeture` | accord des entiers entre liaisons : `mesures`, `ecart_rms_cycles`, `ecart_max_cycles`, `desaccords` ; `null` sans niveau commun |
| `temoin` | `verdicts`, `fixes`, `retraits` ; `null` sans station témoin |

### Par base : `bases[].vbs_plus`

`cause` (pourquoi la veille l'écarte, `null` sinon), `sauts_marques`, `quarantaines`,
`rejets_en_cours`, `ecartements`, `sauts_repares`.

### Par rover : `rovers[].vbs_plus`

| Champ | Sens |
|---|---|
| `regime` | `triangle`, `plan`, `bord`, `proximite`, `base_seule`, `code_seul`, `rien`, `etat` (station virtuelle d'état du PPP-RTK) |
| `motif` | pourquoi ce régime : `OK`, `BASE`, `TEMOIN`, `PEU`, `HORS`, `COURBURE`, `LOIN` |
| `degrade` | vrai en `code_seul` et `rien` : le rover ne peut pas fixer, et c'est annoncé |
| `ancre`, `ancre_km` | base d'ancrage (ou base servie seule) et sa distance au rover |
| `satellites` | satellites émis |
| `sigma_iono_cm`, `sigma_nondisp_cm` | écart-type de l'interpolation (ionosphère, part non dispersive) ; `null` hors station virtuelle |
| `epoques`, `epoques_servies`, `epoques_fixees`, `taux_fix` | `taux_fix` = époques annoncées fixées / époques annoncées ; `null` sans GGA |
| `transitions_regime`, `transitions_base`, `ruptures` | compteurs depuis le début de la session |
| `regimes` | nombre d'époques passées dans chaque régime |
| `flux` | `epoques_emises`, `trous`, `epoques_manquantes`, `plus_long_trou_s`, `hors_grille`, `retours`, `references`, `sauts_signales`, `octets` |

### Champs d'origine : ce que le VBS+ y met

- `rovers[].regle` reste dans la liste fermée du contrat. Le motif `COURBURE` y vaut `PENTE` ; le
  motif `LOIN` (plus de 50 km de la seule base utilisable) y vaut `HORS`, faute de mieux : la valeur
  exacte est dans `vbs_plus.motif`.
- `rovers[].servi_par` : `personnelle` pour une station virtuelle (et quand rien n'est servi),
  `base_proche` pour la base seule et le code seul.
- `rovers[].mode` : `vrs` ; `rovers[].tuile` : `null` (le VBS+ n'a pas de tuile).
- `bases[].etat` : `en_service`, `mise_de_cote` (écartée par la veille, `raison_code`
  `mise_de_cote`), `muette`, `hors_reseau`.
- `reglages.refus_avant_renvoi_s`, `charge.cpu_ms_par_s`, `charge.memoire_mio` : `null` (non
  renseignés par ce module).

### Données personnelles

Le module ne reçoit ni adresse ni position de rover : il ne peut pas les écrire. Une session est un
jeton opaque donné par l'appelant (le contrat demande `r-` et 8 chiffres hexadécimaux tirés au
hasard) ; elle disparaît de l'état à la fin de la session.

## 4. Ce qui n'est pas fait

- Le service en continu (écoute du caster, connexions des rovers, horloge du PC) n'existe pas en C :
  la sortie est prouvée au banc, époque par époque. Le retard d'envoi d'une trame sur le réseau
  n'est donc pas mesuré.
- Le message 1230 (biais GLONASS) n'est pas émis : le banc n'a pas de GLONASS.
- Le « fix » annoncé vient, dans le banc, de la solution du rover d'évaluation ; en service, il
  viendra de la phrase GGA du rover.
