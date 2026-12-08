# Charge et endurance du caster, vu de l'extérieur

Essais extérieurs (mission du 05/12/2026). Le caster est construit depuis `main` et employé
comme une boîte noire sur `127.0.0.1`. Rien n'a été lu ni changé dans `src/`. Le générateur de
charge (`chargeur.c`) est écrit pour ces essais.

- Paliers (§ 2 et 3) : code du caster au commit `0036a6c` (05/12/2026).
- Endurance (§ 4 et 5) : code du caster au commit `4b24487` (06/12/2026), plus récent (modules
  WebAssembly, éteints par défaut, et retouches de NEAR entre les deux).

Ce fichier est écrit par `python3 essais/exterieurs/charge.py rapport` : le § 1 vient de
`charge.entete.md`, les tableaux des § 2 à 5 viennent des relevés de `resultats/`.

## 1. À retenir

- **Nombre maximal de rovers essayé : 10 000, avec 500 sources. Le caster les sert tous, sans
  une trame perdue, sans coupure et sans refus**, avec 16 % d'un cœur et 32 Mo de mémoire.
  Aucune limite n'a été atteinte : le plafond réel est au-delà de ce que cette machine d'essai
  peut ouvrir (20 000 fichiers ouverts par processus).
- **Délai entre la source et le rover** à 10 000 rovers : 0,55 ms pour la moitié des trames,
  0,95 ms pour 95 %, 1,4 ms pour 99 %. Il contient le temps passé dans le générateur lui-même :
  c'est une borne haute. Sur un vrai réseau, le délai du réseau s'y ajoute et le domine.
- **Mémoire** : 7,4 Mo à vide, puis environ 2,5 ko par rover (10 Mo à 1 000 rovers, 32 Mo à
  10 000).
- **Simulation d'un Raspberry Pi 4** (caster bridé à 25 % d'un cœur et 1 Gio) : mêmes résultats
  jusqu'à 10 000 rovers, sans perte. À 10 000 rovers le bridage retient parfois le caster : le
  délai de 99 % des trames reste à 1,35 ms en régime normal, avec des pointes à 65 ms (pire
  trame : 119 ms). **Ce n'est pas une mesure sur un Pi** : voir « Simulation » plus bas.
- **Endurance à 1 000 rovers**, connexions et déconnexions en continu : **13 h 17 sans une
  trame perdue, sans coupure ni refus**, caster normal comme caster bridé (§ 4 et 5, tableau
  heure par heure). La mémoire reste plate (environ 10 Mo) : pas de fuite visible.
- **Les 24 h prévues n'ont pas pu être faites.** La machine d'essai est une machine louée dans
  le nuage : elle a redémarré quatre fois et chaque redémarrage arrête l'essai. Les quatre
  essais arrêtés (1 h 47, 2 h 45, 53 min, puis 13 h 17) n'ont **jamais** perdu une trame. Les
  trois premiers sont gardés dans `resultats/interrompu-*` (non versés dans Git) ; le dernier,
  le plus long, est celui des tableaux. Pour avoir 24 h, il faut une machine qui ne redémarre
  pas (par exemple le Pi d'essai, avec l'accord du propriétaire).

### Ce qui est simulé

- **Sources** : `B0001`, `B0002`… réparties sur une grille couvrant la France. Chacune envoie
  un lot de 450 octets par seconde (trois trames RTCM de remplissage au CRC juste, plus une
  trame d'horodatage de type 4095).
- **Rovers** : 80 % sur un point de montage fixe (répartis également entre les sources), 20 %
  sur `NEAR` avec une GGA toutes les 10 s ; 70 % en NTRIP 1, 30 % en NTRIP 2. En clair, sans
  compte (réglages par défaut du caster).
- **Mesures** : chaque rover vérifie le CRC de toutes les trames, lit l'heure d'envoi dans la
  trame d'horodatage (délai), et suit le numéro d'ordre de sa source (un numéro manquant est
  une trame perdue ; un numéro répété ou qui recule est compté « en désordre »). Une trame au
  CRC faux compte une fois, quel que soit le nombre d'octets sautés pour la retrouver. Une
  source dont le lot précédent n'est pas encore parti (le caster ne la lit plus) saute le lot :
  il est compté « non envoyé », et les rovers voient le trou comme une perte. Le processeur et
  la mémoire du caster sont lus dans `/proc`.
- **Délais des tableaux** : chaque relevé (5 s pour les paliers, 1 min pour l'endurance) donne
  ses centiles ; le tableau en montre la médiane, et la colonne « Pire 99 % » le plus mauvais
  relevé. Le « 99 % » n'est donc pas le 99 % exact sur toute la durée.
- **Endurance** : chaque rover reste connecté un temps tiré au hasard (120 s en moyenne), part,
  puis revient dans les 2 s : environ 8 arrivées et 8 départs par seconde, 700 000 connexions en
  24 h.

### Simulation d'un Raspberry Pi 4 : ce qu'elle vaut

- Le caster n'emploie qu'un fil d'exécution (vu dans `/proc`). Il est placé dans un groupe de
  contrôle (cgroup) limité à **25 % d'un cœur** de la machine d'essai (Xeon à 2,1 GHz pour les
  paliers, à 2,3 GHz pour l'endurance) et à **1 Gio** de mémoire. Hypothèse retenue : un cœur de Pi 4 (Cortex-A72 à 1,5 GHz) vaut à peu
  près un quart d'un cœur de ce Xeon pour ce genre de travail. **Cette proportion est une
  estimation, pas une mesure.**
- Ce que la simulation ne reproduit pas : le processeur ARM lui-même (caches, chiffrement sans
  instructions AES), la carte SD, le réseau du Pi, la chauffe. Le générateur de charge, lui,
  n'est pas bridé.
- Le bridage se fait par périodes de 10 ms : quand le caster a consommé sa part, il est mis en
  pause jusqu'à la période suivante. Un vrai Pi ne fait pas ces pauses ; les pointes de délai
  du tableau bridé viennent d'elles.
- Seule une mesure sur le Pi lui-même (machine le serveur d'essai) tranchera ; elle demande l'accord du
  propriétaire et n'a pas été faite.

### Limites de la méthode

- Tout est sur une seule machine : le générateur et le caster se partagent 4 cœurs ; pas de
  vrai réseau (ni pertes, ni latence, ni débit limité).
- TLS n'est pas dans ces paliers (le générateur ne parle qu'en clair) ; le coût de TLS par
  rover reste à mesurer.
- Rovers sans compte : avec `rover_auth_file`, chaque connexion coûte un calcul d'empreinte en
  plus ; non mesuré ici.
- Une perte juste avant la déconnexion d'un rover, ou juste à sa connexion (le premier numéro
  reçu sert de point de départ), ne se voit pas.
- Les paliers des § 2 et 3 et l'endurance datent d'avant la mesure des lots non envoyés et du
  désordre (marqués « — » ou « non mesurés ») ; les prochains relevés les auront.
- Pendant l'endurance des tableaux (07 et 08/12), rien d'autre ne tournait sur la machine que les
  deux casters et leurs générateurs.
