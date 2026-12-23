# Interpréter une inspection RTCM

Dans Vigie, ouvrir le caster puis l’inspecteur. Choisir le point de montage et la durée. L’inspecteur ouvre un abonnement de contrôle et résume les messages reçus par le Hub.

L’appel `GET /api/v1/rtcm/inspect/{point}?seconds=5&timing=true` ajoute les champs suivants. Sans `timing=true`, le contrat historique est conservé.

| Champ | Sens |
|---|---|
| `elapsed_ms` | Durée effective de l’écoute sur l’horloge monotone du Hub |
| `stop` | `limit` pour le plafond de 300 trames, `eof` pour la fin de flux, `timeout` pour l’échéance |
| `frames[].received_ms` | Décalage de lecture depuis le début de l’écoute, en millisecondes. Plusieurs trames d’une même lecture peuvent partager le même instant |

Les références 1005 et 1006 sont distinguées. Une 1006 seule peut fournir la référence. Vérifier les longueurs et les erreurs CRC. L’âge affiché est le temps depuis la dernière lecture correspondante à la fin de l’écoute. Il ne date pas la mesure satellitaire. Les niveaux MSM proviennent des en-têtes effectivement décodés.

Une fenêtre sans référence invite à vérifier la période de publication, la source et les règles de sortie. Elle ne démontre ni exclusion ni absence de production. Une réception sur la sonde ne garantit pas la livraison aux autres rovers. Le contrôle de position nécessite des observations indépendantes.
