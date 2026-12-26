# Ressources / Resources

La page Système > Serveur > Services affiche la capacité observée de la machine locale du
Hub, la consommation des services et les limites CPU/mémoire fournies par Docker.
Une valeur inconnue n’est pas présentée comme une limite ou consommation nulle.
Les numéros de CPU en ligne sont lus à chaque relevé (les numéros peuvent être
discontinus). Les calculs distants Ginan ne sont pas assimilés à la machine locale.

System > Server > Services shows the observed local Hub host capacity, service consumption
and Docker-reported CPU/memory limits. Unknown is not zero. Online CPU identifiers
are refreshed each report and may be sparse. Remote Ginan workers are outside this
local-host policy.

Dans Réseau > SSR et PPP > Ginan > Mémoire et cœurs, un administrateur peut enregistrer un budget souhaité pour Ginan, avec confirmation,
contrôle MFA, révision optimiste et journal d’audit atomique. L’observation doit dater
de moins de 120 secondes et ne pas être future. Les limites laissent au moins un
cœur et 2 Gio au Hub/caster. La liste cpuset doit appartenir aux CPU en ligne, sans
doublons, et conserver un cœur hors du groupe. La mémoire est bornée par la RAM
observée ; débordements, valeurs inconnues et absence de confirmation sont refusés.

An administrator may save a confirmed desired Ginan budget with MFA, optimistic
revision checking and an atomic audit record. Observations must be at most 120 s old
and not in the future. At least one CPU and 2 GiB remain outside the budget; optional
cpuset IDs must be online, unique, and leave a CPU outside that set. This floor is
not a workload capacity qualification or a CPU exclusivity guarantee.

## Application coordonnée / Coordinated application

Le bouton distinct « Appliquer au seul conteneur Ginan » exige MFA, confirmation,
révision actuelle et observation récente. Le Hub enregistre l’intention avant
l’appel au contrôleur local `HOST_MAINTENANCE_SOCKET`, privé et de même UID.
Le contrôleur partage le verrou du calcul, vérifie l’autorité, ferme la publication,
arrête l’ancien conteneur identifié, vérifie son arrêt, relit la capacité, recrée
le seul Ginan puis contrôle l’identité et les limites réellement observées.
La publication reste fermée ; un redémarrage ne prouve pas la convergence GNSS.

Une réponse perdue bloque toute nouvelle demande. « Vérifier le résultat sans
relancer » ne fait que rapprocher le journal du contrôleur du budget et de la
révision attendus ; il ne recrée jamais un conteneur. Une opération réellement
incertaine reste bloquée pour réconciliation de l’installation.

The separate apply action persists intent before local control. The maintenance
transaction requires the compute exclusion lock, active authority, confirmed
publication closure and stopped old container, refreshed capacity, one new Ginan
identity, and observed matching limits. Publication is never reopened by this job.
Lost acknowledgements cannot trigger replay. Read-only result reconciliation is
bound to the original request, revision and exact budget.

**Limite d’installation :** `docker_resources.py` fournit désormais un adaptateur
Docker local restreint aux conteneurs explicitement enregistrés (identité, image
épinglée, commande et étiquette), sans réseau ni volumes. Un essai sur de vrais
conteneurs jetables a vérifié deux révisions successives, les limites CPU/RAM,
l’arrêt de l’ancien conteneur et le refus d’un autre propriétaire. Aucun moteur
Ginan réel n’a tourné. Les conteneurs de l’essai sont supprimés après vérification.

L’autorité, la fermeture de publication et le verrou du calcul étaient simulés.
Le raccordement au Ginan installé, à ses données et à ces garanties de site reste
à implémenter et qualifier. Aucun démarrage implicite ; sans service configuré,
le bouton reste indisponible. Un résultat Docker local n’autorise pas la production.

**Installation limit:** the restricted local Docker backend was exercised with
real disposable, networkless, mount-free sleep containers. Two successive revisions
verify replacement identity, stop and CPU/memory limits. No actual Ginan engine ran.
Authority, publication closure and shared compute exclusion were simulated; actual
site integration and Ginan data bindings remain unfinished. There is no automatic
controller installation or production admission. Retained old container IDs must
be reconciled explicitly; uncertain operations must never be replayed automatically.
