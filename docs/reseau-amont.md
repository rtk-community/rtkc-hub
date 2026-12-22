<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Brancher un réseau amont (facultatif)

Une installation neuve ne se relie à **aucun** caster extérieur : le hub et son caster
fonctionnent seuls, avec vos propres bases. Vous pouvez, si vous le souhaitez, les relier à un
réseau existant (par exemple un réseau communautaire de bases RTK). Respectez alors les
conditions d'usage de ce réseau : citation de la source, usage permis des données, nombre de
connexions.

Dans les exemples, `caster.exemple.org` est un hôte fictif : remplacez-le par l'adresse du
caster amont que vous avez le droit d'utiliser.

## 1. Proposer les bases du réseau amont aux rovers (caster en mode proxy)

Dans `deploy/caster/caster.yaml`, décommentez la section `proxy` et donnez l'hôte amont :

```yaml
proxy:
  - table_refresh_delay: 600
    host:                caster.exemple.org
    port:                2101
```

Si le caster amont demande un compte, ajoutez une ligne `hôte:utilisateur:mot_de_passe` dans
`deploy/caster/host.auth`, par exemple `caster.exemple.org:utilisateur:motdepasse`. Ce fichier
reste sur votre machine : ne le publiez jamais avec un vrai mot de passe.

Puis redémarrez le caster : `docker compose up -d caster`. La table des sources du caster
fusionne alors vos bases et celles du réseau amont ; un flux amont n'est ouvert que lorsqu'un
rover le demande.

## 2. Suivre des bases du réseau amont dans le hub (banc d'essai)

Le hub peut suivre la qualité de quelques bases lues directement sur le caster amont. Dans
`.env` :

```sh
UPSTREAM_HOST=caster.exemple.org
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

Recommentez la section `proxy`, videz `UPSTREAM_HOST` et les lignes `BENCH_*`, puis redémarrez
(`docker compose up -d`).
