# Compatibilité du caster avec de vrais logiciels de rovers et de bases

Essais extérieurs (mission du 05/12/2026). Le caster est construit depuis `main` et employé comme
une boîte noire sur `127.0.0.1`. Rien n'a été lu ni changé dans `src/`. Aucun caster extérieur
n'a été contacté. Les comptes et mots de passe sont fabriqués pour l'essai.

Ce fichier est écrit par `python3 essais/exterieurs/compatibilite.py` (12 minutes) : le § 1 vient
de `compatibilite.entete.md`, les tableaux des § 2 à 5 sont refaits à chaque passage.

## 1. À retenir

**Le caster sert tous les clients essayés, dans tous les cas qu'ils savent faire : aucun défaut
du caster trouvé.**

- **Rovers.** str2str (RTKLIB 2.4.2 p13, 2.4.3 b34, EX 2.5.1), rtkrcv (2.4.2 p13, EX 2.5.1),
  ntripclient de BKG 1.51, gnssntripclient de pygnssutils (1.1.9, 1.2.9, 1.3.2), curl 8.5.0 et un
  client NTRIP 1 brut reçoivent un flux sans un octet abîmé : point de montage fixe, `NEAR` avec
  GGA (la base la plus proche est bien choisie), NTRIP 1 et NTRIP 2, en clair et en TLS, sans
  compte et avec compte. Un mot de passe faux est refusé proprement (`401`, aucune trame).
- **Sources.** str2str (trois versions) est accepté en source NTRIP 1 ; après une coupure du lien
  il revient seul en 11 à 12 s ; arrêté puis relancé, il retrouve son point de montage en 1 s.
  str2str ne sait pas être une source NTRIP 2 : la source NTRIP 2 est essayée avec curl (acceptée).
- **Redirections 302 et 307 (question du secours, PR 80, MA3) : aucun vrai logiciel de rover ne
  les suit.** RTKLIB (str2str, rtkrcv) et BKG **bouclent** sur le caster qui redirige (une
  demande toutes les 10 à 12 s, sans fin). pygnssutils **abandonne** après une seule demande.
  curl ne suit que si on le lui demande (`-L`) ; il garde alors le jeton de l'adresse mais **ne
  renvoie pas le compte** au nouveau caster. 302 et 307 donnent le même résultat partout.
  Conséquence pour le § 4.7 de `docs/conception-secours.md` : le « petit lot » redirigé ne peut
  compter sur aucun de ces clients ; ils seront tous classés « redirection non suivie ». Reste à
  essayer sur de vrais récepteurs (hors de cette mission : pas de matériel ici).
  **Suite (06/12/2026)** : le propriétaire a remplacé ce petit lot redirigé par un lot de rovers
  d'essai de l'exploitant (`docs/conception-secours.md` § 9.8) ; la redirection n'est plus
  employée.
- **Journal d'accès.** Le caster n'y écrit pas la partie `?jeton=…` d'une adresse (`GET /BASE1`
  seulement). Bon pour le secret du jeton ; à savoir si un essai du secours veut l'y retrouver.

Ce qui ne marche pas vient des clients, pas du caster :

| Constat | Client | Ce que cela change |
|---|---|---|
| Ne se reconnecte pas seul quand le caster ferme le flux (source partie) | curl (s'arrête) ; pygnssutils 1.3.2 (reste en marche sans rien redemander) | à relancer par un script ; les versions 1.1.9 et 1.2.9 de pygnssutils, RTKLIB et BKG reviennent seuls en 2 à 13 s |
| Commande cassée | `gnssntripclient` de pygnssutils 1.3.1 et 1.3.2 : s'arrête avant toute connexion (`TypeError`) | essayé par `pygnss_lanceur.py`, qui ne corrige que cela |
| Liste des points de montage non affichée en clair | pygnssutils 1.1.9 : le caster envoie bien la liste entière (vue sur le réseau), le client ne l'affiche pas | les versions 1.2.9 et 1.3.2 l'affichent ; en TLS la 1.1.9 l'affiche aussi |
| Client en panne | rtkrcv 2.4.3 b34 (paquet Ubuntu 24.04) : s'arrête au démarrage (erreur de segmentation, code -11) sans ouvrir aucune connexion vers le caster | utiliser rtkrcv 2.4.2 ou RTKLIB-EX |
| Pas de NTRIP 2, pas de TLS | RTKLIB (toutes versions) ; BKG : pas de TLS | lignes « non pris en charge par le client » |
| Pas de commande pour la liste | str2str, rtkrcv | idem |

Comment lire les verdicts :

- **OK** : le caster et le client font ce qui est attendu, vérifié sur les octets reçus (CRC de
  chaque trame RTCM, numéro de station ; l'heure des trames pour la reconnexion). Mot de passe
  faux : aucune trame, et le refus `401` vu sur le réseau (en clair) ou écrit au journal du
  caster (en TLS).
- **limite du client** : le caster a fait sa part, le client ne sait pas faire la suite.
- **non pris en charge par le client** : le client n'a pas cette fonction (pas essayable).
- **client en panne** : le client n'ouvre aucune connexion vers le caster.
- **ÉCHEC** : défaut du caster ou de l'essai. Leur nombre est écrit au § 2.

Méthode, en bref :

- Deux casters : un sans comptes, un avec `rover_auth_file`. Chacun écoute en clair et en TLS
  (certificat auto-signé fait à la volée). Bannissement coupé (`ban_failures: 0`) parce que tous
  les essais viennent de `127.0.0.1` ; le bannissement est essayé dans `resistance.md`.
- Deux bases simulées (BASE1 à Paris, BASE2 à Lyon) envoient chaque seconde des trames RTCM bien
  formées (1005, 1074, 1084, 1094) ; `NEAR` est demandé avec une GGA à Lyon : on doit recevoir
  BASE2.
- En clair, un relais d'observation note la requête exacte de chaque client et la première ligne
  de la réponse (colonne « Observé »). En TLS on ne voit que le résultat, sauf pour les
  redirections (un relais termine TLS avec le certificat du caster d'essai) et pour le mot de
  passe faux (refus retrouvé au journal du caster, sur un point de montage réservé à l'essai).
- Reconnexion : la source d'un point de montage réservé à l'essai est coupée 8 s puis revient ;
  le caster ferme alors le rover (comme le caster en service) ; on regarde si le client reprend
  seul le flux, d'après l'heure écrite dans les trames.
- Limites : logiciels seulement, aucun récepteur matériel ; une seule machine (Ubuntu 24.04,
  x86-64) ; IPv4 seulement ; la reconnexion après un redémarrage du caster n'est pas essayée ici.

Versions des outils : colonne « Version » des tableaux ; révisions exactes dans `outils.sh`.

Salle blanche : RTKLIB, le `ntripclient` de BKG et pygnssutils sont employés ici **comme
clients seulement**, avec l'accord du propriétaire (mission des essais extérieurs du 05/12/2026 :
« Les outils libres (RTKLIB, BKG, pygnssutils) sont permis comme clients ; ne t'en inspire pas
pour écrire le caster »). `outils.sh` les récupère et les construit sans que leur code soit lu ;
aucun fichier de leurs sources n'est ouvert par ces essais, rien n'en est copié dans le dépôt, et
ils ne sont ni liés au caster ni versionnés (dossier `.outils/`, ignoré par Git). Le
`ntripclient` 1.51 vient d'une copie publique de ses sources (`github.com/nunojpg/ntripclient`),
pas du site de BKG.

## 2. Résumé chiffré

Relevé du 06/12/2026, caster `NTRIP rtk-community-caster/0.1.0` (commit `4b24487`).

| Verdict (rovers et sources) | Lignes |
|---|---|
| OK | 202 |
| non pris en charge par le client | 63 |
| limite du client | 21 |
| client en panne | 7 |

| Verdict (redirections) | Lignes |
|---|---|
| ne suit pas : abandonne | 32 |
| non pris en charge par le client | 22 |
| ne suit pas : boucle | 18 |
| suit | 8 |
| client en panne | 2 |

Aucune ligne « ÉCHEC » dans ce relevé.

## 3. Rovers : une ligne par client et par cas

| Client | Version | NTRIP | TLS | Compte | Cas | Verdict | Observé |
|---|---|---|---|---|---|---|---|
| str2str | 2.4.2 p13 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | 2.4.2 p13 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 23 (attendu : BASE2, Lyon) |
| str2str | 2.4.2 p13 | 1 | non | non | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | 2.4.2 p13 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| str2str | 2.4.2 p13 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | 2.4.2 p13 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| str2str | 2.4.2 p13 | 1 | non | oui | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | 2.4.2 p13 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| str2str | 2.4.2 p13 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| str2str | 2.4.2 p13 | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.2 p13 | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.2 p13 | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.2 p13 | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.2 p13 | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.2 p13 | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.3` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.3` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.3`, avec `Authorization` → `ICY 200 OK` ; 22 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.3`, avec `Authorization` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.3`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | EX 2.5.1 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1` → `ICY 200 OK` ; 29 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 29 (attendu : BASE2, Lyon) |
| str2str | EX 2.5.1 | 1 | non | non | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | EX 2.5.1 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| str2str | EX 2.5.1 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `ICY 200 OK` ; 22 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| str2str | EX 2.5.1 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `ICY 200 OK` ; 29 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 29 (attendu : BASE2, Lyon) |
| str2str | EX 2.5.1 | 1 | non | oui | liste | **non pris en charge par le client** | str2str n'a pas de commande pour la liste (elle est dans les outils graphiques de RTKLIB) |
| str2str | EX 2.5.1 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| str2str | EX 2.5.1 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| str2str | EX 2.5.1 | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | EX 2.5.1 | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | EX 2.5.1 | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| rtkrcv | 2.4.2 p13 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2` → `ICY 200 OK` ; 29 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 29 (attendu : BASE2, Lyon) |
| rtkrcv | 2.4.2 p13 | 1 | non | non | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | 2.4.2 p13 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| rtkrcv | 2.4.2 p13 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| rtkrcv | 2.4.2 p13 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| rtkrcv | 2.4.2 p13 | 1 | non | oui | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | 2.4.2 p13 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| rtkrcv | 2.4.2 p13 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/2.4.2`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| rtkrcv | 2.4.2 p13 | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.2 p13 | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.2 p13 | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | point fixe | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | NEAR avec GGA | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | non | reconnexion | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | point fixe | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | NEAR avec GGA | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | reconnexion | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | oui | mot de passe faux | **client en panne** | le client n'a ouvert aucune connexion vers le caster (code de sortie -11) |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1` → `ICY 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| rtkrcv | EX 2.5.1 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| rtkrcv | EX 2.5.1 | 1 | non | non | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | EX 2.5.1 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| rtkrcv | EX 2.5.1 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`) de BASE1 en 7 s |
| rtkrcv | EX 2.5.1 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux (2 octets laissés par le client en tête de son fichier : `\r\n`), station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| rtkrcv | EX 2.5.1 | 1 | non | oui | liste | **non pris en charge par le client** | rtkrcv n'a pas de commande pour la liste |
| rtkrcv | EX 2.5.1 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| rtkrcv | EX 2.5.1 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP RTKLIB/EX_2.5.1`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| rtkrcv | EX 2.5.1 | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | EX 2.5.1 | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | EX 2.5.1 | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| ntripclient (BKG) | 1.51 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| ntripclient (BKG) | 1.51 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51` → `ICY 200 OK` ; 32 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 32 (attendu : BASE2, Lyon) |
| ntripclient (BKG) | 1.51 | 1 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51` → `SOURCETABLE 200 OK` ; liste reçue (3 lignes STR) |
| ntripclient (BKG) | 1.51 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 2 s après le retour (2 connexions du client) |
| ntripclient (BKG) | 1.51 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| ntripclient (BKG) | 1.51 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, avec `Authorization` → `ICY 200 OK` ; 32 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 32 (attendu : BASE2, Lyon) |
| ntripclient (BKG) | 1.51 | 1 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51` → `SOURCETABLE 200 OK` ; liste reçue (3 lignes STR) |
| ntripclient (BKG) | 1.51 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 3 s après le retour (2 connexions du client) |
| ntripclient (BKG) | 1.51 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| ntripclient (BKG) | 1.51 | 1 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| ntripclient (BKG) | 1.51 | 1 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| ntripclient (BKG) | 1.51 | 2 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| ntripclient (BKG) | 1.51 | 2 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA` → `HTTP/1.1 200 OK` ; 33 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 33 (attendu : BASE2, Lyon) |
| ntripclient (BKG) | 1.51 | 2 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK` ; liste reçue (3 lignes STR) |
| ntripclient (BKG) | 1.51 | 2 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 2 s après le retour (2 connexions du client) |
| ntripclient (BKG) | 1.51 | 2 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| ntripclient (BKG) | 1.51 | 2 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 33 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 33 (attendu : BASE2, Lyon) |
| ntripclient (BKG) | 1.51 | 2 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK` ; liste reçue (3 lignes STR) |
| ntripclient (BKG) | 1.51 | 2 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 2 s après le retour (2 connexions du client) |
| ntripclient (BKG) | 1.51 | 2 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP NtripClientPOSIX/1.51`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| ntripclient (BKG) | 1.51 | 2 | oui | non | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| ntripclient (BKG) | 1.51 | 2 | oui | oui | tous | **non pris en charge par le client** | ce client n'a pas de TLS |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `ICY 200 OK` ; 16 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | non | liste | **limite du client** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `SOURCETABLE 200 OK` ; le caster envoie la liste entière (vue sur le réseau), le client ne l'affiche pas |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `ICY 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | oui | liste | **limite du client** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `SOURCETABLE 200 OK` ; le caster envoie la liste entière (vue sur le réseau), le client ne l'affiche pas |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.1.9`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | non | point fixe | **OK** | 16 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | non | NEAR avec GGA | **OK** | 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | non | liste | **OK** | liste reçue (3 lignes STR) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | oui | point fixe | **OK** | 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | oui | NEAR avec GGA | **OK** | 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | oui | liste | **OK** | liste reçue (3 lignes STR) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | non | liste | **limite du client** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; le caster envoie la liste entière (vue sur le réseau), le client ne l'affiche pas |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | oui | liste | **limite du client** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; le caster envoie la liste entière (vue sur le réseau), le client ne l'affiche pas |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.1.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | non | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | non | NEAR avec GGA | **OK** | 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | non | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | oui | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | oui | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | oui | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `ICY 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 23 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | non | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `ICY 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `ICY 200 OK` ; 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | oui | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.2.9`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | non | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | non | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | non | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | oui | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | oui | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | oui | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 12 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.2.9`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | non | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | non | NEAR avec GGA | **OK** | 22 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 22 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | non | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | oui | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | oui | NEAR avec GGA | **OK** | 23 trames RTCM valides, 0 octet hors trame dans le flux (plus 6 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 23 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | oui | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 13 s après le retour (2 connexions du client) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `ICY 200 OK` ; 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `ICY 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | non | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `ICY 200 OK` ; 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `ICY 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 8 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | oui | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP pygnssutils/1.3.2`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | non | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | non | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | non | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | oui | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | oui | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 6 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | oui | liste | **OK** | liste reçue (4 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; liste reçue (8 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 5 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; liste reçue (10 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP pygnssutils/1.3.2`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | non | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | non | NEAR avec GGA | **OK** | 26 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 26 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | non | liste | **OK** | liste reçue (6 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | oui | point fixe | **OK** | 20 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | oui | NEAR avec GGA | **OK** | 25 trames RTCM valides, 0 octet hors trame dans le flux (plus 7 GGA que le client recopie lui-même dans son fichier), station(s) reçue(s) : BASE2 × 25 (attendu : BASE2, Lyon) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | oui | liste | **OK** | liste reçue (6 lignes STR) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est encore en marche, sans rien redemander) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| curl | 8.5.0 | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0` → `ICY 200 OK` ; 22 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) de BASE1 en 7 s |
| curl | 8.5.0 | 1 | non | non | tous | **non pris en charge par le client** | curl ne peut pas envoyer une GGA dans le flux (NTRIP 1) ; en NTRIP 2 elle part dans l'en-tête Ntrip-GGA |
| curl | 8.5.0 | 1 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP curl/8.5.0` → `SOURCETABLE 200 OK` ; liste reçue (6 lignes STR) |
| curl | 8.5.0 | 1 | non | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0`, avec `Authorization` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) de BASE1 en 7 s |
| curl | 8.5.0 | 1 | non | oui | tous | **non pris en charge par le client** | curl ne peut pas envoyer une GGA dans le flux (NTRIP 1) ; en NTRIP 2 elle part dans l'en-tête Ntrip-GGA |
| curl | 8.5.0 | 1 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP curl/8.5.0`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (5 lignes STR) |
| curl | 8.5.0 | 1 | non | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| curl | 8.5.0 | 1 | oui | non | point fixe | **OK** | 22 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) de BASE1 en 7 s |
| curl | 8.5.0 | 1 | oui | non | tous | **non pris en charge par le client** | curl ne peut pas envoyer une GGA dans le flux (NTRIP 1) ; en NTRIP 2 elle part dans l'en-tête Ntrip-GGA |
| curl | 8.5.0 | 1 | oui | non | liste | **OK** | liste reçue (5 lignes STR) |
| curl | 8.5.0 | 1 | oui | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 1 | oui | oui | point fixe | **OK** | 22 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) de BASE1 en 7 s |
| curl | 8.5.0 | 1 | oui | oui | tous | **non pris en charge par le client** | curl ne peut pas envoyer une GGA dans le flux (NTRIP 1) ; en NTRIP 2 elle part dans l'en-tête Ntrip-GGA |
| curl | 8.5.0 | 1 | oui | oui | liste | **OK** | liste reçue (5 lignes STR) |
| curl | 8.5.0 | 1 | oui | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 1 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| curl | 8.5.0 | 2 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| curl | 8.5.0 | 2 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA` → `HTTP/1.1 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| curl | 8.5.0 | 2 | non | non | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK` ; liste reçue (4 lignes STR) |
| curl | 8.5.0 | 2 | non | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 2 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; 22 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| curl | 8.5.0 | 2 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0`, en-tête `Ntrip-GGA`, avec `Authorization` → `HTTP/1.1 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| curl | 8.5.0 | 2 | non | oui | liste | **OK** | `GET / HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 200 OK` ; liste reçue (4 lignes STR) |
| curl | 8.5.0 | 2 | non | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 2 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| curl | 8.5.0 | 2 | oui | non | point fixe | **OK** | 23 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| curl | 8.5.0 | 2 | oui | non | NEAR avec GGA | **OK** | 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| curl | 8.5.0 | 2 | oui | non | liste | **OK** | liste reçue (4 lignes STR) |
| curl | 8.5.0 | 2 | oui | non | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 2 | oui | oui | point fixe | **OK** | 22 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| curl | 8.5.0 | 2 | oui | oui | NEAR avec GGA | **OK** | 29 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 29 (attendu : BASE2, Lyon) |
| curl | 8.5.0 | 2 | oui | oui | liste | **OK** | liste reçue (4 lignes STR) |
| curl | 8.5.0 | 2 | oui | oui | reconnexion | **limite du client** | source coupée 8 s puis revenue : le caster ferme le rover à la coupure ; le client ne reprend pas le flux seul (1 connexion(s) en tout ; 50 s après le retour il est arrêté, code 0) |
| curl | 8.5.0 | 2 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 1 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| client NTRIP 1 brut | essais | 1 | non | non | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP essai-brut/1.0` → `ICY 200 OK` ; 22 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| client NTRIP 1 brut | essais | 1 | non | non | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP essai-brut/1.0` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| client NTRIP 1 brut | essais | 1 | non | non | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP essai-brut/1.0` → `SOURCETABLE 200 OK` ; liste reçue (3 lignes STR) |
| client NTRIP 1 brut | essais | 1 | non | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 1 s après le retour (5 connexions du client) |
| client NTRIP 1 brut | essais | 1 | non | oui | point fixe | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP essai-brut/1.0`, avec `Authorization` → `ICY 200 OK` ; 23 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| client NTRIP 1 brut | essais | 1 | non | oui | NEAR avec GGA | **OK** | `GET /NEAR HTTP/1.0`, agent `NTRIP essai-brut/1.0`, avec `Authorization` → `ICY 200 OK` ; 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| client NTRIP 1 brut | essais | 1 | non | oui | liste | **OK** | `GET / HTTP/1.0`, agent `NTRIP essai-brut/1.0`, avec `Authorization` → `SOURCETABLE 200 OK` ; liste reçue (4 lignes STR) |
| client NTRIP 1 brut | essais | 1 | non | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 1 s après le retour (5 connexions du client) |
| client NTRIP 1 brut | essais | 1 | non | oui | mot de passe faux | **OK** | `GET /BASE1 HTTP/1.0`, agent `NTRIP essai-brut/1.0`, avec `Authorization` → `HTTP/1.1 401 Unauthorized` ; 0 trame reçue, refus 401 vu sur le réseau (attendu : refus 401, aucune trame) |
| client NTRIP 1 brut | essais | 1 | oui | non | point fixe | **OK** | 23 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| client NTRIP 1 brut | essais | 1 | oui | non | NEAR avec GGA | **OK** | 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| client NTRIP 1 brut | essais | 1 | oui | non | liste | **OK** | liste reçue (3 lignes STR) |
| client NTRIP 1 brut | essais | 1 | oui | non | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 1 s après le retour (5 connexions du client) |
| client NTRIP 1 brut | essais | 1 | oui | oui | point fixe | **OK** | 19 trames RTCM valides, 0 octet hors trame dans le flux de BASE1 en 7 s |
| client NTRIP 1 brut | essais | 1 | oui | oui | NEAR avec GGA | **OK** | 30 trames RTCM valides, 0 octet hors trame dans le flux, station(s) reçue(s) : BASE2 × 30 (attendu : BASE2, Lyon) |
| client NTRIP 1 brut | essais | 1 | oui | oui | liste | **OK** | liste reçue (3 lignes STR) |
| client NTRIP 1 brut | essais | 1 | oui | oui | reconnexion | **OK** | source coupée 8 s puis revenue : le client se reconnecte seul, flux repris 1 s après le retour (5 connexions du client) |
| client NTRIP 1 brut | essais | 1 | oui | oui | mot de passe faux | **OK** | 0 trame reçue, 4 refus d'identifiants au journal du caster pour le point de montage de cet essai (attendu : refus 401, aucune trame) |
| client NTRIP 1 brut | essais | 2 | non | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| client NTRIP 1 brut | essais | 2 | non | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| client NTRIP 1 brut | essais | 2 | oui | non | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| client NTRIP 1 brut | essais | 2 | oui | oui | tous | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |

## 4. Sources (bases)

| Logiciel | Version | NTRIP | Cas | Verdict | Observé |
|---|---|---|---|---|---|
| str2str (source) | 2.4.2 p13 | 1 | source acceptée et relayée | **OK** | `SOURCE *** S01`, agent `NTRIP RTKLIB/2.4.2` → `ICY 200 OK` ; un rover témoin reçoit ses trames |
| str2str (source) | 2.4.2 p13 | 1 | lien coupé, la source reste en marche | **OK** | la source se reconnecte seule, flux repris 12 s après la coupure (1 connexion(s) de plus) |
| str2str (source) | 2.4.2 p13 | 1 | source arrêtée puis relancée | **OK** | point de montage libéré à l'arrêt, repris par la source relancée, flux 1 s après |
| str2str (source) | 2.4.2 p13 | 2 | tous | **non pris en charge par le client** | str2str n'a que `ntrips://` (NTRIP 1, `SOURCE`) : aucune option pour une source NTRIP 2 |
| str2str (source) | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | source acceptée et relayée | **OK** | `SOURCE *** S03`, agent `NTRIP RTKLIB/2.4.3` → `ICY 200 OK` ; un rover témoin reçoit ses trames |
| str2str (source) | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | lien coupé, la source reste en marche | **OK** | la source se reconnecte seule, flux repris 11 s après la coupure (1 connexion(s) de plus) |
| str2str (source) | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | source arrêtée puis relancée | **OK** | point de montage libéré à l'arrêt, repris par la source relancée, flux 1 s après |
| str2str (source) | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | tous | **non pris en charge par le client** | str2str n'a que `ntrips://` (NTRIP 1, `SOURCE`) : aucune option pour une source NTRIP 2 |
| str2str (source) | EX 2.5.1 | 1 | source acceptée et relayée | **OK** | `SOURCE *** S04`, agent `NTRIP RTKLIB/EX_2.5.1` → `ICY 200 OK` ; un rover témoin reçoit ses trames |
| str2str (source) | EX 2.5.1 | 1 | lien coupé, la source reste en marche | **OK** | la source se reconnecte seule, flux repris 12 s après la coupure (1 connexion(s) de plus) |
| str2str (source) | EX 2.5.1 | 1 | source arrêtée puis relancée | **OK** | point de montage libéré à l'arrêt, repris par la source relancée, flux 1 s après |
| str2str (source) | EX 2.5.1 | 2 | tous | **non pris en charge par le client** | str2str n'a que `ntrips://` (NTRIP 1, `SOURCE`) : aucune option pour une source NTRIP 2 |
| curl (source) | 8.5.0 | 2 | source acceptée et relayée | **OK** | `POST /S02 HTTP/1.1`, agent `NTRIP curl-source`, `Ntrip-Version: Ntrip/2.0`, `Transfer-Encoding: chunked`, avec `Authorization` → `HTTP/1.1 200 OK` ; un rover témoin reçoit ses trames |
| curl (source) | 8.5.0 | 2 | lien coupé, la source reste en marche | **limite du client** | la source ne revient pas seule en 45 s (arrêtée) |
| curl (source) | 8.5.0 | 2 | source arrêtée puis relancée | **OK** | point de montage libéré à l'arrêt, repris par la source relancée, flux 1 s après |

## 5. Redirections 302 et 307 : qui les suit ?

Un faux caster de secours répond `302` ou `307` avec `Location:` vers le vrai caster (même machine, autre port, chemin `/BASE1?jeton=…`). On regarde pendant 30 s si le client arrive au vrai caster et reçoit le flux.

| Client | Version | NTRIP | TLS | Code | Verdict | Observé |
|---|---|---|---|---|---|---|
| str2str | 2.4.2 p13 | 1 | non | 302 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| str2str | 2.4.2 p13 | 1 | non | 307 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| str2str | 2.4.2 p13 | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.2 p13 | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.2 p13 | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | 302 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.2 s), jamais au caster visé |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | 307 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.2 s), jamais au caster visé |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 1 | non | 302 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.2 s), jamais au caster visé |
| str2str | EX 2.5.1 | 1 | non | 307 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 10.2 s), jamais au caster visé |
| str2str | EX 2.5.1 | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| str2str | EX 2.5.1 | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| str2str | EX 2.5.1 | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 1 | non | 302 | **ne suit pas : boucle** | 4 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| rtkrcv | 2.4.2 p13 | 1 | non | 307 | **ne suit pas : boucle** | 4 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| rtkrcv | 2.4.2 p13 | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.2 p13 | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.2 p13 | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | 302 | **client en panne** | le client n'a ouvert aucune connexion |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | non | 307 | **client en panne** | le client n'a ouvert aucune connexion |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | 2.4.3 b34 (paquet Ubuntu 2.4.3.b34+dfsg-1build2) | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 1 | non | 302 | **ne suit pas : boucle** | 4 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| rtkrcv | EX 2.5.1 | 1 | non | 307 | **ne suit pas : boucle** | 4 demandes au faux secours en 30 s (une toutes les 10.0 s), jamais au caster visé |
| rtkrcv | EX 2.5.1 | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| rtkrcv | EX 2.5.1 | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| rtkrcv | EX 2.5.1 | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| ntripclient (BKG) | 1.51 | 1 | non | 302 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 12.0 s), jamais au caster visé |
| ntripclient (BKG) | 1.51 | 1 | non | 307 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 12.0 s), jamais au caster visé |
| ntripclient (BKG) | 1.51 | 1 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| ntripclient (BKG) | 1.51 | 2 | non | 302 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 12.0 s), jamais au caster visé |
| ntripclient (BKG) | 1.51 | 2 | non | 307 | **ne suit pas : boucle** | 3 demandes au faux secours en 30 s (une toutes les 12.0 s), jamais au caster visé |
| ntripclient (BKG) | 1.51 | 2 | oui | 302 | **non pris en charge par le client** | ce client n'a pas de TLS |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 1 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.1.9 | 2 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 1 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.2.9 | 2 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 1 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| gnssntripclient (pygnssutils) | 1.3.2 | 2 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 1 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 1 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 1 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 1 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 2 | non | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 2 | non | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 2 | oui | 302 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| curl | 8.5.0 | 2 | oui | 307 | **ne suit pas : abandonne** | 1 demande(s) au faux secours, puis le client s'arrête (code 0) |
| client NTRIP 1 brut | essais | 1 | non | 302 | **ne suit pas : boucle** | 15 demandes au faux secours en 30 s (une toutes les 2.0 s), jamais au caster visé |
| client NTRIP 1 brut | essais | 1 | non | 307 | **ne suit pas : boucle** | 15 demandes au faux secours en 30 s (une toutes les 2.0 s), jamais au caster visé |
| client NTRIP 1 brut | essais | 1 | oui | 302 | **ne suit pas : boucle** | 15 demandes au faux secours en 30 s (une toutes les 2.0 s), jamais au caster visé |
| client NTRIP 1 brut | essais | 1 | oui | 307 | **ne suit pas : boucle** | 15 demandes au faux secours en 30 s (une toutes les 2.0 s), jamais au caster visé |
| client NTRIP 1 brut | essais | 2 | non | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| client NTRIP 1 brut | essais | 2 | oui | 302 | **non pris en charge par le client** | ce client ne parle pas NTRIP 2 |
| curl -L | 8.5.0 | 1 | non | 302 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0097 HTTP/1.1`, agent `NTRIP curl/8.5.0` → `ICY 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 1 | non | 307 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0098 HTTP/1.1`, agent `NTRIP curl/8.5.0` → `ICY 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 1 | oui | 302 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0099 HTTP/1.1`, agent `NTRIP curl/8.5.0` → `ICY 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 1 | oui | 307 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux (14 octets laissés par le client en tête de son fichier : `ICY 200 OK\r\n\r\n`) du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0100 HTTP/1.1`, agent `NTRIP curl/8.5.0` → `ICY 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 2 | non | 302 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0101 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 2 | non | 307 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0102 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 2 | oui | 302 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0103 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
| curl -L | 8.5.0 | 2 | oui | 307 | **suit** | 1 demande(s) au faux secours, puis 96 trames RTCM valides, 0 octet hors trame dans le flux du caster visé ; au nouveau caster : `GET /BASE1?jeton=essai0104 HTTP/1.1`, agent `NTRIP curl/8.5.0`, `Ntrip-Version: Ntrip/2.0` → `HTTP/1.1 200 OK`, identifiants non renvoyés, jeton de l'adresse gardé |
