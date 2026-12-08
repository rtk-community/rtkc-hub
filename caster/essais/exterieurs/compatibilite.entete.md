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
