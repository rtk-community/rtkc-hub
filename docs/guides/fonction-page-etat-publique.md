# Fonction : page d'état publique des points de montage

Une page web **publique**, sans connexion, qui montre l'état des bases du réseau : en ligne ou
non, depuis quand, quel débit, quels messages. Elle sert aux utilisateurs pour savoir si une base
marche avant de partir sur le terrain.

**Elle est éteinte par défaut**, et une base n'y apparaît **qu'avec l'accord de son
propriétaire**.

Pour repérer les bases sur un plan, ouvrez **Pages publiques** et choisissez
séparément **Couverture**. La page `/couverture` garde la liste et le lien
GeoJSON. Elle applique l’accord par base et sa propre grille d’arrondi,
de 1 km par défaut. Activer les points de montage ne publie pas la carte.

Sur le plan, un rond signale une base en ligne, un carré une base hors ligne.
Les bases sans position restent dans le tableau. Sous **Rayon autour des bases
en ligne**, choisissez 10, 20, 30 ou 50 km. **Aucun** masque les cercles.
Le choix se fait dans le navigateur, sans communiquer sa position. Le plan
est schématique et les distances sont approximatives, surtout si les bases
sont très éloignées. Un cercle ne garantit ni accès ni précision RTK.

## 1. Avant de commencer : quel hub ?

La page d’état publique est fournie par le **Hub en C**. L’installation courante
utilise `deploy/docker/hub.Dockerfile` via `docker-compose.yml`. Sur une ancienne
installation Rust, l’onglet affiche « Disponible avec le hub C ».

Voir les étapes de construction dans `deploy/docker/hub.Dockerfile` et le service `backoffice`.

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

Source : `CHANGELOG.md`.

## 4. Ce qui est gardé

- L'accord de chaque base (oui ou non), dans les réglages du hub.
- Chaque changement (publication, accord donné ou retiré), dans le journal.
- La page elle-même ne garde rien sur ses visiteurs : le frontal public ne tient pas de journal
  d'accès.

Source : `docs/deploiement-vps.md` § 4 (frontal :
« Aucun journal d'accès »).

## 5. Ce qui est éteint par défaut

- **La page elle-même** : non publiée tant que l'administrateur ne l'allume pas.
- **L'accord de chaque base** : non par défaut. Une page publiée sans aucun accord ne montre
  aucune base.

Source : `CHANGELOG.md`.

## 6. Ce que le dépôt ne précise pas

- Les traductions espagnole, allemande et italienne ne sont pas relues.

Source : `docs/hub-c/langues-a-relire.md`.
