# Marqueur de mise à jour du lanceur

Le lanceur accepte le sous-ensemble JSON plat écrit par Station, et non tout document
JSON arbitraire. Les champs sont uniques ; `attempts` et `update_id` sont des entiers
non négatifs obligatoires, jamais des chaînes. Les autres champs admis sont
`version`, `sha256`, `origin` (uniquement `manual`), `applied_at_utc` (RFC3339 avec
date analysable) et `confirm_within_s`. L'ordre et les espaces ne comptent pas.
Objets imbriqués, doublons, champs inconnus, échappements de chaînes, nombres
flottants, NUL et suffixes sont refusés avant toute publication. Les marqueurs
corrompus restent disponibles pour examen ; le lanceur sort avec le code 78.

Cette restriction est compatible avec les deux producteurs actuels (mise à jour
Hub et dépôt manuel). Un futur ajout de champ doit être coordonné avec le lanceur.
Les anciens marqueurs ayant un compteur texte ou absent nécessitent une revue,
et ne sont pas convertis silencieusement.

Le compteur est publié par fichier privé et renommage avant le lancement. Une
publication échouée interdit le lancement. Un test reproduit le défaut antérieur :
`"attempts":"0"` restait inchangé après cinq démarrages. Les essais corrigés vérifient
le refus et, pour les marqueurs valides, le retour arrière au quatrième démarrage.
Le délai du lanceur reste celui de `STATION_UPDATE_MAX_AGE_S` ; ce correctif ne
change pas la politique relative à `confirm_within_s`.

La résistance aux changements concurrents des dossiers parents, la coordination
du lanceur avec le verrou d'installation et la durabilité face à une coupure
électrique restent ouvertes. Ce correctif ne termine donc pas le lot S1.

Vérification locale : `python3 scripts/test-station-launcher.py` et
`bash deploy/station/test-station-launcher.sh`. Ils n'utilisent que des dossiers
temporaires et des exécutables témoins, sans service ni récepteur.

## Sauvegardes installées / Installed snapshots (0113)

FR : le démarrage ne supprime plus récursivement `bin/system`. Après une installation
opérateur, les sauvegardes existantes restent conservées. La prochaine mise à jour
sans version courante crée une copie distincte `system-<UUID>` du binaire exécuté ;
elle ne réutilise jamais une sauvegarde périmée. Le nettoyage de ces preuves est une
opération de maintenance séparée. Les binaires historiques occupent donc de l’espace ;
aucune politique de purge automatique n’est introduite.

EN: startup no longer recursively removes `bin/system`. Existing backups survive an
operator installation. An update without a current version creates a distinct
`system-<UUID>` snapshot of the running executable and never reuses a stale backup.
Evidence cleanup is a separate maintenance operation. Historical binaries consume
disk space; this change introduces no automatic retention or deletion policy.
