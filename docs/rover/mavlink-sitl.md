# MAVLink avec ArduCopter simulé

`rover-core` parle déjà MAVLink (`espace-rover/rover-core/src/mavlink.rs`) : les corrections
partent en `GPS_RTCM_DATA`, par fragments de 180 octets, et la position revient en
`GPS_RAW_INT`. L'essai unitaire `fragments_rtcm` vérifie la taille, la séquence et le
fragment vide de fin quand la trame est un multiple de 180 octets.

Le workflow `.github/workflows/mavlink-sitl.yml` est lancé à la main. Il ne part pas
tout seul sur une pull request, pour ne pas consommer les minutes d'Actions. Il épingle
ArduCopter `Copter-4.6.2`. Il n'a pas été exécuté depuis cette machine.

## Ce que l'essai complet doit montrer

1. Le pilote simulé reçoit les fragments RTCM (180 octets, numéro de séquence).
2. Sa position revient en GGA vers le caster.
3. La base conseillée change quand le profil `drone` se déplace.

Les corrections viennent de `gnss-sim` et du caster de l'essai de bout en bout.
Rien de tout cela n'a été lancé ici.

## Avec un vrai drone

Pas sans l'accord du propriétaire. Il resterait à vérifier :

- le câble ou le lien radio vers le contrôleur de vol, et le bon port série ;
- que le firmware accepte `GPS_RTCM_DATA` (ArduPilot, pas un autre dialecte) ;
- la cadence des GGA renvoyées au caster (une toutes les 10 s, pas plus d'une par seconde) ;
- le changement de base en vol, sur une zone réelle, avec une personne qui peut reprendre
  la main ;
- l'arrêt propre : plus aucune correction envoyée quand le rover s'arrête.
