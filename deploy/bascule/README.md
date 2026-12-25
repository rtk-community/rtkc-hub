# Contrôle de bascule

Outil de contrôle autour de la bascule du hub (changement de programme ou de version de PostgreSQL).
Il répond à trois questions, et ne fait rien d'autre :

1. **Y a-t-il assez de place** sur les disques avant de commencer ?
2. **Chaque table a-t-elle le même nombre de lignes et la même empreinte** après qu'avant ?
3. **Les seules différences sont-elles celles qu'on attendait** (la table des migrations) ?

## Ce qu'il ne fait jamais

- Par défaut il ne fait que **lire et rapporter**. Il n'écrit un fichier (un relevé, ou la purge des
  vieux relevés) qu'avec l'option `--appliquer`.
- Il n'écrit **jamais dans la base** : chaque session PostgreSQL est ouverte en lecture seule.
- Il ne lance rien, n'arrête rien, ne migre rien, ne copie rien.
- Il est **éteint par défaut** : sans `actif=oui` dans `<dossier>/reglages.conf`, il refuse de
  travailler (code de sortie 3).
- Ses sorties ne contiennent que des noms de tables et de colonnes, des nombres et des empreintes
  SHA-256 : aucune ligne de données, aucun mot de passe.

## Commandes

```
controle-bascule.sh reglages                       réglages en vigueur
controle-bascule.sh etat [--migrations DOSSIER]    version de PostgreSQL et du schéma
controle-bascule.sh place                          place disque : suffisante ou non
controle-bascule.sh releve [--etiquette NOM] [--colonnes-de RELEVÉ] [--appliquer]
controle-bascule.sh comparer RELEVÉ_AVANT RELEVÉ_APRÈS
controle-bascule.sh empreinte FICHIER...           SHA-256 et taille de fichiers (copies)
controle-bascule.sh purge [--appliquer]            relevés plus vieux que la conservation
```

Codes de sortie : 0 conforme ; 1 écart ou place insuffisante ; 2 erreur d'usage ou de réglage ;
3 outil éteint. Le détail des options est en tête du script.

## Réglages

Fichier `<dossier>/reglages.conf`, une ligne `clé=valeur` par réglage. Il s'écrit depuis le back-office
du hub C (**Système › Secours › État et contrôles, bloc Contrôle de bascule**, onglet fermé tant que `MH_BASCULE_DIR` n'est pas
réglé) ou à la main. Le hub C et le script lisent ce fichier avec les mêmes règles (essai croisé dans
`c/rtkc-hub/tests/test_bascule.c`).

| Réglage | Recommandé | Raison | Valeurs permises |
| --- | --- | --- | --- |
| `actif` | non | l'outil ne sert que le jour de la bascule et pendant ses répétitions | oui, non |
| `facteur_docker` | 5 | 4 fois la taille de la base pour la montée de PostgreSQL, 1 fois pour le retour arrière | 1 à 20 |
| `facteur_sauvegardes` | 2 | une copie logique avant la montée, une copie avant la mise à jour du hub | 1 à 20 |
| `reserve_mo` | 9000 | images Docker, journaux et marge (8,8 Go dans la note) | 0 à 1048576 |
| `seuil_disque_pct` | 90 | seuil de l'alerte « disque » du hub | 50 à 99 |
| `conservation_jours` | 182 | 6 mois (jamais 183, décision du 08/12/2026) ; purge à borne stricte (périmé une seconde après, jamais avant) | 1 à 182 |
| `lignes_max_empreinte` | 0 | 0 = aucune limite : toutes les tables contrôlées ligne par ligne | 0 ou un nombre de lignes |
| `tables_prevues` | `_sqlx_migrations` | seule table qui change pendant la bascule | 32 noms au plus |

## Essais

`essais/essai-controle-bascule.sh` : données fabriquées, grappe PostgreSQL jetable sur 127.0.0.1,
vrai schéma du hub. Il joue une migration complète, une migration coupée au milieu puis reprise, un
retour arrière, et vérifie que l'outil voit une ligne modifiée, une ligne perdue et une copie tronquée.
L'outil y tourne avec un compte qui n'a que le droit de lire.

```
PG_BIN=/usr/lib/postgresql/19/bin sh deploy/bascule/essais/essai-controle-bascule.sh
```

## Ce qui n'est pas prouvé

- Rien n'a été lancé sur le Raspberry Pi d'essai : ni l'outil, ni la bascule.
- Le mode `--docker` (passage par `docker compose exec`) est essayé dans la CI avec un faux
  `docker`, et l'a été une fois avec un vrai Docker, en conteneurs, sur des données fabriquées
  (répétition du 08/12/2026). Jamais sur une machine réelle.
- L'empreinte d'une table entre PostgreSQL 17 et 19 : comparée une fois, en conteneurs, sur des
  données fabriquées (répétition du 08/12/2026). L'outil fixe lui-même le fuseau horaire et l'écriture
  des dates et des nombres : sans cela, une base 17 en « Europe/Paris » et une base 19 neuve en
  « Etc/UTC » donnaient deux empreintes pour les mêmes données. Les essais de la CI, eux, tournent
  toujours sur une seule version à la fois.
