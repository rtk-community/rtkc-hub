# Mise à jour du serveur d'essai (Hub de RTK Community)

Le serveur d'essai fait tourner 1143785 (déployé le 2/11 vers 15 h). Cette mise à jour apporte la migration
**0031** (repère des bases, antenne réelle, levés absolus) et des changements de fond du moteur :

- **repère** : les solutions PPP (IGS20 ≈ ITRF2020) sont exprimées dans le repère des coordonnées
  des bases (ETRF2000 / RGF93 v2b par défaut) avant toute comparaison. Avant ce correctif, une base
  ETRF2000 paraissait déplacée d'environ 1 m dès que le SSR était actif ;
- **ANTEX** : `data/antex/igs20.atx` téléchargé s'il manque ; tous les `*.atx` du dossier chargés ;
- **comptes SSR réservés**, sourcetable lue sans identifiant ;
- Monitoring, levé absolu, interface anglaise, thème, page Aide (`/aide`, `/help`).

Le caster n'est pas modifié : seuls les services Rust redémarrent (quelques secondes).

## Avant

1. Si le SSR du hub est actif : **désactiver le suivi PPP des bases** ou la rétrogradation
   automatique (Bases › Modération › Surveillance automatique) jusqu'à la fin de la mise à jour.
2. Réglages dans `.env` :
   - `REF_FRAME` : `ETRF2000` (défaut, réseau Centipède) ; `ITRF2020` seulement si les
     coordonnées des bases sont en ITRF ;
   - `SSR_RESERVED_ACCOUNTS` : comptes NTRIP d'**autres machines** que le hub ne doit jamais
     utiliser (séparés par des virgules). Ne pas y mettre le compte du hub lui-même.

## Mise à jour

```sh
cd ~/rtkc-hub && git pull && sudo ./deploy/update.sh
```

`update.sh` crée `data/surveys` (levés), télécharge `igs20.atx` si besoin et applique la migration.

## Après

1. `docker compose ps` : tous les services `running` ;
   `docker compose exec -T db psql -U hub -d hub -tAc "SELECT max(version) FROM _sqlx_migrations"`
   doit rendre `31`.
2. `docker compose logs --since 5m ppp | grep -i antex` : `ANTEX … igs20.atx chargé` (et les
   calibrations individuelles éventuelles).
3. Alertes `ppp:offset:*` ouvertes avant la mise à jour : à relire (souvent dues à l'écart de
   repère) ; réactiver ensuite le suivi PPP ou la rétrogradation automatique.
4. STN : fiche › **Position absolue** : antenne réelle (nom ANTEX de la calibration NGS déposée
   dans `data/antex/`), hauteur de l'ARP, puis **Lancer un levé absolu** (24 h).
5. Back-office : bouton **Aide** ; **EN** pour l'anglais ; ◐ pour le thème.

## Retour arrière

`git checkout 1143785 && sudo ./deploy/update.sh`. La migration 0031 n'ajoute que des colonnes et
une table : l'ancienne version les ignore ; seule la fonction `base_antenna()` est remplacée
(sans effet tant qu'aucune antenne réelle n'est déclarée).
