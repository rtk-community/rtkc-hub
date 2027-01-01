# R13. Signaler un problème au Hub

`POST /api/v1/reports` reçoit un signalement JSON sur HTTPS. Cette route partagée se trouve à la
racine de l’API v1. Un rover peut l’appeler avec son jeton d’appareil
`Authorization: Bearer rv1.<id12>.<secret32>` ou sans en-tête d’autorisation. Le jeton d’appareil
associe le rapport à cet appareil, sans portée supplémentaire. La route accepte aussi les jetons
de station pour leurs propres signalements. Le jeton d’application de flotte est refusé.

Le client Android demande une prévisualisation et une confirmation explicite. Une catégorie définit
le code et le message. Le corps peut joindre, à la demande, des indicateurs techniques disponibles
comme la qualité annoncée du fixe, le nombre de satellites, le HDOP, l’âge des corrections, l’âge
de la dernière trame RTCM et les compteurs d’émission GGA. La lecture de session ne déclenche aucun
signalement.

## Exemple de requête

```json
{
  "report_id": "00000000-0000-4000-8000-000000000102",
  "origin": "rover",
  "software": "rtkc-rover",
  "platform": "android",
  "version": "0.1.0",
  "level": "warning",
  "code": "ROVER_RTCM",
  "message": "Corrections absentes ou retardées",
  "context": {
    "position_fresh": true,
    "quality": "float",
    "last_frame_age_s": 12,
    "near": true
  }
}
```

| Champ | Contrat |
| --- | --- |
| `software`, `message` | Chaînes non vides obligatoires. Le Hub tronque le logiciel à 64 caractères et le message à 2 000 avant nettoyage. |
| `level` | Obligatoire. `warning` ou `error`. |
| `report_id` | UUID facultatif. Le Hub ne recompte pas la répétition du dernier identifiant dans le même groupe et la même heure. Cela ne garantit pas une idempotence globale. |
| `version`, `platform`, `code` | Chaînes facultatives, tronquées respectivement à 64, 64 et 128 caractères avant nettoyage. Utiliser un code stable de catégorie. |
| `context` | Contexte JSON facultatif. Fournir un objet d’indicateurs techniques. L’encodage du contexte par le Hub est limité à 8 Kio avant nettoyage. |
| `occurred_at_utc` | Heure RFC 3339 facultative. Une heure valide est ajoutée au contexte s’il s’agit d’un objet. |
| `origin` | Sans jeton, utiliser `rover` ou `app` (par défaut). Avec un jeton valide, le Hub déduit l’origine de ce jeton. |

Le corps complet est limité à 32 Kio. Les clients envoient le jeton uniquement dans
`Authorization`. L’application ne renouvelle pas un signalement automatiquement.

## Réponse et erreurs

Une réponse `202` confirme l’acceptation du signalement. L’empreinte regroupe des occurrences
semblables et peut être communiquée à l’opérateur.

```json
{
  "accepted": true,
  "fingerprint": "0123456789abcdef01234567"
}
```

| HTTP | Sens |
| --- | --- |
| `400` | Corps invalide (`invalid_body`). |
| `401` | En-tête d’autorisation ou jeton refusé. |
| `403` | Transport refusé selon les règles de la route de station. |
| `413` | Corps au-delà de 32 Kio (`too_large`). |
| `422` | Niveau invalide, logiciel ou message vide, ou contexte trop volumineux. |
| `429` | Quota atteint (`quota_exceeded`). Respecter `Retry-After`. |
| `500`, `503` | Service indisponible ou erreur interne. |

Quota de signalement de 120 par heure et par appareil ou station authentifiés, de 10 par heure et
par adresse sans jeton. Les limites de l’authentification continuent de s’appliquer, dont 30
requêtes par minute par appareil.

## Données locales et traitement du Hub

Les questions saisies dans l’assistance, les coordonnées du relevé, les phrases NMEA brutes, les
journaux, les photos, les parcelles et leurs découpes, les GeoPackage et les nuages XYZ sont exclus
du signalement. Les identifiants NTRIP et les mots de passe restent également hors du corps. Les
phrases GGA nécessaires au service de corrections suivent le canal NTRIP. Un envoi sans jeton peut être regroupé avec d’autres rapports
provenant de la même adresse réseau au moyen d’une empreinte courte.

Avant stockage, le Hub retire les clés sensibles reconnues du contexte et masque des valeurs
sensibles dans les textes. Les clients doivent minimiser le corps à la source. Une adresse, une
coordonnée ou un secret ne doivent figurer ni dans le message ni dans un champ libre.

Voir [le contrat commun des rapports](../contrat-api/15-rapports-erreur.md) et
[les sessions du rover](R06-session.md).
