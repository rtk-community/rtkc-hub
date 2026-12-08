# caster-nats : publication des événements vers NATS

État : étape 5, 01/12/2026. Second exécutable, construit par `make` avec le caster (même
dépôt, même installation). Code : `src/nats/caster_nats.c` (programme), `src/nats/relais.c`
(partie sans réseau). Essais : `tests/test_relais.c`, `tests/caster_nats.py` (vrai serveur
`nats-server` sur 127.0.0.1, en TLS), `fuzz/fuzz_relais.c`. Règles de fond :
[`modules-externes.md`](modules-externes.md) § 1 et § 2 ; format des messages :
[`../contrats/evenements.md`](../contrats/evenements.md).

## 1. Rôle

Le caster écrit ses événements sur une prise Unix locale (`events_socket`) ; `caster-nats`
écoute cette prise et publie chaque message **tel quel** (octets inchangés, preuve comprise)
sur le sujet `caster.<nom>.<type>` d'un serveur NATS. Il est à part du caster parce que la
bibliothèque `nats.c` lance ses propres fils : une panne de `caster-nats` ou de NATS n'arrête
jamais le service NTRIP. Le caster continue sans lui, ses événements sont alors jetés et comptés
(`prise_connectee` / `jetes` à la reconnexion).

## 2. Configuration (`caster-nats.yaml`)

Même sous-ensemble YAML que `caster.yaml` ([`../contrats/yaml.md`](../contrats/yaml.md)) ;
chemins relatifs au dossier de ce fichier. **Toute clé inconnue est une erreur** : le programme
est nouveau, il n'a pas de fichier ancien à ménager.

| Clé | Défaut | Sens |
|---|---|---|
| `socket` | **obligatoire** | prise des événements : le même chemin que `events_socket` du caster |
| `name` | **obligatoire** | nom attendu, le `events_name` du caster (1 à 32 caractères `a-z0-9_-`) ; un message d'un autre nom est refusé |
| `url` | **obligatoire** | `tls://hôte:port` : **TLS seulement** ; jamais d'identifiants dans l'adresse ; un seul serveur |
| `ca_file` | **obligatoire** | autorités qui signent le certificat du serveur (PEM), **les seules crues** (jamais celles du système) ; le nom ou l'adresse de `url` est vérifié dans ce certificat |
| `credentials_file` | aucun | fichier d'une ligne `utilisateur:mot de passe`, à l'utilisateur de `caster-nats`, droits 0600 ; hors de Git |
| `cert_file`, `key_file` | aucun | certificat client (TLS mutuel), les deux ensemble |
| `queue_max` | 10 000 | messages gardés au plus quand NATS ne répond pas (1 à 100 000). Mémoire : environ 0,6 Ko par événement réel, 2 Ko au pire (message de taille maximale) : 6 à 20 Mo pour 10 000, 205 Mo au pire pour 100 000. Sur un Raspberry Pi, garder le défaut |

Exemple (valeurs factices) :

```yaml
socket: /run/caster/evt/prise
name: crtk
url: tls://nats.exemple.invalid:4222
ca_file: /etc/caster/nats-ca.pem
credentials_file: /etc/caster/nats.auth
queue_max: 10000
```

`caster-nats -c caster-nats.yaml --check` vérifie la configuration et les fichiers qu'elle nomme
(identifiants, autorités, certificat client), sans rien ouvrir d'autre.

## 3. Fonctionnement

- **Deux fils.** Le fil principal lit la prise et range chaque message accepté dans la file ; il
  n'appelle **jamais** `nats.c`. Un fil de publication vide la file vers NATS. Un serveur NATS
  figé (processus arrêté, hôte disparu sans RST, pare-feu qui jette tout) ne peut donc pas
  arrêter la lecture : la prise reste lue, le caster n'est jamais retenu, la file se remplit
  jusqu'à `queue_max` puis jette les plus anciens. Les signaux d'arrêt ne vont qu'au fil
  principal (bloqués dans les autres, ceux de `nats.c` compris).
- **Prise** : `caster-nats` la crée directement en 0600 (`SOCK_SEQPACKET`) dans un dossier qui
  doit appartenir à son utilisateur avec les droits 0700 (sinon il refuse de démarrer) ; une
  prise laissée par une vie précédente est remplacée, tout autre fichier à ce chemin est laissé
  et refusé. Le programme d'en face doit tourner sous le même utilisateur (`SO_PEERCRED`) ; une
  seule connexion à la fois (un caster redémarré remplace l'ancienne). Plus de descripteurs
  (`EMFILE`…) : l'écoute est mise en pause une seconde au lieu de tourner à vide. La prise est
  retirée à l'arrêt.
- **Contrôle de chaque message** : 2 048 octets au plus, objet JSON (clés en double refusées),
  `caster` égal à `name`, `type` dans la liste du contrat. Un message refusé est compté, jamais
  publié. Le message lui-même n'est jamais changé.
- **File bornée** : ce qui ne peut pas partir attend dans une file de `queue_max` messages ;
  pleine, **le plus ancien est jeté** (compté) : les événements récents comptent plus que les
  vieux. Les messages gardent leur ordre ; un message dont la publication échoue est remis en
  tête.
- **Connexion** : premier essai au démarrage ; s'il échoue, `nats.c` réessaie toutes les
  secondes dans ses propres fils, sans fin, **y compris quand le serveur refuse le mot de
  passe** (mauvais réglage, serveur relancé un moment avec un autre mot de passe) : dès que le
  mot de passe redevient le bon, ce qui attendait part. Sans réglage, `nats.c` abandonne pour
  toujours après deux refus identiques ; `caster-nats` le lui interdit
  (`natsOptions_SetIgnoreAuthErrorAbort`, depuis le 02/12/2026 : avant, plus rien ne partait
  jusqu'à un redémarrage à la main). Essai « refus » de `tests/caster_nats.py`. Délai d'une tentative : 2 s. **Serveur figé** : une
  écriture ne retient pas le fil de publication plus d'1 s (délai d'écriture), et un serveur
  muet est tenu pour perdu après 2 pings sans réponse (un ping toutes les 2 s). Un seul serveur :
  ceux qu'une grappe NATS annoncerait ne sont pas suivis.
- **Arrêt** (SIGTERM, SIGINT) : la file a **1 s** (horloge monotone) pour partir, puis la
  connexion est fermée ; au pire **3 s** en tout (1 s de vidage, puis deux écritures bornées à
  1 s), même avec un serveur figé (essai « gel »). Bilan au journal, code 0.

### Limites connues

- **Livraison au plus une fois.** Un message accepté par nats.c (`Publish` réussi) est compté
  comme publié. Si le serveur gèle ou la connexion tombe juste après, ce que nats.c avait en
  tampon peut être perdu : rien ne le renvoie (pas d'accusé de réception à cette étape ; JetStream
  ou un accusé seraient une évolution). Les trous de `seq`, côté abonné, montrent ces pertes.
- **Poignée TLS bornée** (absente en nats.c 3.7, présente en 3.15). nats.c 3.7 faisait la poignée
  de main TLS sur une prise bloquante, sans délai, sous le verrou de sa connexion : un serveur qui
  envoie son INFO puis gèle pendant la poignée retenait le démarrage et l'arrêt. En 3.15, la prise
  reste non bloquante et toute la mise en route (TCP, INFO, poignée TLS, CONNECT/PONG) est bornée
  par le délai de connexion (2 s), à la première connexion comme à chaque reconnexion. Pendant
  une reconnexion, la publication peut donc attendre jusqu'à 2 s par tentative : c'est borné, et
  la lecture de la prise du caster n'est jamais retenue (fil à part). Essai « poignée gelée » :
  caster-nats reste vivant, lit sa prise, ne se dit jamais connecté, et SIGTERM rend la main en
  moins de 5 s. Avec nats.c 3.7, le même essai échoue (prise du caster jamais lue, arrêt retenu
  jusqu'au SIGKILL de l'essai, 30 s).

## 4. Journal (sortie d'erreur)

Lignes `caster-nats: …` : écoute ouverte ; `NATS connected`, `NATS not reachable yet…`,
`NATS disconnected, events wait in the queue`, `NATS reconnected` ; `caster connected (pid N)`,
`caster disconnected` ; `peer runs as uid N, not ours, closed` ; et un **bilan** à l'arrêt et
toutes les minutes s'il a changé : reçus, publiés, en attente, jetés (file pleine), refusés par
raison (trop gros, pas du JSON, autre nom, type inconnu). Jamais le mot de passe ni le contenu
d'un message.

## 5. Sécurité

- TLS seulement, certificat du serveur vérifié (autorité et nom) ; une autre autorité : jamais
  connecté (essai `tests/caster_nats.py`).
- **Seules les autorités de `ca_file` sont crues.** `nats.c` ajoute d'ordinaire celles du
  système (`SSL_CTX_set_default_verify_paths`) : une autorité publique qui signerait le nom du
  serveur NATS serait acceptée. `caster-nats` tourne donc, avant toute ouverture de TLS, les
  emplacements que lit OpenSSL (`SSL_CERT_FILE`, `SSL_CERT_DIR`, `SSL_CERT_URI`) vers un chemin
  qui n'existe pas. Essai « système » : une autorité donnée à OpenSSL par ces variables est
  refusée (par `SSL_CERT_FILE`, et par `SSL_CERT_DIR` seul avec un vrai dossier d'autorités
  aux noms hachés) ; la même dans `ca_file` est acceptée. Ces variables remplacent aussi le magasin
  compilé dans OpenSSL (`OPENSSLDIR`, par exemple `/usr/lib/ssl/certs`), qui n'est lu qu'en leur
  absence : vérifié en relecture (0 autorité chargée), mais **pas par un essai automatique** (il
  faudrait écrire dans le magasin du système). OpenSSL ignore ces variables dans un programme
  setuid ou setgid : `caster-nats` ne doit jamais être installé ainsi.
- Identifiants lus dans un fichier 0600 de l'utilisateur, effacés de la mémoire de
  `caster-nats` par `OPENSSL_cleanse` après usage. **Limite honnête** : `nats.c` garde sa propre
  copie pour se reconnecter ; son effacement à l'intérieur de la bibliothèque n'est pas garanti
  (note des modules § 2). C'est une raison de plus pour qu'il soit hors du caster.
- Publication seulement : `caster-nats` ne s'abonne à rien et n'écrit rien sur la prise.
- Les données personnelles sont déjà remplacées par le caster (empreintes HMAC, aucune
  position) **avant** la prise : `caster-nats` ne voit jamais une adresse ni un nom en clair.

## 6. Bibliothèque nats.c

Version 3.15.0 (16/11/2026), construite par `outils/nats.sh` depuis son dépôt d'origine
(`github.com/nats-io/nats.c`) : étiquette `v3.15.0` clonée par git, commit vérifié
(`23f51ca6…`), puis empreinte SHA-256 du contenu figée, vérifiée avant usage. Bibliothèque
statique, TLS seulement, **sans libsodium ni l'ancienne API streaming** (le paquet `libnats-dev`
d'Ubuntu 24.04, en 3.7.0, les prend : il n'est pas employé). Détail : `THIRD_PARTY.md`. Une
machine sans réseau donne la source par `NATS_SOURCE=DOSSIER` (empreinte vérifiée de même).

## 7. Inconnu ou à décider

- Passer à chaque nouvelle version de nats.c : à la main, une PR par version (commit et empreinte
  changés dans `outils/nats.sh`), avec les essais de `caster-nats` rejoués.
- Un seul serveur NATS dans `url` (pas de grappe) ; NKeys / JWT (`.creds`) non pris en charge à
  cette étape.
- Lancement par le système (unité systemd, ordre de démarrage avec le caster) : à l'installation
  (étape 11).
