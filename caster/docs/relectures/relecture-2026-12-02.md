# Relecture du 02/12/2026 : code des étapes 1 à 5

**État : relecture arrêtée le 02/12/2026 (quota), reprise le même jour par une autre session
pour finir les corrections ouvertes (§ 2) et une partie des essais manquants (§ 5).** La
relecture elle-même n'a pas été reprise : les défauts du § 3 ne sont pas corrigés, les pistes
du § 4 ne sont pas vérifiées. Ce qui est « prouvé » a été reproduit par un essai ; le reste est
marqué « non vérifié ». Les preuves de chaque correction (commandes et nombres, rejouées sur le
dernier commit) sont dans la description de sa PR.

## 1. Ce qui a été lu, et comment

- Lu en entier par la session de relecture : `AGENTS.md`, `docs/conception.md`, les contrats
  (`ntrip`, `auth`, `evenements`, `journaux`, `caster-yaml`), `docs/extensions/` ; `src/ntrip/`
  (tout), `src/http/`, `src/net/`, `src/rtcm/`, `src/acces/` (tout), `src/evt/` (tout),
  `src/journal/journal.c`, `src/ntrip/reponse.c`, `src/main.c`, `Makefile`, la CI,
  `tests/service.py` (en grande partie), `tests/evenements.py` (en partie), quatre harnais de fuzz.
- Deux relectures déléguées, indépendantes, avec preuve exigée pour chaque défaut : A
  (`src/config/`, `src/table/`, `src/commun/`, journal, `main.c`, leurs essais, 50 mutations,
  3 × 5 min de fuzz) ; B (`src/nats/`, `src/evt/prise.c`, scripts, Makefile, CI, 38 mutations,
  5 min de fuzz).
- Méthode : lecture ligne par ligne, puis chaque défaut candidat rejoué sur le binaire de `main`
  (127.0.0.1 seulement), puis mutations ciblées (53 par la session, 88 par les relectures A et B).
- Référence : `make -j4 all normes test asan valgrind` vert sur `main` (c4d832b) avant tout.

## 2. Défauts prouvés et corrigés (un essai échoue avant, passe après)

| Gravité | Défaut | Preuve avant correction | Branche et PR |
|---|---|---|---|
| Haute | Bannissement contourné : une adresse qui ouvre ses connexions d'avance garde un essai de mot de passe par connexion et reste servie pendant son bannissement | 40 requêtes d'une adresse bannie évaluées (370 ms de processeur), bon mot de passe servi | `travail/acces-contournements`, PR 29 |
| Haute | Requête envoyée un octet à la fois jamais coupée ; réponse lue de même | connexion encore ouverte après 3 délais de lecture | `travail/requetes-lentes`, PR 30 |
| Haute | Amplification de sourcetable (essai promis par l'objectif 2, absent) : une copie de la table par client qui ne lit pas | 2 000 clients, table de 158 Kio : 322 Mio (165 Kio par client) ; après : 3,3 Kio | `travail/requetes-lentes`, PR 30 |
| Moyenne | `::ffff:a.b.c.d` annoncée par PROXY ou X-Forwarded-For échappe aux règles IPv4 de la blocklist | adresse bloquée servie | `travail/acces-contournements`, PR 29 |
| Moyenne | Quota IPv6 par adresse entière (sans limite dans un /64) | 4 connexions servies pour un quota de 1 | `travail/acces-contournements`, PR 29 |
| Moyenne | `caster-nats` ne se reconnecte plus jamais après deux refus d'authentification (nats.c abandonne par défaut) | 2 essais vus par le serveur, puis aucun | `travail/caster-nats-reconnexion`, PR 32 |
| Basse à moyenne | `SOURCE /MOUNT motdepasse` (mots à l'envers) : mot de passe en clair au journal d'accès et dans l'événement `acces.refus` (`montage`) | sentinelle retrouvée dans les deux | `travail/mot-de-passe-inverse`, PR 31 |
| Basse | Identifiants d'une URL (`GET http://nom:mdp@hôte/…`) au journal d'accès ; commandes C1 et octets hors UTF-8 non échappés ; quatre messages de configuration recopient un nombre lu (contre le contrat) | essais en échec avant | `travail/mot-de-passe-inverse`, PR 31 |
| Essais | Ports d'essai en dur ; essai « `--check` arrêté par SIGINT » dépendant du lancement (SIGINT hérité « ignoré » en arrière-plan : cause de l'échec du 01/12) et sans effet sous valgrind | reproduit 10 fois sur 10 | PR 28 (fusionnée) |

Les preuves « avant » ont été rejouées à la reprise, essais de chaque branche contre le binaire
de `main` (c4d832b) : 14 vérifications en échec (accès), 4 (clients lents et sourcetable), 24
(journaux et événements : 9 + 5 dans les essais du service et des événements, 4 + 6 dans les
essais unitaires), 5 (`caster-nats`).

Retouches faites à la reprise, en plus des preuves :

- `travail/requetes-lentes` : `reponse_sourcetable()` n'était plus appelée que par les essais :
  retirée du caster (relevé de `make analyse`) ; la construction du corps partagé a sa fonction.
- `travail/acces-contournements` : un seul contrôle « IPv4 écrite en IPv6 »
  (`adresse_ipv4_en_ipv6`) au lieu de trois copies du même préfixe.
- `travail/mot-de-passe-inverse` : limite du masquage écrite et essayée (une ligne `SOURCE` à
  l'endroit dont le mot de passe commence par `/` et dont le point de montage n'en a pas : les
  deux mots sont masqués, du côté sûr).
- Les quatre premières branches faisaient échouer `make analyse` en CI (comptes de relevés
  changés) : relevés relus, liste attendue et `docs/analyse-statique.md` mis à jour dans chacune.

## 3. Défauts prouvés, non corrigés

1. **X-Forwarded-For : le premier en-tête est cru** (comme l'ancien caster, sonde p22, et un essai du
   dépôt le fige). Derrière un frontal qui *ajoute* un en-tête (HAProxy `option forwardfor`), le
   client choisit son adresse : il échappe au blocage et peut faire bannir une autre adresse.
   Prouvé (adresse bloquée servie avec deux en-têtes). Sans risque avec nginx
   (`$proxy_add_x_forwarded_for`, qui ajoute l'adresse du client à la fin d'un seul en-tête, lu
   par `http_xff_dernier`). **Décidé par le propriétaire le 02/12/2026** : croire le dernier
   en-tête. **Corrigé** (PR « X-Forwarded-For : le dernier en-tête est cru ») : contrat et essai
   mis à jour (3 vérifications en échec avant, 0 après).
2. **Relecture A, journal** (prouvés par A, non rejoués ici) : `log:` sur une FIFO sans lecteur
   bloque le démarrage et SIGTERM n'y fait rien ; disque plein : ligne coupée, la suivante s'y
   colle ; sortie d'erreur fermée au lancement : journal perdu ; `sourcetable_file` pointé par
   erreur sur un autre fichier : son contenu est publié sans avertissement.
3. **Relecture B, caster-nats** (prouvés par B, non rejoués ici) : une seconde instance vole la
   prise, puis l'arrêt de la première la supprime ; messages non lus perdus quand un nouveau
   caster remplace l'ancien ; arrêt de 8 à 10 s (contrat : 3 s) si `url` porte un nom et que le
   serveur de noms est muet ; un message refusé pour toujours par NATS bloque la file ; compte
   sans droit de publier : compté « publié » ; autorités du système de retour avec une capacité
   de fichier ; `outils/nats.sh` ne revérifie pas la bibliothèque déjà construite ; `poll` en
   échec : code 0 ; `--check` accepte un chemin de prise trop long.
4. **Écarts code / contrat restants** : `filtre.c` n'applique pas la borne de 1 024 octets à
   `action` ; `caster-yaml.md` ne décrit pas `--resume` ; `caster-nats.md` § 3 (« le fil principal
   n'appelle jamais nats.c » : il appelle `Connect`, `Flush`, `Destroy`) ; `THIRD_PARTY.md` dit
   curl, le script emploie git.

## 4. Pistes non vérifiées (par gravité estimée)

- Moyenne : `getaddrinfo` bloquant pour `vbs.host` au démarrage et à chaque rechargement (boucle
  gelée si le serveur de noms est lent).
- Moyenne : pas de quota par adresse par défaut ; plafond automatique = limite de descripteurs
  (jusqu'à 1 048 576) : sur une petite machine, la mémoire lâche avant le plafond.
- Basse : tables de hachage sans graine (quotas, bannissements, bases) ; `blocklist_quota`
  linéaire (100 000 règles : environ 1 ms par connexion) ; une source authentifiée peut remplir
  le journal (« Wrong chunk trailer », « resending », « bad checksum », sans limite de débit) ;
  mot de passe en clair de `source.auth` : la comparaison de longueur n'est pas en temps constant ;
  `TCP_NODELAY` absent (latence, objectif 6) ; `acces.ban` publie l'adresse entière alors que le
  bannissement porte sur le /64.
- Outillage (relecture B) : `make normes` ne voit pas un fichier `.c` hors de ses listes ;
  `make analyse` ne couvre pas `src/nats` pour scan-build ; libFuzzer a besoin de
  `libstdc++-14-dev` (absent du conteneur de la relecture et de celui de la reprise, où
  `make fuzz` échoue à l'édition de liens tant que le paquet n'est pas installé ; sur le runner
  GitHub l'étape « fuzz » de la CI passe, le paquet y est donc présent, mais la CI ne le demande
  pas elle-même : à ajouter à sa liste de paquets).
- Journaux (vu à la reprise, non traité) : les caractères Unicode qui changent le sens
  d'affichage (U+202A à U+202E, U+2066 à U+2069) sont des caractères UTF-8 valides : ils
  passent tels quels dans les journaux et peuvent tromper la lecture d'une ligne à l'écran.

## 5. Essais manquants

- Aucun fuzzing de la machine d'états des connexions (`src/ntrip/connexion.c`) ; un essai « par
  la prise » avec des requêtes abîmées contre le binaire ASan a été écrit mais pas lancé.
- Mutations de la session (53) : survivantes comblées dans les branches (X-Forwarded-For sur une
  écoute PROXY ; borne exacte d'une ligne) ou ici (`tests/service.py`, instance « inactif » :
  rover inactif jamais coupé, ligne montante de 513 octets ; `tests/test_totaux.c` : seuil de 5
  jamais fixé par un essai). Seconde série interrompue après 4 mutations sur 13.
- Relecture A : 26 mutations sur 50 survivent, dont deux **dépassements de pile dans le journal**
  (`journal.c` : `k + 4 >= taille` → `k + 3` ; troncature à 2 048 retirée) et sept bornes
  d'un octet (`config.c` l. 202 et 344, `sourcetable.c` l. 131 et 145, `yaml.c` l. 102 et 533,
  `fichier.c` l. 130) vues seulement par les fuzzers ; aucun essai de `journal_ecrire` ;
  aucun des six effacements de secrets n'est vu. Un correctif d'essais était demandé à A : non reçu.
  **Comblé à la reprise pour ces neuf mutations** (la liste des 26 n'ayant pas été transmise,
  les autres restent à retrouver) :
  - `tests/test_journal.c` (nouveau) : bornes de `journal_echapper` pour chaque taille de sortie
    de 1 à 40 octets, forme et troncature d'une ligne de `journal_ecrire` et de `journal_acces`,
    niveaux, ajout en fin de fichier, droits, ouverture refusée. Neuf mutations de `journal.c`
    essayées, huit vues en natif (dont les deux dépassements de pile) ; la
    neuvième est sans effet (le contrôle `n < sizeof ligne - 1` est toujours vrai : l'heure fait
    24 octets) ;
  - `tests/test_bornes.c` (nouveau) : chaque entrée posée exactement sur sa borne, dans un
    tampon alloué à sa taille exacte. Les sept mutations d'un octet sont vues par `make asan`
    (quatre par UBSan : écriture d'un octet après un tampon de la pile ; trois par ASan :
    lecture d'un octet avant ou après le texte). En natif (`make test`), ces sept mutations
    passent toujours : seuls `make asan` et, pour les trois lectures, `make valgrind` (non
    essayé mutation par mutation) les voient ;
  - les effacements de secrets : non repris (`outils/mutations-memoire.py` en couvre une
    partie, `docs/analyse-statique.md` § 7).
- Relecture B : 23 mutations sur 38 survivent (uid du pair et droits du dossier côté
  `caster-nats`, lien et propriétaire du fichier d'identifiants, vidage final, remise en tête,
  pings, EMFILE, message de 2 048 octets exactement, fuites de descripteur dans `prise.c`).

## 6. État à la fin de la reprise

- PR 28 (ports des essais) et PR 27 (banc rejouable sans le binaire de référence) : fusionnées
  dans `main` pendant la reprise ; `main` a été fusionné dans les cinq branches ci-dessous, et
  `make banc-attendus` (6 scénarios) fait partie de leurs preuves.
- PR 29 (`travail/acces-contournements`), PR 30 (`travail/requetes-lentes`), PR 31
  (`travail/mot-de-passe-inverse`), PR 32 (`travail/caster-nats-reconnexion`) et cette PR (33) :
  `make normes test asan valgrind`, `make fuzz`, `make analyse SEMGREP=0` et
  `make banc-attendus` rejoués sur le dernier commit de chacune ; résultats dans leur
  description. Les écarts voulus y sont nommés (quota IPv6 par /64 et `::ffff:` ramenée à
  l'IPv4 ; délais totaux d'une requête et d'une réponse ; journal d'accès masqué) : **validés
  par le propriétaire le 02/12/2026**.
- Suite (session principale, 02/12/2026) : PR 32, 31, 30 et 29 relues une à une par une
  relecture indépendante, puis fusionnées dans `main` dans cet ordre, CI verte sur le dernier
  commit de chacune. La relecture de la PR 31 a trouvé un défaut bloquant (identifiants collés
  dans le chemin écrits en clair au journal général et publiés dans `acces.refus` quand le
  contrôle des rovers est actif) et une copie du chemin non effacée : corrigés dans la PR 31,
  avec leurs essais (8 vérifications en échec avant). Points secondaires de ces relectures :
  notés pour des PR à part.
- Nulle part : le banc complet contre le binaire de référence (`make banc REF=…`, le binaire
  n'est pas sur la machine de la reprise) ; IPv6 réel ; TLS.

## 7. Ce qui reste, par ordre de gravité

1. `X-Forwarded-For` (§ 3, point 1) : corrigé, le dernier en-tête est cru.
2. Défauts prouvés des relectures A et B (§ 3, points 2 et 3) : aucun n'est corrigé ; une PR par
   famille (journal ; `caster-nats`).
3. Pistes non vérifiées (§ 4), dont deux de gravité moyenne (`getaddrinfo` bloquant ; pas de
   quota par adresse par défaut).
4. Essais manquants (§ 5) : fuzzing de la machine d'états des connexions ; mutations
   survivantes des relectures A (17 restantes, liste à retrouver) et B (23) ; seconde série de
   mutations de la session (9 sur 13 non jouées).
5. Écarts code / contrat (§ 3, point 4).
