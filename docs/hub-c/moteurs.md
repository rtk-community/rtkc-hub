# Moteurs de correction dans Vigie

Dans Réseau, **Moteurs de correction** regroupe les services par usage et affiche les points de montage disponibles. Le navigateur reprend la langue et le thème de Vigie.

## Quand plusieurs moteurs sont actifs

Chaque moteur de corrections garde son point de montage. Un exploitant peut en conseiller un par usage. Le conseil ne redirige aucune connexion. Le client choisit son flux. Un service de contrôle sans flux n’apparaît jamais dans la liste des montages.

| Usage | Moteur | Rôle et sortie | Intégration dans cette version |
|---|---|---|---|
| RTK proche | NEAR | Sélection de la base admissible la plus proche et relais de ses corrections sur NEAR | Service de base en lecture seule, allumé par défaut |
| RTK réseau | VBS | Station virtuelle, flux de corrections | Réglé dans sa page (**Réseau › NEAR et VBS › VBS**) |
| PPP/SSR | PPP | Position précise des bases, pour contrôler leurs coordonnées ; aucun flux pour les rovers | Réglé dans sa page (**Réseau › SSR et PPP › Position des bases**) |
| PPP/SSR | SSR | Combinaison de corrections d’orbite et d’horloge, publiée sur le caster | Réglé dans sa page (**Réseau › SSR et PPP › Sources SSR**) |

Les fiches VBS, PPP et SSR mènent à la page où chaque service se règle ; elles n’activent rien. Le catalogue de l’API garde deux emplacements réservés, MRTKLIB et RTKLIB-EX (`connected: false`) : aucun de ces programmes n’est dans le hub, donc Vigie ne les montre pas. Le catalogue ne configure ni le routage NTRIP ni la table des sources.

Le badge « Non validé » identifie les moteurs concernés.

**À l’étude : VBS+.** Aucun programme VBS+ n’est livré et aucun essai n’a montré de gain face à NEAR ou à un VRS. Il est éteint et non disponible, et Vigie ne le montre plus. Son code et ses routes restent dans le dépôt : la suite de ce document les décrit pour plus tard. Tant qu’aucun moteur ne publie d’état récent, le Hub refuse de l’allumer ou de le conseiller (422, `vbs_plus_unavailable`) et une ancienne demande « allumé » se lit « éteint ».

Aucune bibliothèque externe n’est ajoutée. Tout raccordement ultérieur exige une vérification des licences et de la provenance selon le § 4 quater du guide de contribution. Conserver les mentions d’origine, inscrire chaque apport dans `THIRD_PARTY.md` avec « à remplacer » et exclure les sources complètes d’un autre projet. Tout envoi à MRTKLIB nécessite un accord préalable.

## Disponibilité de NEAR sans rover

Le Hub lit le relevé local `caster:virtual` déjà présent dans `settings`. La consultation de la fiche ne contacte aucun service et n’utilise pas la liste des clients. Une session ouverte n’est pas nécessaire. Le nombre de rovers, lorsqu’il est connu, reste un indicateur. **Zéro rover est compatible avec un service disponible.**

NEAR est en service si le relevé est valide, d’état `ok`, daté de moins de 30 secondes et confirme les trois conditions suivantes.

1. Un unique point `NEAR` de type `near` figure dans les montages configurés.
2. Ce point est publié dans la table des sources, avec `in_sourcetable: true`.
3. Au moins une base active est admissible, avec `near_candidate: true` et `exclusion: null`.

Cette disponibilité permet au premier client de découvrir NEAR. Elle ne garantit pas qu’une base conviendra à sa position. Le relevé n’atteste ni la réception des corrections ni la précision obtenue par le rover.

| Cause | Sens pour l’exploitation |
|---|---|
| `near_disabled` | NEAR désactivé dans le caster. Le point manque dans une liste complète des montages ou son type diffère de `near`. |
| `near_not_listed` | Le point existe mais ne figure pas dans la table des sources. |
| `near_no_base` | Aucune base active admissible dans la liste complète des bases. |
| `near_unknown` | Relevé manquant, en erreur, daté dans le futur, incohérent ou insuffisant pour conclure. |
| `near_stale` | Relevé périmé, âgé de 30 secondes ou plus. |

Une présence constatée dans une liste partielle reste exploitable. Pour conclure à une absence, le nombre d’éléments lus doit correspondre au total de la liste concernée. Une erreur de collecte invalide les anciennes listes même si leur date est récente.

La préférence de l’exploitant reste mémorisée si le moteur devient indisponible. Le badge « Conseillé » et la liste cliente utilisent le même contrôle de disponibilité. NEAR peut donc rester le choix enregistré pour le RTK proche sans être annoncé au client.

## Contrat C23 et JSON

Le catalogue est défini dans `c/rtkc-hub/src/moteurs.c`. Les types et les fonctions publiques sont déclarés dans `include/moteurs.h` et `include/moteurs_controle.h`. L’appelant gère la durée de vie des observations passées en entrée et libère les réponses Jansson. `mh_engine_get` renvoie une référence empruntée. Le contrat porte la version `rtkc.engines/1`.

| Champ | Sens |
|---|---|
| `id`, `name`, `usage` | Identifiant stable, nom affiché, groupe parmi `rtk_near`, `rtk_network`, `ppp_ssr`, `base_control` |
| `connected`, `default_enabled`, `enabled` | Intégration au catalogue, politique initiale et consigne explicite. Une valeur `null` signale l’absence de consigne connue |
| `output`, `mountpoints` | `corrections` pour un flux, `positions_and_checks` pour des positions ou contrôles sans montage. Un tableau vide ne crée aucun point |
| `state`, `epoch`, `cause` | État observé, seconde UTC et motif disponible. Valeurs possibles `absent`, `stopped`, `serving`, `recovering`, `stale`, `unavailable`. Les incidents détaillés sont dans le journal |
| `indicators` | `rovers`, `correction_age_s`, `availability` en pourcentage. Sans mesure assortie d’une période, `availability` vaut `null` |
| `validation`, `proof` | `base_relay` pour NEAR (« Service de base (relais d’une vraie base) »), `unvalidated`, `validated` ou `trial`. `proof` donne la référence disponible. Une information inconnue vaut `null` |
| `role`, `license`, `planned_version` | Rôle envisagé, licence et version des moteurs à intégrer |
| `capabilities` | `status`, `map`, `journal`, `witnesses`, `settings`. Une vue facultative n’est rendue que si déclarée |
| `status_url`, `settings_url` | Routes du même Hub, de forme `/api/v1/{id}/status` et `/api/v1/{id}/settings`. Aucun lien externe n’est suivi |
| `settings_schema` | Champs avec `key`, `type`, `default`, `min`, `max`, `choices` éventuels, `roles` et `apply` égal à `hot` ou `restart` |
| `recommended` | Conseil effectif, vrai uniquement si le moteur est sélectionné et disponible |
| `ports`, `writes`, `requires` | Ports de service réservés, destinations logiques de publication et identifiants des dépendances |
| `resources`, `preflight` | Coûts estimés en Mio et millicœurs, puis vérification avant activation du moteur pilotable |

Un nouveau moteur s’inscrit dans le catalogue avec sa fonction d’observation, ses ressources et ses capacités. Les composants de `moteurs.html?engine=identifiant` construisent la fiche sans nouvelle page HTML. Les traductions des nouveaux types de données, l’acquisition des observations et les contrôles d’écriture spécifiques restent à fournir. Les adresses de fichiers ne sont jamais saisies par le navigateur.

## Droits et API

Toutes les routes exigent une session. Seule la liste de montages est disponible aux comptes sans droits d’exploitation. Les autres routes exigent explicitement le rôle `operator` ou `admin`. Les réponses ne sont pas mises en cache.

| Méthode et route | Effet |
|---|---|
| GET `/api/v1/engines` | Catalogue, total `control`, recommandations et numéro `recommendation_revision` |
| GET `/api/v1/engines/mountpoints` | Seulement les noms visibles et `choices` avec moteur, usage et conseil. Aucun moteur éteint, fichier, version de réglage, état interne ou budget |
| PUT `/api/v1/engines/recommendations` | Objet `{"usage":"rtk_network","id":"vbs-plus","revision":0}`. Un identifiant nul efface le conseil. Un moteur d’un autre usage, non branché ou éteint est refusé |
| GET `/api/v1/vbs-plus/status` | `engine`, `direct`, `workers`, `cells`, `events`, `witness`, `vigie`. Filtres facultatifs `tile` de 0 à 1023 et `from`, `to` en secondes UTC incluses |
| GET et PUT `/api/v1/vbs-plus/settings` | Lecture et remplacement complet avec comparaison du numéro de révision |

Pour proposer VBSP au client, le Hub exige une demande active de révision positive et un service observé en diffusion avec au moins une tuile active. Le fichier complémentaire `state.json.vigie.json` doit également être frais et confirmer l’état `serving` avec la même révision. Un arrêt demandé le retire immédiatement de la liste cliente, même si le service continue à diffuser. La présence de VBSP dans cette liste ne vérifie pas son routage NTRIP en aval.

## Conflits et budget

Le Hub compare les déclarations des moteurs du catalogue. Deux réservations identiques de montage, de port ou de fichier et une dépendance absente ou désactivée bloquent la demande. Les noms de fichiers sont des ressources canoniques communes au déploiement. Les ports comparent les numéros dans le même espace de service. Un opérateur doit déclarer toute ressource partagée lors de l’intégration d’un moteur. Le contrôle n’inspecte ni les ports des autres programmes ni les volumes du système. Un moteur déjà en service ou en reprise consomme encore des ressources pendant un arrêt demandé.

Les valeurs suivantes sont des estimations pour une région, hors système et autres services. Pour le budget, 1 000 millicœurs correspondent à un cœur de processeur.

| Moteur | Mémoire estimée en Mio | Processeur estimé en millicœurs |
|---|---:|---:|
| NEAR | 16 | 20 |
| VBS+ | 1 024 | 1 500 |
| VBS | 512 | 1 000 |
| PPP | 2 048 | 2 000 |
| SSR | 1 024 | 1 000 |
| MRTKLIB | 1 024 | 1 000 |
| RTKLIB-EX | 512 | 500 |

Le budget correspond aux capacités visibles **depuis le conteneur du Hub** sous Linux. Le calcul tient compte des processeurs accessibles, de la RAM physique et des plafonds cgroup v2 visibles. Les variables `MH_ENGINE_MEMORY_MIB` et `MH_ENGINE_CPU_MILLI` peuvent seulement réduire les limites connues, par exemple pour réserver une partie de la machine. Si VBS+ tourne sur une autre machine, contrôler séparément la capacité de cet hôte. Les valeurs du catalogue restent des estimations.

Le maximum des fractions mémoire et processeur sert à la décision. Au-delà de 70 %, un avertissement apparaît. Au-delà de 90 %, la demande est refusée sauf confirmation explicite distincte `override_budget:true`. À 90 % exactement, l’avertissement demeure. Une capacité indisponible est signalée, sans substitution par zéro. Un dépassement prouvé par les ressources connues suffit à refuser. Les conflits ne peuvent jamais être levés ainsi. La décision est recalculée par le serveur lors de l’activation. Les valeurs estimées et l’éventuelle dérogation sont enregistrées avec la révision.

## Consignes VBS+ (à l’étude, non disponible)

`mh_engine_schema` publie les valeurs initiales et les bornes. Le réglage initial est `enabled: false`, révision 0. `apply: restart` indique à une intégration compatible de lire la consigne au prochain démarrage de VBS+. Le Hub enregistre la demande localement. Il ne lance aucun calculateur. Sans intégration séparée, la demande seule n’a aucun effet sur le service, même après redémarrage.

| Clé | Défaut | Bornes et application |
|---|---|---|
| `enabled` | faux | Passage à vrai uniquement avec `confirm_unvalidated:true`. Le serveur refuse le consentement manquant avec 422 |
| `mode` | `simple` | `simple`, `cluster`, `reserve` en miroir, `hybrid`. La capacité de la région relève du service |
| `radius_m` | 300 | 1 à 1 000 mètres, affectation à une tuile |
| `margin_m` | 300 | Du rayon à 1 000 mètres. La marge couvre au moins le rayon. Sans triangle le relais cesse à 28 km de la base, marge comprise |
| `gga_timeout_s` | 60 | 1 à 600 secondes entre deux GGA |
| `witness_hold_s` | 60 | 0 à 3 600 secondes. Choix prudent du module également en régime simple |
| `excluded_bases` | vide | 128 identifiants de bases au maximum |
| `witnesses` | vide | 128 identifiants au maximum. Vide demande de conserver les témoins préconfigurés |

Les identifiants uniques emploient 1 à 64 caractères ASCII parmi lettres, chiffres, point, tiret et souligné. Le Hub contrôle syntaxe, types et bornes. La correspondance avec les bases et les témoins, la géométrie des tuiles et la possibilité d’exécuter la demande doivent être vérifiées séparément par le service qui la consomme.

Une révision obsolète ou un verrou occupé donne 409. Un conflit de ressources ou un dépassement refusé donne 409 et un bilan. Une entrée invalide donne 400. Une destination d’écriture non configurée ou illisible donne 503. Le Hub ne remplace jamais silencieusement une configuration corrompue.

Voir les [fichiers locaux et les essais de Vigie](vbs-plus-vigie.md).

Les recommandations, les ressources et les fiches par usage restent accessibles dans [Conseil par usage](../../c/rtkc-hub/vigie/moteurs.html#conseil). Les rovers des points virtuels sont dans le volet voisin de NEAR.
