# Vérifier les commandes de Vigie et des guides

Avant une livraison, préparer sous Linux un exemplaire propre du dépôt et les programmes
de la version à contrôler. Utiliser un moteur Docker local avec les images Hub, VBS et
PostgreSQL de la pile déjà présentes. Prévoir Python 3.10 ou plus récent, Compose v2 ou
ultérieur, les outils Linux cités dans les guides et les deux programmes de la Station
dans un répertoire de confiance. Utiliser un environnement de test sans route extérieure,
avec 127.0.0.1 pour seule adresse de test. L'essai ne lance aucune pile Compose.

Depuis la racine, renseigner les trois paramètres de la machine d'essai puis lancer

```sh
python3 -B tools/essai_commandes.py --hub "$IMAGE_HUB" --vbsd "$IMAGE_VBSD" --station "$BIN_STATION"
```

Le contrôle lit le README, les contrats d’API, les guides, les manuels, les fiches d'exploitation, le déploiement VPS,
les pages HTML et JavaScript de Vigie et les messages Compose et systemd du serveur C.
Les erreurs désignent le fichier et la ligne. Le total compte des occurrences, avec les
traductions et répétitions. Une commande sur plusieurs lignes est attribuée à sa dernière
ligne. L'absence d'une dépendance nécessaire ou le rejet d'un exemple arrête la validation.

Le flux de vérification des liens exécute aussi `python3 -B tools/essai_commandes.py --sans-docker`
avec Python et PyYAML. Ce mode vérifie les services et profils du fichier Compose, les
unités systemd RTKC, les verbes de hubctl, les noms des programmes du Dockerfile, les
scripts et les cibles Make. Il ne lance aucun programme de service.
La fiche archivée `voie-a-54.md` relève de l’ancien banc de migration. Le script de
raccordement explicitement externe et le moteur gnss-vrs du contrat 22 sont signalés
à part. Leur installation n’est pas validée par l’image du Hub.

## Ce que prouve l'essai

- Les programmes définis par le Dockerfile du Hub sont exécutables dans l'image. Le contrôle utilise l'aide
  du simulateur et du VBS, et l'usage incorporé dans le programme hubctl installé, dont
  l'affichage ordinaire demanderait une base. Il vérifie séparément les verbes de gestion
  des utilisateurs. Il ne lance aucune opération d'administration.
- Pour les options PPP documentées, le véritable analyseur doit accepter l'option testée
  avec une valeur fictive, puis refuser l'option sentinelle. Cela couvre les options
  absentes de l'aide abrégée, avant lecture d'une observation ou calcul.
- Les aides Docker et Compose, les profils et les services du fichier Compose courant
  sont comparés aux exemples. Les exécutables PostgreSQL sont interrogés dans l'image
  de la pile. Chaque conteneur de contrôle est jetable, en lecture seule, sans réseau
  et sans téléchargement. Les seules commandes Station lancées affichent l'aide ou
  la version. Les commandes de l'hôte sont confrontées aux aides locales.
- Pour les scripts livrés dans le dépôt, le contrôle lit les fichiers et leurs options.
  Pour les cibles Make du Hub, il relit les règles. Aucun script d'installation, de
  sauvegarde, de suppression ou de restauration n'est déclenché.
- Des contre-exemples intégrés doivent tous être rejetés. Ils vérifient aussi que
  l'extracteur a bien lu la commande erronée.

## Limites

Ce contrôle couvre les familles de commandes reconnues par l'extracteur. Une nouvelle
famille, une syntaxe de citation différente ou une commande entièrement construite à
l'exécution demande un cas de test. Les textes historiques, les utilitaires tiers
facultatifs et les commandes exécutées sur une machine distante ne sont pas qualifiés
par cet essai. Les scripts sont vérifiés statiquement. L'essai ne prouve ni les droits,
ni les valeurs de configuration, ni l'effet d'une action en production. Conserver les
essais fonctionnels de chaque service.
