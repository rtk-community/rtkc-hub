# Reprise de l'ancien caster : `caster-reprise`

État : 04/12/2026. Programme : `build/caster-reprise` (`src/reprise/`). Essais :
`tests/test_reprise.c`, `tests/reprise.py`, fuzz `fuzz_reprise`.

## 1. À quoi ça sert

Le jour où le nouveau caster remplace l'ancien, il faut lui donner la même
configuration : écoutes, comptes des sources, sourcetable, liste de blocage, réglages.
`caster-reprise` le fait **sans rien perdre en silence** :

- il **lit** le dossier de l'ancien caster et ne le **modifie jamais** (il ne l'ouvre qu'en
  lecture ; il le relit à la fin et compare les empreintes) ;
- il **écrit** un dossier neuf pour le nouveau caster : `caster.yaml` et les fichiers qu'il nomme ;
- il **vérifie** chaque compte, point de montage, règle de blocage et réglage, et dit pour chacun
  s'il est retrouvé à l'identique, converti au même sens, ou s'il y a un **écart** à décider ;
- il prépare le **retour arrière** : empreintes de l'ancien dossier, note et petit script.

Aucun mot de passe, aucune empreinte de mot de passe, aucun jeton (`graylog.authorization`,
`node.authorization`, `syncer_auth`), aucune clé privée n'est jamais affiché, ni sur l'écran, ni
dans le rapport, ni dans un message d'erreur. Les fichiers sont recopiés et comparés en mémoire ;
la mémoire est effacée ensuite.

## 2. Utilisation

```sh
caster-reprise ANCIEN NOUVEAU            # reprise : NOUVEAU ne doit pas exister
caster-reprise --verifier ANCIEN NOUVEAU # refaire seulement la vérification (rien n'est écrit)
  --config NOM   nom du fichier de configuration dans ANCIEN (défaut : caster.yaml)
  --detail       écrire aussi à l'écran les éléments identiques (ils sont toujours dans le rapport)
```

| Code de sortie | Sens |
|---|---|
| 0 | aucun écart : tout est identique ou converti au même sens |
| 1 | **écarts à décider** : le nouveau dossier est écrit, mais ne doit pas servir avant qu'ils soient réglés |
| 2 | mauvaise utilisation |
| 3 | reprise impossible (ancien illisible, `caster.yaml` hors du sous-ensemble YAML, fichier nommé absent, NOUVEAU existe déjà ou est dans ANCIEN…) : **rien n'est laissé** dans NOUVEAU |

Le nouveau dossier contient :

| Fichier | Contenu |
|---|---|
| `caster.yaml` | l'ancien, recopié octet pour octet (commentaires, tabulations, fins de ligne `CRLF`, marque d'ordre compris), sauf les seules valeurs converties (§ 3) ; droits `0600` |
| `source.auth`, `host.auth`, filtres, clé privée TLS | recopiés **octet pour octet** ; droits **toujours `0600`** (ils portent des mots de passe, des jetons ou une clé), quels que soient ceux de l'ancien ; si l'ancien était plus ouvert (`0644`…), le rapport le dit (REMARQUE « droits resserrés ») |
| `sourcetable.dat`, certificats | recopiés **octet pour octet**, droits d'accès gardés |
| `blocklist` | recopiée, sauf les lignes converties (§ 3) ; chaque changement est précédé d'une ligne `# reprise : …` et la ligne d'origine reste en commentaire |
| `RAPPORT-REPRISE.txt` | le rapport complet : un élément par réglage, compte, point de montage, règle et fichier ; empreintes SHA-256 avant et après |
| `empreintes-ancien.sha256`, `empreintes-nouveau.sha256` | empreintes, lisibles par `sha256sum -c` |
| `RETOUR-ARRIERE.txt`, `retour-arriere.sh` | note et script de retour (§ 6) |

**Écriture atomique.** Tout est écrit dans un dossier temporaire caché, à côté de NOUVEAU
(`.NOM.reprise-XXXXXX`, droits `0700`), vérifié, rapport compris, puis renommé en NOUVEAU d'un
seul coup à la toute fin. NOUVEAU n'existe donc jamais à moitié : soit il est complet, soit il
n'existe pas. En cas d'échec, le dossier temporaire est retiré. Si l'outil est tué (coupure,
`kill -9`), il peut rester un dossier `.NOM.reprise-XXXXXX` : l'effacer et relancer.

Un fichier nommé par l'ancien `caster.yaml` avec un chemin absolu ou dans un sous-dossier
(`/etc/rtkc/source.auth`, `listes/blocklist`) est copié à la racine du nouveau dossier sous
son nom simple, et le chemin est réécrit dans `caster.yaml` (si deux fichiers ont le même nom, le
second reçoit `-2`). Les fichiers de l'ancien dossier que `caster.yaml` ne nomme pas (journaux,
sauvegardes) ne sont ni lus ni copiés : ils sont **listés** dans le rapport.

## 3. Règles de conversion

Tout vient des contrats (`docs/contrats/`), écrits d'après les formats publics et le comportement
observé de l'ancien caster ; rien ne vient de son code. La règle : **le nouveau caster doit faire
exactement ce que faisait l'ancien**. Quand l'ancien lisait une valeur d'une façon que le nouveau
refuse ou lit autrement, la reprise l'écrit sous la forme que le nouveau lit au même sens, et le
dit (statut CONVERTI). Quand aucune forme ne donne le même comportement, elle ne devine pas :
elle recopie tel quel et le dit (écart).

| Où | Ce que faisait l'ancien | Ce qu'écrit la reprise | Source |
|---|---|---|---|
| booléens (`tls`, `no_adm`, `proxy_protocol`, `graylog.tls`) | faux pour `false`, `no`, `off`, `0` ; **vrai pour toute autre valeur**, vide, `~`, `n`, `nope`, `2` compris | `true` ou `false`, selon ce que lisait l'ancien ; une valeur vide devient `true`, listée CONVERTI dans le rapport (décision du 04/12/2026) | `defauts.md` § 3 |
| `listen.port: 0` | écoute sur 2101 | `2101` | `defauts.md` § 1 |
| chemins des fichiers lus | relatifs au dossier de `caster.yaml` | nom simple dans le nouveau dossier | `caster-yaml.md` |
| blocklist : adresse illisible, préfixe trop long, bits d'hôte non nuls après le préfixe (`127.0.0.5/24`), quota illisible (`abc`) | ligne **ignorée sans un mot** (aucun effet) | ligne mise en commentaire (même absence d'effet), listée CONVERTI dans le rapport ; aucune correction automatique : **à revoir** à la main, elle voulait sans doute dire autre chose | `auth.md` § 4.1 |
| blocklist : quota `-2`, `99999999999` | lu « sans limite » | `-1` | `auth.md` § 4.1 |
| blocklist : quota `1x` | lu `1` | `1` | `auth.md` § 4.1 |
| blocklist : règle écrite `::ffff:a.b.c.d/n` | ne s'appliquait à **aucun** client IPv4 (règle IPv6 à part) | recopiée ; le nouveau l'applique au préfixe IPv4 `a.b.c.d/n − 96` : **changement de sens**, REMARQUE à vérifier (de même si la même règle existe aussi sous sa forme IPv4 : le nouveau n'en garde qu'une, la dernière) | `auth.md` § 4 |
| `node`, `syncer_auth`, `endpoint`, `webroots` | synchronisation, fichiers servis | gardés dans le fichier ; le nouveau les ignore : **écart SANS-ÉQUIVALENT, BLOQUANT** (la bascule attend l'étape 9) | `caster-yaml.md`, dernière table |
| clé que l'ancien ne connaît pas | refus de démarrer | gardée : **écart INCONNU** | `caster-yaml.md` |
| `source.auth` : empreinte `$5$`, `$6$`, `$2b$` de coût 04 à 11, `$y$` | acceptée | recopiée telle quelle (le nouveau la lit, `src/acces/xcrypt.c`) : IDENTIQUE | `auth.md` § 2 |
| `source.auth` : empreinte `$1$` (MD5), `$2a$`, `$2y$`, `$2b$12$` ou plus, `$6$` à plus de 100 000 tours | acceptée | recopiée ; le nouveau ne la lit pas : **écart REFUSÉ, bloquant** : refaire le mot de passe avant la bascule (aucune remise à zéro forcée par l'outil) | `auth.md` § 2 |
| `sourcetable.dat` : latitude `48.85x`, champ 12 `x` (ligne ignorée par l'ancien), latitude `nan`, `48,85` (ligne gardée) | voir la source | recopiée ; **écart REFUSÉ** ligne par ligne | `sourcetable.md` § 1.1 |
| deux écoutes identiques, `table_refresh_delay: 0`, fenêtre VBS absente, `tls: true` sans certificat | voir la source | recopié ; **écart REFUSÉ** (le chargement du nouveau caster le nomme) | `defauts.md` § 2 et § 3 |
| doublons (`source.auth` : la première ligne gagne ; blocklist : la dernière ; sourcetable : refus) | | recopiés ; REMARQUE (même règle dans le nouveau) ou écart | `auth.md`, `sourcetable.md` |

Le fichier entier est lu ligne par ligne par les lecteurs du nouveau caster : quand l'un d'eux
refuse un fichier, **chaque** ligne fautive est nommée (pas seulement la première), sans jamais
recopier son contenu.

**Vérification.** Après l'écriture, l'outil relit le nouveau dossier sur le disque, avec les
lecteurs du nouveau caster, et le compare à l'ancien lu avec les règles de l'ancien :

- chaque compte (`source.auth`, `host.auth`) : même utilisateur, **même mot de passe** (comparé
  en mémoire, en temps constant, jamais affiché) ;
- chaque point de montage : même ligne STR ; les en-têtes (CAS, NET…) dans le même ordre ;
- chaque règle de blocage effective : même préfixe, même quota ;
- chaque réglage de `caster.yaml`, valeur par valeur ;
- filtres, certificats, clés : même empreinte SHA-256 ;
- le dossier entier, chargé comme le fera le nouveau caster (`caster --check`) ;
- l'ancien dossier, relu : mêmes empreintes qu'au début.

Ce qui est dans le nouveau et pas dans l'ancien est signalé aussi (EN-PLUS).

**Changements visibles le jour J.** Le nouveau caster a des fonctions actives par défaut que
l'ancien n'avait pas. Décision du 04/12/2026 : elles sont **gardées dès la bascule** ; la reprise
ne les éteint pas, et le rapport les rappelle (REMARQUE, ce ne sont pas des écarts de reprise) :

| Changement | Ce qu'on verra | Pour retrouver l'ancien comportement |
|---|---|---|
| bannissement | une adresse qui donne 5 mots de passe faux en une minute est refusée un moment | `ban_failures: 0` |
| journaux | tournés chaque jour ; fichiers datés effacés pour qu'aucune ligne ne dépasse 182 jours, ou au-delà de 1 024 Mio | `log_retention_days: 0` |
| joker `*` de `source.auth` | n'accepte que les noms de points de montage `A-Z0-9` de 3 à 5 caractères | `mountpoint_name_min`, `mountpoint_name_max` |

## 4. Lire le rapport

Chaque ligne : `[STATUT] rubrique « objet » : détail`.

| Statut | Écart ? | Sens |
|---|---|---|
| IDENTIQUE | non | retrouvé tel quel |
| CONVERTI | non | réécrit sous une forme que le nouveau lit au même sens (lire quand même : une règle de blocage « sans effet » mérite un regard) |
| REMARQUE | non | à savoir : doublon déjà sans effet, fichier ou sous-dossier non repris, journal, défaut du nouveau caster, avertissement du nouveau caster |
| SANS-ÉQUIVALENT | **oui** | réglage que le nouveau ne fait pas encore |
| INCONNU | **oui** | clé inconnue de l'ancien |
| REFUSÉ | **oui** | le nouveau caster refuse la valeur, la ligne ou le fichier |
| DIFFÉRENT | **oui** | retrouvé mais pas à l'identique (par exemple corrigé à la main depuis) |
| ABSENT | **oui** | pas retrouvé dans le nouveau |
| EN-PLUS | **oui** | dans le nouveau, pas dans l'ancien |

L'écran montre tout sauf les lignes IDENTIQUE ; le fichier `RAPPORT-REPRISE.txt` montre tout.

## 5. Le jour de la bascule, pas à pas

**Quelques jours avant (essai à blanc).**

1. Copier le binaire `caster-reprise` sur la machine du caster (ou travailler sur une copie du
   dossier de l'ancien caster, sur une autre machine).
2. `caster-reprise /etc/rtkc /srv/caster-essai` (adapter les chemins). Lire le verdict.
3. Pour chaque écart, décider : corriger dans l'ancien dossier (puis refaire la reprise), ou
   corriger dans le nouveau à la main (puis `caster-reprise --verifier`), ou accepter l'écart.
   Les empreintes refusées se refont avec `mkpasswd -m sha-512` (ou `mkpasswd -m bcrypt -R 10`).
4. `caster -c /srv/caster-essai/caster.yaml --check` : doit répondre sans erreur.
5. Effacer le dossier d'essai.

**Le jour J.**

1. **Geler les écritures** : plus de compte, de base ni de règle de blocage ajoutés pendant la
   bascule. Le hub écrit lui-même `sourcetable.dat`, `source.auth` et `blocklist` dans l'ancien
   dossier : arrêter ses écritures (ou son service) avant l'étape 2, et ne les rétablir qu'après
   l'étape 5, **réglées pour écrire dans le nouveau dossier**. Une écriture faite dans l'ancien
   dossier après l'étape 2 serait perdue : l'étape 4 bis le vérifie.
2. `caster-reprise /etc/rtkc /etc/caster-nouveau`. Garder la sortie (elle est aussi dans
   `RAPPORT-REPRISE.txt`).
3. Si le code de sortie n'est pas 0 : régler chaque écart comme à l'essai à blanc, puis
   `caster-reprise --verifier /etc/rtkc /etc/caster-nouveau` jusqu'à ce qu'il ne reste que
   des écarts acceptés en connaissance de cause.
4. `caster -c /etc/caster-nouveau/caster.yaml --check`.
   4 bis. Juste avant l'étape 5 : `caster-reprise --verifier /etc/rtkc /etc/caster-nouveau`.
   Si l'ancien dossier a changé depuis l'étape 2 (le gel n'a pas tenu), le rapport le dit
   (rubrique « ancien dossier » : DIFFÉRENT, « modifié depuis la reprise ») : effacer le nouveau dossier et reprendre à
   l'étape 2.
5. Arrêter l'ancien caster ; démarrer le nouveau avec `-c /etc/caster-nouveau/caster.yaml` (les
   deux ne peuvent pas écouter sur le même port en même temps : la coupure dure le temps de ce
   redémarrage ; les bases et les rovers se reconnectent seuls).
6. Contrôler tout de suite : la sourcetable (`GET /`) liste les bases attendues au fur et à mesure
   qu'elles se reconnectent ; une base connue se connecte ; un rover reçoit des corrections ; le
   journal du nouveau caster ne montre pas de refus en série.
7. Surveiller la première heure (bases revenues, nombre de rovers comparable à l'habitude).

**Quand revenir en arrière** : bases qui ne se reconnectent pas, rovers sans corrections, refus
d'identifiants inattendus, ou tout doute. Le retour prend une minute (§ 6).

## 6. Retour arrière

L'ancien dossier n'a pas été touché : revenir, c'est arrêter le nouveau caster et relancer
l'ancien avec sa configuration d'origine.

```sh
sh /etc/caster-nouveau/retour-arriere.sh
```

vérifie que l'ancien dossier est toujours celui du jour de la reprise (`sha256sum -c` des
empreintes prises au début) et dit quoi faire ;

```sh
sh /etc/caster-nouveau/retour-arriere.sh "COMMANDE D'ARRÊT DU NOUVEAU" "COMMANDE DE DÉMARRAGE DE L'ANCIEN"
```

fait la même vérification, puis lance ces deux commandes, dans cet ordre (par exemple
`"systemctl stop caster"` et `"systemctl start ancien-caster"` : les noms dépendent de
l'installation). Si l'ancien dossier a changé depuis la reprise, le script le dit et **ne lance
rien** : vérifier d'abord ce qui a changé.

Le nouveau caster n'écrit jamais dans l'ancien dossier, sauf dans un cas : si `caster.yaml`
donne aux journaux (`log`, `access_log`) un **chemin absolu**, les deux casters écrivent dans le
même fichier, et le nouveau fait tourner et efface les fichiers datés `nom.AAAA-MM-JJ` de ce
dossier selon `log_retention_days`. Le rapport le signale (rubrique « journal »).

## 7. Limites

- `caster.yaml` doit être dans le sous-ensemble YAML lu par le nouveau caster
  (`docs/contrats/yaml.md`) ; sinon la reprise s'arrête (code 3) en nommant la ligne. Aucun
  fichier réel connu n'est dans ce cas.
- Booléens : `False`, `FALSE`, `No`, `OFF`, `On`, `TRUE`… (casse mélangée) sont lus ici comme
  leurs formes en minuscules ; l'ancien n'a été observé qu'avec `false`, `no`, `NO`, `off`, `Off`
  (`defauts.md` § 3). **Supposé, non mesuré** : le banc boîte noire n'a pas le binaire de
  l'ancien caster dans cette session (seulement ses transcriptions enregistrées, qui ne
  contiennent pas ces cas).
- Les règles de lecture de l'ancien sont celles des contrats ; un cas qu'ils ne décrivent pas
  (forme de clé `host.auth` en IPv6, quota `+5`…) est lu comme le nouveau le lit, et le
  chargement final le refuse s'il le faut.
- Les journaux de l'ancien ne sont pas repris (ils restent dans l'ancien dossier).
- La synchronisation de nœuds et les fichiers servis (`node`, `syncer_auth`, `endpoint`,
  `webroots`) n'existent pas encore dans le nouveau caster (étape 9) : une installation qui s'en
  sert ne peut pas basculer sans perte de ces fonctions.
- Noms de fichiers : ASCII imprimable sans espace ni guillemet ; chemins sans caractère de
  contrôle ni `\`. Sinon : code 3, rien n'est écrit.

## 8. Décisions du propriétaire (04/12/2026)

1. **Défauts du nouveau caster** (bannissement, effacement des journaux pour qu'aucune ligne ne dépasse 182 jours, joker
   `*` restreint) : gardés dès la bascule ; listés au § 3, « Changements visibles le jour J ».
2. **Booléen vide** (`no_adm:` sans valeur, lu « vrai » par l'ancien) : écrit `true`, listé
   CONVERTI dans le rapport.
3. **Règle de blocage sans effet** (`127.0.0.5/24 0`) : mise en commentaire et listée dans le
   rapport, sans correction automatique.
4. **Empreintes** : `$5$`, `$6$`, `$2b$` (coût 04 à 11) et `$y$` sont lues par le nouveau caster
   et recopiées telles quelles. `$1$` (MD5) n'est pas lue par le nouveau caster : écart REFUSÉ,
   bloquant, comme tout ce qui n'est pas lisible (`$2a$`, `$2y$`, `$2b$12$`…). Aucune remise à
   zéro n'est forcée : le mot de passe se refait à la main avant la bascule.
5. **Synchronisation de nœuds** : si `node`, `syncer_auth`, `endpoint` ou `webroots` sont
   présents, écart bloquant (« BLOQUANT … la bascule attend l'étape 9 »).
6. **Gel des écritures** pendant la bascule : § 5, jour J, étapes 1 et 4 bis.
7. **Booléens en casse mélangée** : supposé, non mesuré (§ 7).
