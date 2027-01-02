# Caster fictif sur réseau isolé

Le profil Docker `demo` est éteint par défaut. Il fait fonctionner un deuxième
Hub, son caster C23 et son suivi qualité sur de vrais messages RTCM **fictifs**.
Les récepteurs et les rovers sont simulés. Le mode de démonstration habituel de
Vigie et le fichier Compose de l’installation restent inchangés.

## Préparer les images

Utiliser une copie des sources sur Linux avec Python 3.10 ou plus récent,
Docker Engine prenant en charge le pont interne `isolated` et le module
`docker compose`. Les commandes partent de la racine du dépôt. Le lanceur
utilise le moteur local sur `unix:///var/run/docker.sock`.

Si les images du Hub et du caster sont déjà présentes sous les noms
`rtkc-hub/hub:local` et `rtkc-hub/caster:local`, elles sont utilisables directement.
Pour les préparer séparément, sans remplacer ces images, choisir deux noms libres.
Cette préparation et le téléchargement des deux images auxiliaires nécessitent
un accès aux registres avant la démonstration.

```sh
export DOCKER_HOST=unix:///var/run/docker.sock
export DEMO_HUB=rtkc-fictif/hub:local
export DEMO_CASTER=rtkc-fictif/caster:local
docker build -f deploy/docker/hub.Dockerfile -t "$DEMO_HUB" .
docker build -f deploy/docker/caster.Dockerfile -t "$DEMO_CASTER" .
docker pull python:3.13-alpine@sha256:1e1f6334529d1fb26a2ef619d7cffb30a7c7d7cc1cc7338ebee283a58d1aeaca
docker pull postgres:19.0@sha256:a3b48114862b375a73475637947e96ac529f8833eb805f85e9b3c7257e5f03e8
```

## Démarrer et arrêter

```sh
python3 scripts/demo-fictif/lancer.py
```

Le lancement par défaut crée 6 bases et 3 rovers fictifs. Pour choisir les
effectifs au démarrage, par exemple 12 bases et 24 rovers, utiliser la commande
suivante à la place.

```sh
python3 scripts/demo-fictif/lancer.py --bases 12 --rovers 24
```

Les mêmes réglages sont disponibles dans la page. « Bases fictives » accepte
de 6 à 50 bases. « Rovers fictifs » accepte de 0 à 200 rovers. Le bouton
**Appliquer** recrée seulement le projet fictif lorsque les nombres changent.
Les anciens relevés disparaissent immédiatement et le scénario des pannes
reprend au début. Le lanceur conserve les réglages jusqu’à son arrêt.

Ouvrir [la vue locale du réseau fictif](http://127.0.0.1:18038/).
Garder le terminal ouvert. Le lancement ne construit ni ne télécharge d’image.
Le premier relevé apparaît après la préparation de PostgreSQL, du caster et
du Hub. Le premier calcul du banc peut demander deux cycles de 30 secondes.

**Ctrl+C** arrête le projet et retire ses conteneurs, son volume en mémoire et
son réseau. Les images restent disponibles pour le prochain lancement.
En cas de coupure brutale, le nettoyage ne peut pas être garanti. Le nom
aléatoire du projet est la première ligne imprimée par le lanceur. Pour retirer
seulement les ressources résiduelles de ce projet, remplacer `NOM_AFFICHE` par
ce nom complet après vérification.

```sh
docker --host unix:///var/run/docker.sock compose --env-file /dev/null -p NOM_AFFICHE \
  -f scripts/demo-fictif/compose.yml --profile demo down -v
```

## Que montrent les écrans ?

- **Vue d’ensemble** lit toutes les deux secondes les compteurs du caster.
  La réception exige que le nombre de paquets ait progressé depuis moins de six
  secondes. Un rover compte si sa dernière lecture de six secondes a reçu des
  octets et date de moins de dix secondes. Une absence de relevé est affichée
  par un tiret. Avec zéro rover, le compteur indique « 0 sur 0 ». La liste
  affiche dix bases par page. Les six premières sont toujours celles du banc
  et des pannes. Les suivantes émettent en continu. Les rovers sont affectés
  tour à tour à toutes les bases, y compris à celle qui se coupe.
- **Banc fictif** reprend la comparaison de la page Banc de Vigie
  (`/api/v1/benches?detail=true`). Trois instances de `gnss-sim world` partagent
  le même repère d’antenne et la même constellation, avec des bruits distincts.
  Les positions 1005 sont volontairement décalées. La cible exige trois flux
  reçus et une comparaison de moins de 65 secondes. Elle donne l’écart horizontal
  maximal entre deux récepteurs, environ 2,2 cm.
- **Pannes fictives**. La source A alterne 45 s d’émission et 25 s de silence.
  La source B dérive vers le nord en cinq pas d’environ 11 cm, puis revient au
  départ. La source C fait un saut de 11 m puis revient après 25 s.
  Les changements de position redémarrent la source concernée. Les textes
  décrivent le scénario. L’état reçu ou coupé vient des compteurs observés.

## Isolation et contrôles

Les six services partagent la boucle locale d’un seul espace réseau sans
route par défaut. Le pont interne est isolé de l’hôte. Aucun port Docker
n’est publié. Le lanceur sert uniquement les fichiers de la vue et le relevé
réduit que le pilote lui transmet sur sa sortie standard. La seule modification
possible est l’envoi de deux nombres entiers à `POST /reglages`. Le lanceur
contrôle l’hôte, l’origine locale exacte, le jeton de la session et les deux
bornes. Aucun nom de projet, chemin, argument de commande ou texte libre
n’est accepté depuis la page.

PostgreSQL utilise son propre stockage en mémoire et accepte seulement les
processus de cette boucle locale. Les identifiants du Hub et du caster sont
créés à chaque lancement. Le profil ne lit aucun dossier de données de
l’exploitation. Les deux fichiers montés depuis les sources sont en lecture
seule. Les bases fictives sont créées par l’API du Hub. Son mode de
démonstration intégré est désactivé dans cette seule instance.

Pour vérifier le profil éteint, le lancement, les messages des trois pannes,
les rovers, le banc et le nettoyage, arrêter d’abord toute démonstration
locale puis exécuter la commande suivante.

```sh
python3 -B scripts/demo-fictif/test_reglages.py
python3 -B scripts/demo-fictif/essai.py
```

Pour les écrans, relancer `lancer.py` et utiliser un second terminal avec
`playwright-core` disponible pour Node et `CSP_CHROME` désignant le Chromium local.
Le dossier de captures est facultatif. Le contrôle parcourt les deux pages
à 390 et 1 280 pixels en clair et en sombre, puis simule la perte des relevés.

```sh
node scripts/demo-fictif/ecrans.cjs /tmp/ecrans-fictifs
```

Le parcours complet avec changements de taille démarre son propre lanceur.
Il passe de 6 bases sans rover à **50 bases et 200 rovers**, puis revient à
6 bases et 3 rovers. Il vérifie aussi la lecture de toutes les pages du tableau
et l’absence de valeurs anciennes pendant le changement. Le lancer séparément
de toute autre mesure de performance, avec le même environnement Chromium.

```sh
python3 -B scripts/demo-fictif/essai.py --reglages /tmp/ecrans-fictifs
```
