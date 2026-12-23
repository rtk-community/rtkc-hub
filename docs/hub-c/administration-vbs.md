# Administrer le VBS dans Vigie

## Mise à jour et activation

Les neuf opérations ci-dessous existent dans le serveur C du Hub. Elles sont désormais fermées par défaut, y compris pour un administrateur. Si un outil les utilise déjà, prévoir le réglage avant de mettre à jour le service.

1. Définir `VBS_ADMIN=1` dans l’environnement du Hub et recréer le service concerné. Sans cette variable ou avec une autre valeur, les neuf routes répondent 404.
2. Vérifier `administration` dans `GET /api/v1/vbs/settings` avec un compte habilité. Ce réglage est indépendant de `VBS_ENABLE`. Il ne lance aucun moteur.
3. En exploitation, ouvrir **Fonctions**, puis la rubrique voulue, ou **Réseau › VBS**. La consultation est ouverte aux lecteurs de l’équipe. Les modifications demandent le rôle opérateur ou administrateur et une confirmation.

Les outils sont masqués dans Vigie pendant la démonstration ou lorsque le mode est indéterminé. Les écritures de cette page déclarent le contexte d’exploitation. Si la démonstration a commencé entre-temps, le Hub les refuse. Un client d’API distinct doit envoyer lui aussi `X-Vigie-VBS: exploitation` pour bénéficier de cette vérification de contexte.

## Les neuf opérations

Les chemins sont relatifs à `/api/v1/vbs`.

| Rubrique | Action | Requête | Rôle minimal |
|---|---|---|---|
| Bases | Lire les bases et les motifs d’exclusion | `GET /bases` | Lecteur |
| Références | Lire les descriptions des coordonnées | `GET /coordinates` | Lecteur |
| Références | Importer un document | `PUT /coordinates` | Opérateur |
| Références | Retirer un point | `DELETE /coordinates/{mp}` | Opérateur |
| Références | Régénérer les fichiers | `POST /reload` | Opérateur |
| Sondes | Créer une sonde | `POST /probes` | Opérateur |
| Sondes | Suspendre ou reprendre | `PATCH /probes/{id}` | Opérateur |
| Sondes | Supprimer | `DELETE /probes/{id}` | Opérateur |
| Rovers | Lire les sessions VBS | `GET /rovers` | Lecteur |

Le suivi préexistant `GET /probes` reste disponible pour la carte. La création et la reprise partagent le plafond de huit sondes actives. Les sondes suspendues restent consultables. La réponse des sessions destinée au lecteur exclut l’adresse réseau, la position et l’agent utilisateur.

## Interpréter le résultat

- Préparer un document JSON dont l’objet `sources` associe des points de montage à des coordonnées ECEF `x_m`, `y_m`, `z_m` en mètres. Contrôler le repère avant l’import. La prévisualisation locale montre le nombre et les premiers noms. Le serveur vérifie les valeurs après confirmation.
- Vérifier les références enregistrées, les points inconnus et ceux refusés. Un point inconnu peut être enregistré. Lors d’un remplacement, conserver le document initial si un retour arrière est nécessaire. La lecture des descriptions ne restitue pas les coordonnées.
- Comparer la génération demandée et la génération annoncée par le moteur. Une régénération réussie ne prouve ni la lecture du fichier ni la qualité du positionnement. Les capacités et l’application effective dépendent du [rapport du moteur](../integration-vbs-rtkc.md).
- Consulter le [contrat de conservation](../../deploy/vbsd/README.md) pour le journal facultatif. Pour fermer les neuf accès, rétablir `VBS_ADMIN=0` et recréer le service. Les références déjà enregistrées sont conservées.

L’essai `make essai-vbs-administration`, depuis `c/rtkc-hub`, utilise un Hub sur boucle locale, une base éphémère et Chromium.
