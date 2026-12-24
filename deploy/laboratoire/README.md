# Limites des services en laboratoire

Le fichier `limites.compose.yml` complète explicitement le fichier Compose principal. La procédure normale de démarrage ne le charge jamais. Il ne contient aucune valeur recommandée. Les plafonds du groupe parent et les ressources des simulateurs sont à contrôler séparément.

**Attention.** La valeur `0` signifie « sans limite » et retire aussi les plafonds de mémoire livrés pour le caster (512 Mo) et le back-office (1 Go). Le banc actuel (`palier.sh`) impose sa propre liste de fichiers Compose et ne charge pas cette variante.

## Préparer une variante

Pour chacun des six services, la campagne fixe deux variables obligatoires dans son environnement de travail. Utiliser une fraction ou un nombre de cœurs pour le processeur et une quantité avec unité pour la mémoire, selon la syntaxe Compose. Archiver les choix avec le protocole de la campagne, sans copier le reste de l’environnement.

| Service | Processeur | Mémoire |
| --- | --- | --- |
| Caster | LAB_CASTER_CPUS | LAB_CASTER_MEMORY |
| Back-office | LAB_BACKOFFICE_CPUS | LAB_BACKOFFICE_MEMORY |
| Contrôle qualité | LAB_QC_CPUS | LAB_QC_MEMORY |
| Transformation | LAB_TRANSFORM_CPUS | LAB_TRANSFORM_MEMORY |
| PPP | LAB_PPP_CPUS | LAB_PPP_MEMORY |
| SSR | LAB_SSR_CPUS | LAB_SSR_MEMORY |

PostgreSQL conserve les paramètres de la pile principale. Les services optionnels, les profils, les commandes, les volumes, les accès et le réseau ne sont pas modifiés. Le fichier ne règle pas l’affinité des processeurs. Une limite par service ne garantit aucune capacité disponible.

## Vérifier sans démarrer

Depuis la racine du dépôt, lancer `python3 deploy/laboratoire/test_limites.py`. L’essai utilise des valeurs fabriquées dans un répertoire temporaire, compare les configurations complètes et vérifie le refus de chaque variable vide. Il ne lit aucun fichier de configuration local de l’exploitant.

Pour contrôler uniquement la syntaxe d’une variante préparée, utiliser `docker compose -f docker-compose.yml -f deploy/laboratoire/limites.compose.yml config --quiet`. Cette commande ne démarre aucun service. Le contrôle statique ne prouve ni l’application des plafonds à l’exécution ni la capacité du Hub.
