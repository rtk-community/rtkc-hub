<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Quelle Station va avec quel hub

*[English version](compatibilite.en.md)*

**En bref.** Mettez à jour le hub d'abord, les Stations ensuite. D'après le
[contrat d'appairage](contrat-api/20-appairage.md), une Station déjà reliée le reste ; la mise à
jour d'un hub qui a une Station reliée n'a pas encore été essayée.

Le tableau ne donne comme essayé que ce qui l'a vraiment été. « Non essayé » ne veut pas dire « ne
marche pas » : personne ne l'a vérifié.

## Couples essayés

| Station | Hub | Essai | Résultat |
| --- | --- | --- | --- |
| 1.0.0-rc.2, publiée | 1.0.0-rc.1 en préparation, code du 27/12/2026 (`70296c7f`) | Essayé le 27/12/2026 avec [`verif_station_chaine.py`](../c/rtkc-hub/tools/verif_station_chaine.py), lancé à la main et adapté aux textes de la rc.2 | La Station se relie. Ses corrections arrivent au rover sans changement. Elle continue d'émettre quand le hub s'arrête, puis le retrouve seule. L'installation d'une mise à jour proposée par le hub n'a pas pu être essayée. |
| 1.0.0-rc.3 en préparation, pas encore publiée | 1.0.0-rc.1 en préparation, code du 27/12/2026 (`70296c7f`) | Essayé à la main le 27/12/2026, en suivant le [contrat d'appairage](contrat-api/20-appairage.md) | La Station se relie et ses corrections arrivent à un client du caster. Rien d'autre n'a été essayé. |
| 1.0.0-rc.1, publiée | 1.0.0-rc.1 en préparation | Non essayé | — |
| 1.0.0-rc.2 ou plus récente | hub installé depuis `main` avant le 27/12/2026 | Non essayé | — |

Ces essais ont tourné sur un PC x86, avec un récepteur simulé, sans Docker. **Aucun couple n'a été
essayé** avec un vrai récepteur, sur un Raspberry Pi ou pendant plusieurs jours.

## Dans quel ordre mettre à jour

1. **Le hub.** `sudo ./deploy/update.sh` sauvegarde la base de données, puis installe la version
   ([détails](exploitation.md#mises-à-jour)). Vigie dit d'avance si les rovers seront déconnectés.
2. **Un contrôle.** Dans Vigie, vérifiez que vos bases diffusent de nouveau.
3. **Une seule Station.** Vérifiez qu'elle diffuse et que le hub la voit.
4. **Les autres Stations**, quand vous le voulez. Rien n'oblige à le faire le même jour.

Pourquoi le hub d'abord : il continue de servir les Stations plus anciennes, alors qu'une Station
récente peut demander une fonction qu'un hub plus ancien n'a pas.

## Quand l'un des deux est plus ancien

Ni la Station ni le hub ne refuse l'autre à cause de son numéro de version. Les corrections passent
par NTRIP, avec le nom et le mot de passe de la base : ce chemin ne dépend pas des versions.

Au moment de se relier, la Station peut écrire « Un serveur répond à cette adresse, mais ce n'est
pas un RTKC Hub (ou sa version est trop ancienne) ». Vérifiez d'abord l'adresse et le port, puis
mettez le hub à jour.

**La Station est plus ancienne que le hub.**

- Elle garde ce qu'elle savait faire. Tant que l'API reste en version 1, le hub ajoute des
  fonctions sans en retirer. Une version 2 serait servie en même temps que la version 1 pendant
  au moins 6 mois ([contrat, document 1](contrat-api/01-version.md)).
- Elle n'a pas les fonctions nouvelles.
- La Station 1.0.0-rc.2 affiche encore un code au moment de se relier. Pour une nouvelle base, vous
  n'avez pas à le saisir dans le hub. Sa demande expire après 10 minutes sans réponse. Avec une
  Station plus récente, elle attend 7 jours et se prolonge toute seule.

**Le hub est plus ancien que la Station.** Ce cas n'a pas été essayé. Ce que prévoit le contrat :

- la Station peut demander de comparer un code au moment de se relier ;
- les fonctions que ce hub ne connaît pas manquent, sans arrêter les corrections ;
- mettre le hub à jour suffit, sans relier de nouveau la Station.

## Revenir en arrière

- **Hub.** Un hub plus ancien refuse une base de données déjà passée à une version plus récente. Il
  faut remettre une sauvegarde faite avant la mise à jour
  ([restauration](exploitation/restauration.md)).
- **Station.** Suivez la documentation de
  [son dépôt](https://github.com/rtk-community/rtkc-station). Son retour en arrière n'a pas été
  essayé avec un hub relié.

## Signaler un couple qui marche, ou pas

Ouvrez une issue avec les deux versions : Système › Mises à jour dans Vigie pour le hub, Système ›
Mises à jour dans la page de la Station. N'y mettez ni mot de passe, ni clé, ni jeton.
