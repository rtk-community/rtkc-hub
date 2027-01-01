# Guides pour l'installateur

Ces guides sont écrits pour la personne qui **installe** le hub ou une Station, sans être
développeur. Un guide par sujet. Chaque guide dit ce qui est **éteint par défaut** : rien de ce qui
y est listé ne s'allume tout seul.

Les mots qui reviennent :

- le **hub** est le serveur central : il reçoit les flux des bases, les redistribue aux rovers et
  les surveille ;
- le **caster** est la partie du hub qui reçoit et redistribue les flux (langage **NTRIP**) ;
- le **back-office** est l'écran du hub, dans le navigateur ;
- la **Station** est le logiciel de la base GNSS, sur un Raspberry Pi à côté du récepteur ;
- un **rover** est l'appareil qui se déplace (canne de levé, tracteur, drone) et reçoit les
  corrections.

Les adresses et noms de ces guides sont des exemples (`exemple.fr`, `192.0.2.10`) : remplacez-les
par les vôtres. Aucun mot de passe n'y figure.

## Installer le hub

| Guide | Pour qui |
| --- | --- |
| [Hub sur un serveur loué (VPS)](installer-hub-vps.md) | vous louez une machine virtuelle chez un hébergeur ; c'est le choix recommandé par le dépôt |
| [Hub sur un serveur dédié](installer-hub-serveur-dedie.md) | vous louez une machine physique entière ; ce qui change par rapport au VPS |
| [Hub à la maison](installer-hub-maison.md) | un PC chez vous, derrière votre box |

## Après l’installation

| Guide | Ce que c'est |
| --- | --- |
| [Installer le VBS (station virtuelle)](installer-vbs.md) | une base virtuelle calculée près de chaque rover ; le moteur de calcul, extérieur, s'installe avec le hub, éteint, et s'allume d'un clic |
| [Open-Meteo, la météo du hub](installer-open-meteo.md) | pression, température et humidité près des bases : inclus, éteint d'origine, s'allume d'un clic |
| [Reprendre des bases](reprise-bases.md) | conserver les accès NTRIP déjà distribués, avec aperçu avant confirmation |

## Installer une Station

| Guide | Pour qui |
| --- | --- |
| Station sur Raspberry Pi | vous installez une base GNSS, neuve ou à la place de RTKBase |
| Sauvegarder la Station | position corrigée, antenne, point de montage : copie chiffrée sur PC, Google Drive ou OneDrive |

## Les fonctions, une par une

| Guide | Ce que c'est |
| --- | --- |
| [Comptes des rovers](fonction-comptes-rovers.md) | réserver l'accès aux corrections à des utilisateurs connus |
| [Page d'état publique](fonction-page-etat-publique.md) | une page publique qui montre l'état des bases, avec l'accord de chaque propriétaire |
| [Météo GNSS](fonction-meteo-gnss.md) | délais troposphériques (SINEX-TRO), contrôle avec une station EPN, ionosphère (ROTI et Kp) |
| Antennes de l'IGS | la Station télécharge la liste officielle des antennes |
| Station : mode simple et mode pro | un seul programme, deux modes |
| Contrôle croisé des récepteurs | plusieurs récepteurs sur une même antenne, comparés entre eux |

## Pour aller plus loin

- Le manuel complet : [`docs/manuel/fr/manuel.md`](../manuel/fr/manuel.md) (aussi dans le
  back-office, bouton **Aide**).
- Le guide de la personne qui surveille le hub au quotidien :
  [`docs/manuel/fr/guide-proprietaire.md`](../manuel/fr/guide-proprietaire.md).
- L'exploitation du hub (comptes, sauvegardes, tunnel) : [`docs/exploitation.md`](../exploitation.md).

Source : `AGENTS.md` § 1, `docs/manuel/fr/guide-proprietaire.md`.
