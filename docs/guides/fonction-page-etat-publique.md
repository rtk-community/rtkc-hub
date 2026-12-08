# Fonction : page d'état publique des points de montage

Une page web **publique**, sans connexion, qui montre l'état des bases du réseau : en ligne ou
non, depuis quand, quel débit, quels messages. Elle sert aux utilisateurs pour savoir si une base
marche avant de partir sur le terrain.

**Elle est éteinte par défaut**, et une base n'y apparaît **qu'avec l'accord de son
propriétaire**.

## 1. Avant de commencer : quel hub ?

Cette page est une fonction du **hub en C** (la nouvelle version du hub, en cours de migration).
L'installation actuelle (`deploy/install.sh`, `docker-compose.yml`) construit le hub en **Rust** :
avec lui, l'onglet affiche « Disponible avec le hub C » et rien ne change. La façon de mettre en
service le hub en C chez un installateur n'est **pas précisée dans le dépôt**.

Source : `CHANGELOG.md` (« Hub C, page d'état publique des points de montage »),
`deploy/docker/hub.Dockerfile`, `AGENTS.md` § 1.

## 2. Ce que montre la page

Adresse : `https://api.exemple.fr/points-de-montage` (votre nom à la place). En anglais :
`?lang=en` à la fin de l'adresse ; aussi `?lang=es`, `?lang=de`, `?lang=it` (traductions pas
encore relues par un locuteur natif).

Pour chaque base **qui a donné son accord** :

- en ligne ou hors ligne, et l'âge des dernières données ;
- le débit ;
- les types de messages RTCM et les constellations ;
- la position, **arrondie à environ 1 km**.

Ce que la page ne montre **jamais** : les bases sans accord (ni leur nom, ni leur nombre), les
rovers, les adresses IP, les comptes.

La page n'utilise aucun script ; elle est recalculée au plus toutes les 30 secondes et limitée à
50 demandes par seconde. Le frontal public (HTTPS sur 443) la transmet au hub.

Source : `CHANGELOG.md` (lignes « page d'état publique » et « langues de l'interface »),
`deploy/frontal/nginx.conf.template`, `docs/hub-c/langues-a-relire.md`.

## 3. L'allumer, pas à pas

1. **L'administrateur publie la page** : dans le back-office, **Caster › Page d'état publique**.
   Ce changement est inscrit au journal.
2. **Chaque propriétaire de base donne son accord**, base par base, dans **Mon compte**. L'accord
   n'est jamais donné par défaut. Il est inscrit au journal.
3. **L'administrateur peut retirer un accord** (dans Caster › Page d'état publique), mais il ne
   peut **jamais le donner à la place du propriétaire**. Une base dont l'accord est retiré
   disparaît de la page tout de suite.

Source : `CHANGELOG.md`, `docs/hub-c/PASSATION-page-etat-langues.md`.

## 4. Ce qui est gardé

- L'accord de chaque base (oui ou non), dans les réglages du hub.
- Chaque changement (publication, accord donné ou retiré), dans le journal.
- La page elle-même ne garde rien sur ses visiteurs : le frontal public ne tient pas de journal
  d'accès.

Source : `docs/hub-c/PASSATION-page-etat-langues.md`, `docs/deploiement-vps.md` § 4 (frontal :
« Aucun journal d'accès »).

## 5. Ce qui est éteint par défaut

- **La page elle-même** : non publiée tant que l'administrateur ne l'allume pas.
- **L'accord de chaque base** : non par défaut. Une page publiée sans aucun accord ne montre
  aucune base.

Source : `CHANGELOG.md`.

## 6. Ce que le dépôt ne précise pas

- La mise en service du hub en C chez un installateur.
- Les traductions espagnole, allemande et italienne ne sont pas relues.

Source : `docs/hub-c/langues-a-relire.md`.
