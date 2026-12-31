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

Le champ contient les numéros de types RTCM 3 de la ligne STR du montage exact. Une table indisponible, incomplète, une ligne ambiguë ou une liste de types vide ou illisible donnent `null`. Les trames observées restent disponibles. La durée de la sonde (`elapsed_ms`) exclut la lecture de la table. Le champ `announced_period_ms` contient les périodes annoncées, en millisecondes par type. Une période absente, invalide, contradictoire ou non représentable à la milliseconde est omise. Ce champ est `null` si la liste des types est elle-même inconnue.

L’inspecteur distingue les types annoncés et observés, ceux annoncés mais non observés pendant l’écoute et ceux observés en dehors de la liste publique. Quand les deux lectures se suivent pendant un changement de configuration, répéter l’essai sur une table et un flux stables.

## Lire le tableau de cadence

L’intervalle annoncé vient de la valeur en secondes entre parenthèses dans la ligne STR. Le Hub affiche la médiane des écarts entre lectures datées d’un même type, le plus grand écart et le nombre d’écarts d’au moins deux périodes annoncées. Deux lectures datées à des millisecondes distinctes sont nécessaires pour calculer un écart. Si des dates manquent sur ce type, les intervalles sont inconnus.

Plusieurs trames peuvent arriver dans le tampon de lecture du Hub et recevoir la même date. Les trames d’un type lues à la même milliseconde comptent pour une lecture. Les intervalles peuvent inclure l’effet du transport, de la fragmentation et de la mise en tampon. Le signalement d’un écart long invite à examiner la continuité avec d’autres mesures. Il ne date pas la production du récepteur. Les bords de la fenêtre sont exclus. L’écoute dans Vigie s’arrête à la durée demandée, à la fin du flux ou au plafond de 300 trames.

Quand le montage est enregistré dans le catalogue du Hub (`base_registered`), la fiche de la base permet de consulter les relevés de disponibilité sur une durée plus longue, selon les données dont le Hub dispose.
