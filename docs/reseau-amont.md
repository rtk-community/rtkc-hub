<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Brancher un réseau amont (facultatif)

Une installation neuve ne se relie à **aucun** caster extérieur : le hub et son caster
fonctionnent seuls, avec vos propres bases. Vous pouvez, si vous le souhaitez, les relier à un
réseau existant (par exemple un réseau communautaire de bases RTK). Respectez alors les
conditions d'usage de ce réseau : citation de la source, usage permis des données, nombre de
connexions.

## 1. Relayer un point de montage pour les rovers

**La section `proxy` est lue et vérifiée, mais reste sans effet.** Le caster ne fusionne
pas les tables de sources et n'ouvre aucun flux à la demande avec cette section.
Une configuration qui la contient peut réussir `--check`. Avant une migration, contrôlez
le fichier hors ligne avec `caster -c FICHIER --check-migration`. Une liste `proxy` non vide
bloque ce contrôle. Voir le [guide de migration du Hub](../tools/migration-caster/README.md).

Pour relayer un flux précis, ajoutez une entrée `relay` dans `deploy/caster/caster.yaml`
en dehors du bloc géré par le hub. Indiquez l'hôte autorisé dans `host`, le port dans
`port`, le point de montage distant dans `mountpoint` et un nom local unique dans
`local_mountpoint`. Chaque relais ouvre sa propre connexion sans attendre de rover.

Si le flux demande des identifiants, utilisez `credentials_file` et rendez le fichier
accessible au caster dans le conteneur. Le relais ne consulte pas `host.auth` pour ce compte.
Consultez le [guide des relais](../caster/docs/extensions/relais-amont.md) avant de
recharger le caster.

## 2. Suivre des bases du réseau amont dans le hub (banc d'essai)

Le hub peut suivre directement la qualité de quelques bases, indépendamment de `relay`.
Dans `.env`, renseignez `UPSTREAM_HOST` avec l'hôte autorisé et adaptez le port et les
points de montage à votre banc.

```sh
UPSTREAM_HOST=
UPSTREAM_PORT=2101
BENCH_NAME=BANC
BENCH_MOUNTS_DECLARED=
BENCH_MOUNTS_HIDDEN=BASE1,BASE2
```

`BENCH_MOUNTS_HIDDEN` liste les points de montage lus sur le caster amont ;
`BENCH_MOUNTS_DECLARED` ceux déjà proposés par votre propre caster. Ces bases sont créées au
premier démarrage du hub (`docker compose up -d backoffice`). Ensuite, elles se règlent dans Vigie : une
base coupée ou sortie du banc le reste après un redémarrage. Laissez ces lignes vides si vous n'avez
pas de banc d'essai : le hub n'ouvre alors aucune connexion amont.

## 3. Revenir à une installation sans amont

Retirez les relais de `relay` et rechargez le caster. Désactivez les bases du banc dans
Vigie et videz `UPSTREAM_HOST` et les lignes `BENCH_*` avant de redémarrer le hub.
