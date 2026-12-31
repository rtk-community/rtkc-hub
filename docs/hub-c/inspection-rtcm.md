# Interpréter une inspection RTCM

Dans Vigie, ouvrir le caster puis l’inspecteur. Choisir le point de montage et la durée. L’inspecteur ouvre un abonnement de contrôle et résume les messages reçus par le Hub.

L’appel `GET /api/v1/rtcm/inspect/{point}?seconds=5&timing=true` ajoute les champs suivants. Sans option, le contrat historique est conservé.

| Champ | Sens |
|---|---|
| `elapsed_ms` | Durée effective de l’écoute sur l’horloge monotone du Hub |
| `stop` | `limit` pour le plafond de 300 trames, `eof` pour la fin de flux, `timeout` pour l’échéance |
| `frames[].received_ms` | Décalage de lecture depuis le début de l’écoute, en millisecondes. Plusieurs trames d’une même lecture peuvent partager le même instant |

Les références 1005 et 1006 sont distinguées. Une 1006 seule peut fournir la référence. Vérifier les longueurs et les erreurs CRC. L’âge affiché est le temps depuis la dernière lecture correspondante à la fin de l’écoute. Il ne date pas la mesure satellitaire. Les niveaux MSM proviennent des en-têtes effectivement décodés.

Une fenêtre sans référence invite à vérifier la période de publication, la source et les règles de sortie. Elle ne démontre ni exclusion ni absence de production. Une réception sur la sonde ne garantit pas la livraison aux autres rovers. Le contrôle de position nécessite des observations indépendantes.

## Comparer avec la table des sources

L’option `compare=true` ajoute `announced_types`. Après l’écoute, le Hub lit la table publique au même point d’accès NTRIP. Il utilise le point d’accès de la source distante pour un montage distant et celui du caster du Hub pour les autres montages. Cette lecture ne transmet pas les identifiants de la sonde. Elle dispose d’un délai de lecture de deux secondes et réutilise le plafond de taille de la table NTRIP.

Le champ contient les numéros de types RTCM 3 de la ligne STR du montage exact. Une table indisponible, incomplète, une ligne ambiguë ou une liste de types vide ou illisible donnent `null`. Les trames observées restent disponibles. La durée de la sonde (`elapsed_ms`) exclut la lecture de la table. La comparaison porte sur les types. Elle ne mesure pas leurs cadences ni la qualité des corrections.

L’inspecteur distingue les types annoncés et observés, ceux annoncés mais non observés pendant l’écoute et ceux observés en dehors de la liste publique. Quand les deux lectures se suivent pendant un changement de configuration, répéter l’essai sur une table et un flux stables.
