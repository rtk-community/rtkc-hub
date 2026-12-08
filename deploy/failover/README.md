# Bascule à deux machines — état de développement

Ce répertoire contient le protocole de décision et son état privé durable.
Il n’est pas encore un installateur de haute disponibilité prêt à déployer.
Aucun service, réseau, récepteur ou équipement réel n’est manipulé par les tests.

## Autorité avant disponibilité

Le contrôleur attend 30 secondes d’échecs continus, avec des observations espacées
au plus de 7,5 secondes. Un trou de surveillance réinitialise cette durée. La
promotion exige un secours en récupération, son WAL rejoué, un historique de
réplication synchrone et la correspondance des fichiers privés. Ces observations
sont fournies par l’adaptateur ; leur collecte réelle reste à raccorder.

Une preuve fraîche d’isolement de l’autre machine, liée à son identité et à un
nonce, puis sa revérification, précèdent toute promotion PostgreSQL. Un échec de
ping, de /healthz, du caster ou de VRRP ne constitue jamais cette preuve. Le
contrôle de passerelle est un motif de retrait, pas une garantie contre une
partition réseau. Un adaptateur de coupure matérielle qualifié sera nécessaire
pour une promotion physique automatique. Sans lui, le système doit refuser.

Chaque intention est enregistrée avant l’opération. Un ancien actif, une
promotion ou un retour interrompu redémarre bloqué et retire ses services. Le
retour en secours exige une action explicite, pg_rewind et la vérification du
mode lecture seule. Aucun retour spontané au rôle de principale. L’état privé
0700/0600 est remplacé atomiquement avec fsync ; un verrou exclusif est conservé
pendant toute la vie du contrôleur. Ce n’est pas une garantie contre une panne
du stockage ou un administrateur capable de restaurer tous les fichiers.

## Transactions et période dégradée

PostgreSQL streaming est asynchrone par défaut. La preuve locale utilise
synchronous_commit=remote_apply et un secours synchrone nommé pour les
transactions confirmées avant la panne. Après promotion et avant le retour du
secours, la nouvelle principale n’a qu’une copie : toute nouvelle transaction
est exposée à une seconde panne. Le banc distingue cette période et rétablit
la réplication synchrone après pg_rewind. Aucun zéro-perte général, en cas de
double panne, n’est annoncé. Les fichiers d’archive peuvent rester en retard ;
les clés et autorités doivent correspondre avant la promotion.

## Essais

- `python3 -m unittest discover -s deploy/failover -p 'test_*.py' -v` : décisions,
  refus, ordre de promotion/retrait, état durable et verrou (Linux).
- `tests/local/probe-two-node-failover.py` : deux PostgreSQL et deux processus Hub
  temporaires sur boucle locale. Le fencing y tue uniquement les groupes de
  processus du banc ; l’adresse virtuelle est un témoin logique. Les sondes
  d’admission sont contrôlées par le banc. Ce n’est pas une preuve de VRRP,
  de coupure électrique, de partition LAN ou de deux machines physiques.

Restent : adaptateurs d’exploitation et installateur, keepalived, synchronisation
privée, commandes hubctl, affichage et alertes Hub, validation des partitions et
reprises du contrôleur avec les processus réels. Aucun de ces points n’est
implicitement couvert par un résultat du banc de base de données.

## Sources de conception

- PostgreSQL 19, [Failover](https://www.postgresql.org/docs/19/warm-standby-failover.html) : isolement de l’ancien primaire et état dégradé.
- PostgreSQL 19, [Standby](https://www.postgresql.org/docs/19/warm-standby.html) : réplication synchrone et préparation du secours.
- PostgreSQL 19, [pg_rewind](https://www.postgresql.org/docs/19/app-pgrewind.html) : conditions du retour d’un ancien primaire.
- [keepalived.conf](https://www.keepalived.org/documentation/keepalived-conf/) : unicast, track_script et nopreempt, à valider avec la version installée.

EN: This is a fail-closed transition protocol and durable state component, not a
complete HA deployment. Fresh independently verified peer isolation is mandatory
before promotion; gateway health or VRRP loss is insufficient. Former primaries
cannot resume automatically. The local fixture uses synchronous PostgreSQL before
failure, process fencing and a logical address flag. Following promotion, writes
have only one copy until standby recovery. Hardware fencing, LAN partitions, VRRP,
production adapters, CLI, UI and alerts require further implementation and proof.

## Correction du propriétaire : deux sites, secours mondial

La machine de secours peut être n’importe où dans le monde. La bascule est pilotée
par le Hub. Cette instruction remplace l’hypothèse générale de réseau local partagé
et d’adresse virtuelle VRRP : ce mécanisme seul ne transporte pas une adresse
publique entre deux fournisseurs d’accès. Le contrôle doit exister sur les deux
nœuds, pour que le secours puisse agir quand la principale est éteinte.

Le propriétaire demande de prévoir un dispositif d’isolement indépendant dans
l’installation. Il n’est pas encore choisi ni disponible dans ce banc. Les
adaptateurs doivent rester fermés tant qu’il manque. Une rupture de liaison
inter-sites, même avec les deux passerelles joignables, n’autorise pas à elle
seule une promotion. Le routage/reconnexion des Stations et rovers vers le site
actif, les partitions WAN et les délais restent à concevoir et qualifier. La
preuve locale PostgreSQL conserve sa portée, mais ne valide aucun de ces points.

EN: Owner clarified that the standby may be worldwide and failover is Hub-managed.
LAN-only VRRP is therefore not the general routing solution. Controllers must run
on both sites; independent fencing is to be provided in the installation. WAN
partitions, routing/reconnection and latency still require implementation and
qualification. The local PostgreSQL fixture does not prove these properties.

Dernier résultat local : 15 contrôles du scénario PostgreSQL/Hub passent, avec
35,59 secondes entre la coupure des processus du premier site et la disponibilité
du second Hub. Dix-huit tests de décisions/stockage passent séparément. Le retour
pg_rewind exige de conserver le WAL nécessaire : le banc réserve 128 Mio via
wal_keep_size et active les checksums. Deux essais antérieurs ont échoué sur le
WAL recyclé ; un autre sur le runtime LLVM absent de PostgreSQL extrait. Le JIT
optionnel est désactivé dans le banc final. Ces limites d’environnement et de
rétention sont conservées dans les rapports, sans prétendre que la rétention
choisie pour le banc suffit à une panne réelle prolongée.

## Configurations séparées Hub et calcul Ginan (0124)

`failover.example.json` distingue deux nœuds Hub et deux exécutants Ginan, qui
peuvent se trouver dans quatre sites différents. Tous les mécanismes sont
inactifs par défaut. Le Hub utilise le nom DNS commun choisi par le propriétaire.
Les références de fichiers privés remplacent les secrets. Le validateur vérifie
la forme et refuse l’activation Hub sans adaptateurs DNS et isolement renseignés ;
ce contrôle de forme ne constitue pas la qualification des adaptateurs.

Le protocole `ginan_controller.py` exige l’autorité du Hub actif. Il ferme la
publication, vérifie l’arrêt de l’ancien exécutant, incrémente la génération et
démarre le nouveau calcul à froid avec les empreintes de configuration/produits.
Les résultats de l’ancien exécutant ou d’une ancienne génération sont refusés.
La publication reste fermée pendant la convergence ; un score ou un processus
vivant ne suffit pas. La vérification indépendante des produits reste une
obligation de l’adaptateur. Aucun contournement TEST_ONLY n’est raccordé à la
production. Aucun moteur Ginan n’a été lancé par ces tests et aucune qualité
GNSS n’en découle. Le raccord effectif aux agents distants et à l’entrée du
caster (révocation des sessions déjà ouvertes comprise) reste à développer.

Dix tests nouveaux couvrent les configurations séparées et les transitions du
calcul, avec adaptateurs simulés ; 28 tests du répertoire passent au total.
La configuration peut être préparée maintenant, mais ne doit pas être présentée
comme une bascule distante prête à activer.

EN: Hub and Ginan use separate two-site configurations and are disabled by default.
The Hub's shared DNS name is an owner decision; clients may retain cached DNS and
existing connections, so a fixed WAN recovery time is not promised. Ginan handover
requires active Hub authority, verified old-worker stop, a new generation and cold
start. Outputs remain denied pending independent fresh-product qualification.
Ten new configuration/compute tests use simulated adapters. Actual remote agents,
caster ingress/session revocation and real engine recovery are not yet connected.

## Fermeture des admissions Ginan en cas de panne (0126)

L'autorisation en mémoire est invalidée avant toute écriture de transition.
Un disque plein ou une erreur du contrôle de publication ne laisse plus les
anciens résultats admissibles. Un journal illisible/corrompu ferme l'entrée
uniquement si le Hub est autorisé à la contrôler ; le secours ne coupe pas
l'entrée du Hub actif. Huit nouveaux tests de panne passent, en plus des six
cas de calcul précédents. L'entrée réseau réelle reste à raccorder : cette
preuve concerne le protocole local et ses adaptateurs simulés.

EN: In-memory admission is invalidated before transition persistence. Disk or
ingress errors cannot preserve old local admission. An authoritative Hub denies
outputs on corrupt state; a standby does not alter the active Hub ingress.
Eight additional fault tests pass. This remains a controller protocol test,
not proof of real Ginan, remote worker isolation or network ingress enforcement.

## DNS choisi par l'administrateur : OVHcloud ou Cloudflare (0127)

Le propriétaire laisse ce choix à l'administrateur du caster/serveur. Dans la
section `hub.dns`, choisir `adapter: cloudflare`, `ovh-eu`, `ovh-ca` ou `ovh-us` ;
ajouter `zone`, `record` (identifiants exacts du fournisseur) et `record_type`
(`A` ou `AAAA`). Les deux adresses Hub doivent avoir cette même famille.
Pour Cloudflare, `zone` et `record` sont les identifiants hexadécimaux de 32
caractères. Pour OVHcloud, `zone` est par exemple `example.org`, `record` l'ID
numérique de l'enregistrement. Le nom complet demeure `hub.example.org`.
TTL admis : 60 à 300 secondes. Les deux certificats Hub couvrent ce même nom.
L'administrateur prépare un seul enregistrement dédié, sans autre A/AAAA ou CNAME
concurrent vers un site non contrôlé. Cloudflare doit être en DNS seul, sans proxy.
Le contrôle de tous les enregistrements de la zone et la résolution DNS publique
ne sont pas encore automatisés ; ils restent à vérifier avant activation.

`credentials_file` référence un JSON privé 0600, sans liens symboliques :
Cloudflare utilise la clé `token` ; OVH utilise `application_key`,
`application_secret`, `consumer_key`. Limiter les permissions au seul
 enregistrement/à la zone dédiée et aux opérations nécessaires. Aucun vrai
secret n'est fourni ni journalisé dans les exemples ou rapports.
`configured_provider` valide la configuration et charge ce fichier, sans appel
réseau. Les adresses des API sont fixées dans le code ; pas d'URL arbitraire,
proxy ambiant ou redirection. Réponses bornées à 64 Kio, délais bornés, erreurs
sans corps fournisseur ni authentifiant. La route HTTP non chiffrée existe
uniquement dans le constructeur explicite de test, limité à 127.0.0.1.

`DnsRoutingAdapter` raccorde ces mises à jour au contrôleur Hub existant : preuve
fraîche d'isolement du pair, PostgreSQL primaire, services prêts, intention
journalisée, mise à jour puis relecture API. OVH requiert aussi le rafraîchissement
de la zone ; une réconciliation après ACK perdu refait ce rafraîchissement.
Une panne DNS fait fermer le Hub promu. Le retrait ne supprime jamais le DNS :
l'ancien Hub ne doit pas effacer l'adresse de son remplaçant. Les connexions
vers un cache périmé échouent sur le site arrêté jusqu'à leur reconnexion.

Ces API ne fournissent ici aucune acquisition atomique d'autorité : la lecture
avant écriture n'est PAS un verrou distribué. L'isolement indépendant doit aussi
interdire les écritures DNS de l'ancien contrôleur et traiter les requêtes déjà
en vol. Pas de concurrence autorisée avec un autre outil de mise à jour du même
enregistrement. Un ACK et sa relecture prouvent l'état de l'API, pas la propagation
mondiale, le TTL effectif d'un cache ou une reconnexion en moins de 60 secondes.
Le démon d'exploitation, l'interface et la qualification de ces garanties
externes restent à terminer ; aucun adaptateur n'a été activé sur une installation.

EN: Administrators select Cloudflare or OVHcloud EU/CA/US. Only one pre-existing,
dedicated, direct A/AAAA record is changed. Credentials are loaded from a private
file. HTTPS endpoints are fixed; redirects and environment proxies are not used.
The Hub routing wrapper requires fresh fencing and readiness, persists intent,
updates then reads API state back. OVH refresh is repeated during explicit lost-ACK
reconciliation. Withdrawal never deletes DNS. Provider APIs are not used as a
consensus lock; independent fencing must prevent old writers including in-flight
requests. API readback does not prove public DNS propagation or client recovery.
All HTTP evidence is from loopback fixtures, not provider accounts or WAN traffic.

Sources primaires consultées le 8 novembre 2026 :
- Cloudflare PATCH et TTL : https://developers.cloudflare.com/api/resources/dns/subresources/records/methods/edit/
- Signature OVH officielle : https://github.com/ovh/python-ovh/blob/master/ovh/client.py
- Mise à jour/refresh OVH : https://github.com/ovh/terraform-provider-ovh/blob/master/ovh/resource_domain_zone_record.go

## Cible matérielle envisagée

Le propriétaire rapporte une évaluation d’un agent en faveur d'un Orange Pi 5 Plus
avec 32 Go. Ce n'est pas une mesure de charge de ce projet. Conserver cette cible
comme candidate ARM64 ; mesurer CPU, mémoire, disque, délai et convergence sur
le nombre réel de stations/satellites avant de la déclarer suffisante pour Ginan.
La capacité réseau du caster et la charge du calcul Ginan sont des mesures
séparées. Aucun matériel n'a été interrogé ou modifié pendant ce développement.

EN: Orange Pi 5 Plus with 32 GB is an owner-reported candidate, not a measured
capacity qualification. Caster throughput and Ginan computation need separate
workload measurements. No hardware was accessed.

## Déclenchement autonome distinct Hub/Ginan (0128)

Les deux contrôleurs utilisent maintenant chacun leur fenêtre configurée de
30 à 300 secondes, au lieu d'imposer 30 secondes côté Hub. Le suivi Ginan exige
une suite continue de rapports vérifiés pour le bon exécutant et la bonne
génération, une passerelle disponible et un secours prêt avec les mêmes
empreintes de configuration/produits. Un rapport inconnu, périmé par identité,
une interruption du contrôleur ou un recul d'horloge remet l'attente à zéro.
Une valeur d'horloge non finie est refusée. Après bascule, le nouveau calcul
reste en convergence sans publication automatique. Pas de retour automatique
sur le premier exécutant lorsqu'il redevient joignable.

Le collecteur authentifié des rapports et leur fraîcheur réelle restent des
obligations de l'adaptateur réseau à raccorder ; le booléen `report_verified`
du banc n'est pas à lui seul une preuve d'authentification ou de fraîcheur.
Les nouveaux tests utilisent une horloge contrôlée et des réponses simulées :
ils prouvent les décisions, pas une durée mesurée sur un calcul Ginan réel.

EN: Separate configured30..300-second failure windows apply to Hub and Ginan.
Continuous verified reports must match the current worker/generation; unknown
reports, monitoring gaps or clock regressions reset the window. Standby input
fingerprints/readiness are mandatory. Takeover starts cold and does not publish
until separately admitted. Network report authentication/freshness and real
Ginan process execution remain outside this simulated protocol qualification.

## Santé authentifiée des exécutants (0129)

`health_protocol.py` ajoute un défi aléatoire à usage unique, lié à l'identité
et à la génération du calcul. Une clé privée dédiée de 32 octets authentifie
requête et réponse avec des domaines HMAC distincts. Elle ne réutilise ni les
clés Station, ni les identifiants NTRIP. Le transport contacte une adresse IP
fixée et vérifie son certificat avec l'autorité explicitement configurée,
sans proxy ni redirection. La réponse doit revenir en cinq secondes au plus ;
sa signature, son identité, sa génération et ses empreintes sont contrôlées.
Aucun secret, MAC ou défi n'est ajouté au résultat de diagnostic.

Une panne réseau n'est pas transformée en rapport de santé signé : elle remonte
comme échec de collecte. Le branchement de cette situation sur la décision de
bascule complète reste à qualifier avec l'isolement indépendant. Le gestionnaire
de requêtes fourni exige un serveur bornant taille, délai et débit avant appel.
Le vrai état du processus doit provenir de l'agent local, et non d'un JSON statique.
L'exemple serveur du test n'est pas un service d'exploitation à déployer.

Dix tests passent, dont un échange TLS réel sur 127.0.0.1 avec certificats
synthétiques temporaires et un refus de mauvaise AC. Les autres cas couvrent
rejeu, mauvaise clé/identité/génération, retard, reflet de requête et corps non
conforme. Ces certificats/clés ne sont pas conservés dans le dépôt ou le pack.

EN: Worker health uses a fresh challenge, dedicated32-byte HMAC key, separate
request/response domains, fixed worker IP and explicit CA verification. Delayed,
replayed, wrong-identity/generation or invalidly signed replies are rejected.
Transport failures remain collection errors, not authenticated unhealthy reports.
Ten tests pass, including real loopback TLS with temporary synthetic certificates.
Production server limits, owned-process snapshots and unreachable-worker takeover
integration still require completion; this is not real Ginan recovery evidence.

## Serveur de santé TLS borné (0130)

`health_server.py` fournit l'écouteur correspondant au protocole0129. Il admet
au plus huit connexions, limite entêtes/corps à8Kio et impose une échéance totale
de5s incluant la négociation TLS. Seul POST /v1/health/challenge est accepté,
sans écriture de configuration ni démarrage/arrêt de calcul. La réponse ne
révèle pas les détails d'authentification et les erreurs ne journalisent pas
les requêtes. Cinq essais TLS locaux couvrent requête valide, saturation avant
TLS, client lent, dépassement et cadrages interdits ; les dix essais0129 passent.
Le fournisseur d'instantané du processus réel et le service d'installation
restent à raccorder avant exploitation. Ce serveur seul n'est pas l'agent Ginan
complet et ne prouve pas l'état d'un moteur physique.

EN: The TLS health endpoint caps concurrent connections at8, headers/body at8KiB
and total handshake/request duration at5s. It exposes only the authenticated
health challenge, no mutation endpoint. Five local TLS tests and ten protocol
tests pass. Actual owned-process snapshots and deployment service integration
remain required; the endpoint alone is not a complete Ginan worker agent.

## Observateur de santé bloqué (0132)

L'échéance de requête couvre aussi l'attente de l'instantané local. Un observateur
bloqué ne retient plus la connexion TLS au-delà du délai ; ses tâches restantes
sont bornées au même maximum que les connexions et aucun travail supplémentaire
n'est mis en file sans limite. Un blocage de tous les observateurs entraîne un
refus fermé, pas une fausse réponse saine. Six tests de serveur passent, dont
le blocage volontaire d'observateurs. Il s'agit d'une protection de disponibilité,
pas d'une autorisation de tuer un moteur Ginan depuis l'API de santé.

EN: Snapshot observation is now deadline-bounded from the client's perspective.
Stuck observer daemon threads remain counted against a fixed cap; further work
is refused rather than queued without limit. Six endpoint tests pass, including
blocked observers. The health endpoint still has no engine mutation capability.

## Identité réelle du processus observé (0133)

`owned_job.py` observe uniquement un enfant lancé par l'agent appelant. Un pidfd
Linux, l'identité de démarrage et celle de l'exécutable sont conservés ; le PID
seul ne permet pas de déclarer le travail sain. Aucun signal n'est envoyé par
l'observateur. Les manifestes de configuration/produits sont des fichiers
ordinaires de1Mio au plus, ouverts sans suivre de lien et revérifiés par empreinte.
Un changement ferme l'état « prêt ». Cette empreinte porte sur les manifestes,
pas sur tous les fichiers de produits auxquels ils pourraient faire référence.
Un processus vivant ne prouve pas que Ginan a chargé ces produits ni convergé.

Sept essais passent avec de vrais enfants locaux inoffensifs. L'un raccorde
l'arrêt du premier enfant au rapport de santé signé puis au contrôleur, qui
arrête/vérifie l'ancien enfant et lance un second enfant. L'horloge de décision
est contrôlée : aucun délai réel de récupération n'est annoncé. Le secours reste
en convergence, et les sorties des deux générations restent refusées faute de
qualification des produits. Le banc ne lance aucun Ginan réel et ne qualifie pas
l'isolement d'une arborescence de processus ou d'une machine distante.

EN: The observer pins a child with Linux pidfd, start identity and executable
identity, and checks bounded configuration/product manifest fingerprints. It
never signals a process. Seven tests use actual harmless children; one connects
signed failure health to a controlled-clock cold replacement, with publication
still refused. Manifest identity is not proof of loaded products, convergence,
process-tree isolation or remote machine fencing.

### 0134 — Accès d'administration au caster / Caster administration client

FR : Le client interne Hub refuse les redirections et les proxys d'environnement.
Les réponses sont limitées à 8 Mio, y compris sans Content-Length ; le délai total
reste de 10 secondes. Une réponse POST illisible n'est plus assimilée à un succès
JSON nul. Aucun corps de réponse ni URL avec identifiants ne figure dans l'erreur.
Ce canal HTTP reste destiné au réseau interne de confiance : ce changement ne
constitue pas un transport sécurisé entre sites. Les grandes listes dépassant
8 Mio sont refusées explicitement, sans troncature silencieuse.

EN: Hub's internal caster administration client refuses redirects and environment
proxies. Responses are capped at 8 MiB even without Content-Length, under the
existing 10-second total timeout. Invalid POST JSON is an error rather than a
successful null result. Errors omit response bodies and credential-bearing URLs.
This HTTP channel still requires a trusted internal network; it is not a secure
cross-site transport. Oversized lists fail explicitly rather than being truncated.

Validation: five new loopback HTTP tests plus the existing decoding test; Hub
library suite: 138 passed, 2 ignored. No production caster or receiver contacted.

### 0135 — Liaison surveillance/calcul / Compute monitoring integration

FR : ComputeMonitor assemble les rapports signés du calculateur actif et du
secours préparé pour la génération suivante, puis alimente le contrôleur existant.
Les deux rapports et le contrôle réseau doivent tenir dans une fenêtre totale de
5 secondes et porter les empreintes attendues. Une observation manquante, périmée,
un changement de tâche ou une préparation incorrecte réinitialise la fenêtre de
panne. Une erreur d'isolement reste bloquante et n'est pas masquée. Le secours
préparé ne doit pas lancer un second moteur : son endpoint doit vérifier les
fichiers et ressources préparés pour le prochain lancement. L'agent de préparation
et le service permanent restent à raccorder. Aucune publication automatique de
corrections, aucun arrêt distant déduit d'une simple absence réseau.

EN: ComputeMonitor joins signed active-worker health and next-generation standby
preparedness before calling the existing controller. Both reports plus the gateway
check must fit one 5-second observation window and match the expected manifests.
Missing/stale observations, changed jobs or invalid preparedness reset the failure
window. Fencing failures propagate and prevent launch. The prepared standby must
not run a second engine: its endpoint must inspect staged files and resources for
the next launch. The preparation agent and persistent service are not yet wired.
This does not automatically publish corrections or treat unreachability as proof
that a worker has stopped.

Validation: 6 new composition tests, 35 tests including controller and signed-health
regressions PASS. Handover adapters and monitoring clock are simulated; existing
TLS loopback tests are real local connections. No actual Ginan/WAN qualification.

### 0137 — Échec de sauvegarde après retrait / Withdrawal persistence failure

FR : Le contrôleur retire son autorité locale avant toute opération de retrait,
même si le disque refuse ensuite de sauvegarder son état. Le statut expose alors
`role=blocked`, le dernier rôle durable séparé et `local_authority_revoked=true`.
Les observations suivantes ne peuvent pas relancer une promotion. Une réintégration
explicite, vérifiée et sauvegardée rend seulement le rôle de secours. Si le dernier
état durable reste actif, une reprise contrôlée avec réconciliation reste nécessaire.
Ce verrou logiciel ne remplace pas la preuve indépendante de coupure de la machine.

EN: Withdrawal revokes local authority before any fallible stop or disk operation.
If persistence fails, status reports blocked while retaining the last durable role
separately. Subsequent observations cannot promote the node. Explicit verified and
persisted rejoin restores standby only; a stale durable active record requires
controlled restart/reconciliation. This software latch is not physical fencing.

Validation: 2 new fault/rejoin tests; 30 controller and DNS loopback tests PASS.

### 0138 — Nom DNS réservé / Dedicated routing hostname

FR : Avant et après publication, Cloudflare et OVH doivent confirmer que le nom
commun possède exactement l'enregistrement configuré, tous types confondus.
Un second A/AAAA, CNAME ou même TXT est refusé : réserver un nom exclusivement
au routage du Hub. Un inventaire incomplet, paginé ou sans preuve de totalité
est refusé. La signature OVH couvre aussi les paramètres de recherche, y compris
le sous-domaine vide à l'apex. Si le conflit apparaît après écriture, l'opération
échoue sans suppression ni retour arrière automatique. Le contrôleur retire
alors son service. Aucun changement n'est effectué chez un fournisseur pendant
ces tests. Le contrôle n'est ni atomique, ni une vérification de résolution
publique : l'exclusion des autres administrateurs/écrivains reste nécessaire.

EN: Before and after publication, the provider must report exactly the configured
record at the common hostname, across all record types. Extra A/AAAA, CNAME or
TXT records are refused; reserve a dedicated hostname. Incomplete or paginated
inventories fail closed. OVH signatures include the query, including an empty
apex subdomain. A conflict detected after writing fails without deletion or
automatic rollback, causing the controller to withdraw service. This is neither
an atomic DNS lock nor public resolver verification; exclusive writer control
remains required. 33 local HTTP/controller tests pass, including three new tests.

Provider contracts consulted:
- https://developers.cloudflare.com/api/resources/dns/subresources/records/methods/list/
- https://github.com/ovh/php-ovh/blob/master/examples/create-Redirection/apiv6.php

### 0139 — Identités typées strictement / Strictly typed identities

FR : Les contrôleurs refusent les versions de schéma booléennes ou flottantes.
L'admission Ginan refuse une génération booléenne/flottante avant le vérificateur
de produits ; une preuve d'arrêt doit contenir le booléen true, jamais le nombre
1. Les égalités permissives Python ne constituent plus une preuve d'identité.
54 essais ciblés passent, dont quatre régressions nouvelles. Les adaptateurs de
bascule sont simulés, le transport TLS de santé est testé sur loopback réel.
Aucune qualification d'isolement physique ou de précision GNSS n'en découle.

EN: Controllers reject boolean/float schema versions. Ginan admission rejects
non-integer generations before product verification, and worker stop evidence
requires the boolean true, not numeric 1. 54 targeted tests pass, including four
new regressions. Handover adapters are simulated; health TLS uses real loopback
connections. No physical isolation or GNSS accuracy qualification is implied.

### 0140 — Rapport privé, API, commande et écran / Private report and interfaces

FR : `Reporter` projette l'état du contrôleur dans un répertoire de rapport
séparé, privé0700 ; son state.json0600 ne contient ni secrets, ni historique brut,
ni commandes. Son propriétaire doit appeler publish après chaque observation.
Ce composant ne démarre pas de démon et ne raccorde pas encore les adaptateurs
physiques. Ne jamais utiliser le répertoire d'état du contrôleur comme rapport.

Le Hub peut lire ce fichier via FAILOVER_STATUS_FILE (chemin absolu). Le fichier
et tous ses parents sont ouverts sans suivre les liens. Taille maximale16Kio,
propriétaire courant, fichier ordinaire sans lien dur, schéma strict. Un fichier
absent, invalide, daté du futur ou de plus de15s ne fournit aucun rôle exploitable.
L'API GET /api/v1/host/redundancy exige les droits réseau, refuse le rôle owner,
et interdit la mise en cache. L'écran Serveur affiche cette projection FR/EN ;
un retrait d'autorité affiche Bloqué même si le rôle durable était principal.
Le rafraîchissement de cette section est de5s. Aucun bouton de promotion n'est
présent : cet écran ne donne pas d'autorité. `hubctl failover status` (alias
`failover-status`) fonctionne sans connexion PostgreSQL ni caster.

Essais de bascule : chaque promotion ou réintégration tentée (admission acceptée)
est notée par le contrôleur (début, fin, résultat ok/failed, origine operator ou
automatic, génération ; 20 dernières au plus) dans son état, puis publiée par
`Reporter` dans `transitions.json` (0600, même répertoire que le rapport, schéma 1
séparé : le rapport lu par le hub Rust ne change pas). Une heure murale invalide
donne des dates nulles ; une note perdue ne change jamais le résultat. Le hub C la
lit (FAILOVER_TRANSITIONS_FILE, sinon à côté de FAILOVER_STATUS_FILE) et la page
Secours affiche le dernier essai et sa durée. Essais : `test_transitions.py`.

EN: Reporter writes a sanitized projection to a separate private report directory.
The controller owner must call publish after observations; no daemon or hardware
adapter is started here. FAILOVER_STATUS_FILE selects the absolute0600 report,
owned by the reader identity. The bounded16KiB reader refuses symlinks, hardlinks,
unknown fields and wrong types. Missing/invalid/future/stale(>15s) reports expose
no roles. The authenticated read-only API denies owners and sets no-store. The
Server page renders FR/EN observations every5s, with revoked authority shown as
blocked. No promotion controls or serving authority are granted. The status CLI
works without a database or caster connection. Observation is not fencing proof.

Validation:3 Rust reader tests,2 reporter tests,10 JavaScript rendering checks,
13 real local Hub/PostgreSQL/CLI checks. These include anonymous/owner denial,
writer-to-reader compatibility, stale role removal and secret non-disclosure.
Rendering checks use DOM substitutes, not browser qualification. Clippy passes.

### 0141 — Service sérialisé et commandes locales / Serialized control service

FR : ControllerService détient une socket Unix0600 dans un répertoire privé0700
séparé. La même identité Unix est exigée aux deux extrémités par SO_PEERCRED.
Les commandes autorisées sont status, promote et rejoin. Les mutations exigent
la génération observée ; aucune observation, preuve d'isolement ni commande
système n'est acceptée du client. Le service recueille les observations auprès
de son adaptateur et conserve les vérifications du contrôleur. Une répétition
avec l'ancienne génération est refusée après une intention de bascule durable.

Le service sérialise les commandes et la surveillance5s, limite les demandes à
1024octets/1s et les réponses à4096octets. Aucun fichier socket inconnu n'est
supprimé au démarrage. Son arrêt retire un rôle actif et publie l'état bloqué.
Une réponse perdue nécessite de relire l'état, pas de rejouer automatiquement.
Les adaptateurs doivent posséder leurs propres délais : ce service ne peut pas
interrompre un callback Python bloqué et ne remplace pas un watchdog matériel.

`FAILOVER_CONTROL_SOCKET` sélectionne la socket locale pour :
- `hubctl failover status`
- `hubctl failover promote <generation>`
- `hubctl failover rejoin <generation>`
Sans cette variable, status reste le rapport en lecture seule ; les mutations
sont refusées. Aucun accès PostgreSQL/caster n'est effectué par ces commandes
elles-mêmes. Le client a un délai total30s et ne relance jamais une commande.

EN: ControllerService serializes5s monitoring and same-UID Unix commands over a
private0700/0600 socket. Mutations require the current generation and collect
observations server-side; no client health, fencing evidence or shell command
is accepted. Requests are capped at1024bytes/1s, responses at4096bytes. Unknown
sockets are never silently removed. Shutdown withdraws active authority and
reports blocked. Lost replies require status reconciliation, never automatic
mutation retry. Adapters still need independent deadlines and real fencing.
The Rust hubctl client uses the pinned private directory, peer credentials and
30s timeout, without opening a database connection. Production adapter binding,
installer and browser mutation controls remain unimplemented; this component
is not a ready-to-deploy automatic HA installation.

Validation:8 real local Unix-socket tests pass, including compiled hubctl status,
promotion and rejoin, stale-generation replay refusal, missing prerequisites,
failed fencing, private socket ownership and symlink refusal. PostgreSQL/service
operations in these8 tests are simulated. Clippy passes. No machine contacted.

### 0142 — Adaptateurs bornés / Bounded deployment bridge

FR : `deployment.Runner` exécute un adaptateur local choisi par l'administrateur,
sans shell ni nouvelle tentative. Son empreinte SHA256 est obligatoire ; les
chemins sans liens et la configuration privée0600 sont contrôlés. Le programme
et sa configuration sont copiés dans des fichiers mémoire scellés : une écriture
en place ne peut pas changer les octets exécutés pendant un appel. Une modification
des fichiers sources interdit les appels suivants. Cela ne fige ni l'interpréteur,
ni ses bibliothèques, ni les fichiers référencés par la configuration.

Le protocole JSON1 limite la demande à4096octets et la réponse à65536octets.
Chaque opération a un délai configurable de plus de0 à30s, puis jusqu'à2s de
récolte du processus. Les erreurs du programme et son stderr ne sont jamais
retransmis. Les noms d'opérations sont fermés ; les succès exigent de vrais
booléens et les preuves de coupure doivent reprendre la cible et le nonce exacts.
Le groupe de processus créé pour l'appel est arrêté à la fin. L'adaptateur est
du code administrateur de confiance, pas du code isolé dans un bac à sable : il
ne doit pas se détacher de ce groupe ni déléguer des actions non bornées.

`DeploymentAdapter` fournit les opérations Hub ; la publication DNS reste dans
`DnsRoutingAdapter`. `ComputeAdapter` fournit les opérations Ginan, avec génération
et empreintes de configuration/produits pour le démarrage à froid. Ni un succès
de commande ni des produits récents ne constituent une preuve de précision GNSS.
L'enveloppe de réponse est exactement `schema`, `ok`, `result` (schema entier1,
ok booléen true), sans doublon de clé. La demande contient `schema`, `operation`,
`arguments`, `configuration_file` ; le dernier champ est un descripteur hérité.

EN: The administrator-selected executable is SHA256-pinned and runs without a
shell or retries, with a clean environment, bounded input/output and a deadline.
Sealed executable/configuration snapshots close in-place mutation races. Original
file changes refuse later calls. Interpreters, dependencies and referenced files
are not pinned by this bridge. Only enumerated operations and strictly typed
results are accepted; fencing responses bind the exact peer/worker and nonce.
The owned process group is killed and reaped after each call. Trusted adapters
must not daemonize outside that group or delegate unbounded actions. This is not
a sandbox. Failure output is not disclosed. DNS publication remains separate.
Compute cold starts bind worker, generation and configuration/product hashes;
publication still requires independent evidence through the compute controller.

Validation:8 local tests execute harmless fixture subprocesses, exercising Hub
ordering, Ginan cold handover without publication, stale proofs, false/numeric
successes, timeouts, oversized/malformed replies, changed files, links and sealed
snapshots. No real deployment, hardware fencing or Ginan engine was exercised.
The actual administrator adapters, installed service entrypoint and generation-
bound output gateway remain to be integrated and independently qualified.

### 0143 — Point d'entrée Hub / Hub service entrypoint

FR : `service.py --configuration /chemin/absolu/service.json --check` vérifie
uniquement la configuration privée (0600, propriétaire courant). Sans `--check`,
le service raccorde les journaux Hub/DNS, l'adaptateur borné, le fournisseur DNS,
le rapport et la socket de contrôle. SIGINT/SIGTERM demandent un arrêt contrôlé.
Le calcul Ginan relève d'un contrôleur distinct : ce service refuse une politique
qui lui demande aussi d'activer Ginan. Les exemples ne sont pas activables tels
quels : empreinte, fichiers privés, permissions et isolement doivent être fournis.

Installation à qualifier sur chaque site : installer les modules dans un chemin
protégé, créer les quatre répertoires privés0700 sous l'identité du contrôleur,
provisionner les configurations0600 et les journaux contrôlés correspondant à la
machine et au pair. Un journal absent n'est JAMAIS recréé automatiquement. Une
initialisation ne doit être faite qu'après constat du rôle secondaire arrêté et
réconciliation de la génération existante ; perdre le journal n'est pas revenir
à la génération1. Le modèle systemd ne redémarre pas après une erreur. Le Hub et
hubctl doivent partager l'identité de lecture autorisée pour le rapport/socket.
Ne pas élargir les permissions pour contourner cette séparation.

Un échec avant ouverture de l'adaptateur ne peut pas arrêter un service déjà
existant : l'installation doit maintenir l'accès aux flux fermé sans autorité
valide, indépendamment du bon démarrage de ce contrôleur. Le programme ne remplace
ni cette barrière ni le dispositif d'isolement extérieur. Les opérations de
déploiement doivent respecter le délai de4s (y compris leurs appels distants).

EN: The explicit entrypoint binds the private durable journals, bounded deployment
adapter, configured DNS provider, status reporter and serialized Unix control
service. `--check` performs configuration validation without adapter execution or
network effects. It is not a deployment qualification. The supplied systemd
template has no automatic restart and does not enable itself. Missing journals
are never bootstrapped. Provisioning/recovery must reconcile existing generations
and independently verify a stopped standby before initializing state. Site-specific
permissions, database/service operations and fencing remain the installer's
qualified adapter responsibility. Failure before opening that adapter cannot
stop pre-existing services: deployment must independently deny serving without
valid authority. This entrypoint deliberately does not own a Ginan controller.

Validation:4 local tests pass. One uses a real Unix socket, fixture subprocesses,
durable journals and orderly shutdown; DNS and deployment effects remain simulated.
Configuration-only checks execute no adapter. Private mode, missing journals and
unowned compute activation are refused. No remote provider or machine contacted.

### 0144 — Sessions de sortie / Output sessions

FR : `OutputGate` possède exclusivement les sockets de sortie qui lui sont confiées.
Une révocation ou une nouvelle autorisation ferme les sessions déjà ouvertes ; les
anciens jetons ne servent plus, même avec la nouvelle génération. L'autorisation
est locale au contrôleur, limitée à5s monotones, avec8sessions et4096octets maximum
par envoi. Un envoi dure au plus1s ou le temps restant de l'autorisation. Toute
livraison incertaine ferme l'admission, sans rejouer des octets potentiellement
déjà reçus. Les écritures et révocations sont sérialisées. Le propriétaire appelle
`expire` périodiquement pour fermer les sessions inactives ; chaque envoi contrôle
aussi l'expiration. Un recul ou une horloge non finie ferme les sessions.

EN: The gate owns connected output sockets exclusively, serializes forwarding and
revocation, and closes existing connections on deny, renewal or generation change.
Admission leases last at most5s, with8sessions and4096bytes per write. Write timeout
is at most1s or the remaining lease. Failed/partial delivery closes all admission
and is never retried. Already transmitted or network-buffered bytes cannot be
recalled: downstream generation validation remains necessary. The owner must
schedule `expire` for idle connections; every forward checks expiration itself.

Validation:6 real local socket-pair tests cover byte delivery, live revocation,
old-token rejection, expiry/clock regression, closed sinks and budgets. Worker
authentication, controller lease renewal and actual caster ingress wiring are
separate pending work. The `authority` boolean is trusted controller input, never
a field accepted directly from a worker. Payloads are fixture bytes, not qualified
Ginan products; the gate alone proves neither completeness nor GNSS accuracy.

### 0145 — Entrée TLS des sorties / TLS output ingress

FR : `OutputIngress` relie le contrôle des sessions à une entrée TLS bornée. Une
clé de sortie32octets distincte par worker authentifie le défi aléatoire fourni
par le serveur, l'identité et la génération (HMAC domaine output-session-v1).
Ces clés doivent être différentes des clés santé, NTRIP et Station. Aucun nom
de destination ni ordre de lancement n'est accepté. Le propriétaire fournit une
file bornée de sockets dédiées déjà connectées ; une mauvaise clé ou génération
ne consomme pas cette file. Les données sont transmises seulement tant que
l'autorisation du contrôleur reste valide. Les sessions durent au plus5s et un
fragment doit arriver dans1s ; renouvellement et reconnexion sont explicites.

EN: TLS protects a dedicated binary framed protocol: four-byte unsigned big-endian
length followed by a JSON challenge (schema1/nonce); the client replies with a
MAC envelope (schema1/nonce/worker/generation). Authentication is bounded at8192
bytes, followed by `OK\n`, then length-prefixed payloads of1..4096bytes. Up to8
connections are admitted before TLS handshake. Fresh server challenges prevent
replay. No destination is taken from the client and no automatic lease grant,
renewal or dial occurs. Invalid frames close their owned output session. The
controller owner must revoke the gate on shutdown/authority loss and arrange
fresh independently qualified leases. Use dedicated output keys and verified TLS
server certificates on the worker client. This protocol is not raw NTRIP.

Validation:4 real loopback TLS tests pass: authenticated fixture-byte delivery
and live revocation, wrong key/generation, replayed challenge and oversized frame.
The bounded TLS connection machinery is shared with the existing health server.
Production sink provisioning, Ginan-side framing client and controller lifecycle
wiring remain pending. No claim about decoded products or GNSS precision follows.

### 0146 — Client de sortie worker / Worker output client

FR : `OutputClient` réalise le protocole0145 avec une adresse IP explicite,
vérification TLS du certificat et une autorité de certification configurée. Il
ne lit aucun récepteur ni flux Ginan : l'appelant lui fournit les blocs bornés.
Une instance ne se connecte qu'une fois. Un échec ne provoque jamais une nouvelle
connexion ni la retransmission d'un bloc dont la livraison peut être partielle.

EN: The worker framing client validates the TLS server against an explicit CA and
numeric IP identity, verifies the bounded nonce challenge and authenticates the
worker/generation with its dedicated output key. Each instance connects once;
all reads/writes are bounded by the five-second session deadline, with at most
one second per socket wait. `send` confirms only handing bytes to TLS, not caster
receipt or product validity. No source reading, automatic reconnect or payload
replay is performed. Controller lease lifecycle, sink provisioning and Ginan
source/process ownership still need to be connected before deployment.

Validation:6 TLS integration tests pass (the4 ingress tests plus2 client tests),
including real local byte delivery, single-use connection refusal, wrong key and
expired client sessions. This is not a physical Ginan or remote-network test.

### 0147 — Liaison admission/sessions / Admission-to-session binding

FR : `PublishingAdapter` raccorde `GinanController` à `OutputGate`. Une admission
exige une preuve produit indépendante et récente ; sa durée de vérification est
incluse dans le budget total5s. La preuve n'est utilisée qu'une fois et ne peut
ouvrir une autre génération. Le chemin externe `allow_outputs` n'est pas appelé,
afin de ne pas créer une sortie parallèle sans contrôle. Le renouvellement exige
à nouveau l'identité complète et la vérification indépendante des produits. Les
connexions anciennes sont fermées lors de ce renouvellement. La fermeture locale
précède le retrait externe et reste effective même si celui-ci échoue.

EN: Product verification is single-use and bounds admission to the exact job and
a five-second budget measured from verification start. Explicit renewal repeats
full job identity checks, current controller authority and independent product
verification. It never calls an alternative unguarded deployment publication
route. `supervise` closes expired sessions or lost Hub authority; the owner must
schedule this method, while each forwarded chunk also checks its own lease.
No timer, real product verifier or Ginan process is implicitly started here.

Validation:5 controller/gate tests pass using a simulated independent verifier
and real local socket closure. They cover initial refusal, admission, single-use
proofs, renewal, external-withdrawal failure, authority loss and expired/mismatched
evidence. Operational convergence criteria and product provenance still require
the actual independent verifier; fixture success does not qualify real products.

### 0148 — Supervision calcul / Compute supervision

FR : `ComputeService` coordonne le moniteur, les preuves indépendantes et le
contrôle des sorties sous un propriétaire unique. Il ne lance aucun calcul
initial implicitement. Une collecte de preuves dépassant2s ou un changement de
calcul pendant la collecte bloque la publication. Une preuve absente retire la
publication et replace le calcul en attente de qualification. L'arrêt ferme les
sessions locales même si le retrait externe échoue. Un Hub sans autorité ne
collecte pas de preuves et ne déclenche pas d'action distante de publication.

EN: The explicit owner loop supervises local output authority, runs the monitor
and collects new independent evidence for admission/renewal. It checks authority
between cycles (idle wait200ms) and requests fresh evidence every2s after the
previous cycle completes. Callbacks must enforce their own deadlines; this loop
does not interrupt blocked Python callbacks. Forwarding independently enforces
the gate lease even if supervision stalls. Missing evidence returns publishing
jobs to converging; invalid/slow evidence blocks them. Shutdown closes all owned
output sessions. No automatic initial engine launch or production verifier is
provided. Remote worker lifecycle and actual sink/source provisioning remain.

Validation:5 focused local tests pass for admission/renewal/missing evidence,
slow collection, changed generation during collection, standby refusal and
shutdown. These exercise the loop operations with a fake clock and simulated
product verifier, not a wall-clock endurance or physical Ginan test.

### 0149 — Secours préparé / Prepared standby

FR : `PreparedJob` décrit la génération suivante sans lancer un second moteur.
Les deux manifestes sont ouverts sans liens, bornés et comparés aux empreintes
du calcul prévu. Chaque réponse recontrôle leur identité et exige un état libre
strictement vrai du créneau de calcul géré par l'agent, recueilli en1s maximum.
État inconnu, occupé, entrées modifiées ou préparation fermée : ready=false.
La réponse est utilisable par le protocole de défi signé existant.

EN: PreparedJob reports next-generation input readiness without launching an
engine. Expected hashes are mandatory, with bounded no-follow manifests and a
fresh strictly boolean idle-slot observation. Its healthy flag means the managed
agent slot is idle and responsive; it does not assert a running engine. This
snapshot must only serve the prepared-standby endpoint, never the active-job
endpoint. The owning agent must serialize slot use and supply a bounded idle
check. This does not scan other processes, fence a machine, validate product
provenance, or certify convergence. The configured manifests are inventories;
their identity alone does not validate every referenced file.

Validation:4 local tests pass for signed next-generation challenges, wrong
generation/hash, busy/unknown/numeric idle, changed inputs, closed preparation
and slow observation. Only temporary fixture files are used; no engine starts.

### 0150 — Renouvellement sans fermeture locale / In-place lease renewal

FR : correction du point3 de l'audit0149 au niveau du contrôle local des sorties.
Un renouvellement explicitement vérifié, pour la même identité et génération
encore autorisées, conserve maintenant les sockets existantes. Une autorisation
expirée, retirée ou différente ne peut jamais être réanimée par ce chemin : les
sessions sont fermées et une nouvelle admission complète reste nécessaire.
Une nouvelle admission via grant conserve son comportement de fermeture.

EN: PublishingAdapter now uses explicit in-place renewal after fresh independent
verification. Only the same still-live worker/generation keeps its sessions.
Expired/revoked/changed authority fails closed. Fresh grants still retire old
sessions. This supersedes the blanket renewal-closure descriptions above0144–0147.
It does NOT remove the TLS client/server five-second connection lifetime or
provision replacement destination sockets. End-to-end continuous publication
therefore remains incomplete; no seamless failover claim follows.

Validation:17 focused gate/publication/supervision tests pass, including real
local bytes through a retained socket and negative expiry/generation/authority
cases. Fake clocks and fixture product verification remain explicit limitations.

### 0151 — Session TLS continue / Continuous TLS session

FR : le délai total5s s'applique désormais uniquement à l'authentification TLS.
Une session authentifiée peut continuer avec la même génération tant que les
autorisations indépendantes sont renouvelées. Chaque trame reste bornée à4096
octets/5s côté serveur et chaque écriture client à1s ; aucun tampon sans limite
ni nouvelle tentative automatique n'est ajouté. Chaque trame recontrôle aussi
la clé du worker dans le registre : retrait/remplacement interdit la transmission.

EN: The handshake deadline is now separate from stream lifetime. A continuous
authenticated session may survive renewed gate leases without consuming another
destination socket. Frame reads are capped at5s/4096bytes, client writes at1s.
The server checks the registered worker key before every forwarded frame. Gate
generation, authority and expiry checks remain mandatory. This supersedes the
five-second whole-connection limitation documented for0145/0146/0150. No automatic
retry or reconnection is introduced. Source ownership and replacement sinks after
a real failure still require lifecycle integration.

Validation:8 loopback TLS tests pass. One keeps exactly one authenticated session
and destination socket across6s of actual local time, forwarding at least25
distinct fixture frames with exact byte comparison and lease renewal. Key
replacement closes the session before forwarding. This is a short continuity
test, not endurance, a WAN recovery bound or real GNSS product qualification.

### 0152 — Source NTRIP locale / Local NTRIP source adapter

FR : `NtripSource` accepte un unique POST NTRIP2 local sur127.0.0.1, avec un
point de montage et des identifiants propres au calcul fournis par le superviseur.
Il exige chunked, refuse Content-Length/Expect et les en-têtes ambigus, puis
ouvre le client TLS de la génération prévue avant de répondre200 au moteur.
Les chunks sont bornés à64Kio, leur terminaison vérifiée avant transmission,
puis découpés en blocs TLS4096octets. Aucun rejeu automatique n'est effectué.

EN: This local-only adapter bridges a generation-owned Ginan NTRIP2 POST to the
authenticated output client. It never accepts a remote destination or job identity
from request fields, exposes no engine command and starts no process. Header
parsing is bounded at8KiB/5s; one source slot and64KiB/60s per chunk bound resources.
Chunk extensions/trailers and non-POST/v1 sources are refused. The supervisor
must issue a unique source credential for each job and serialize source lifetime.

SSR gaps can exceed5s, so the TLS ingress frame deadline is now60s (superseding
0151); gate leases remain at most5s and checked on every forwarded frame. Idle
connections grant no authority. Real engine configuration must point at this
adapter and lose the old direct caster upload credential before managed failover
can be claimed. This patch alone does not rewrite engine configuration.

Validation:5 actual loopback NTRIP-to-TLS tests pass, including exact10240byte
payload splitting, malformed framing/authentication, refused nonlocal binding and
a6s idle source gap with fresh authority followed by revocation. No Ginan engine,
real caster, receiver or production stream was used.

### 0153 — Sortie caster TLS / Caster upload sink

FR : `NtripSink` est une destination possédée par le contrôle des sorties. Le
superviseur fixe une IP, un port, une CA et des identifiants distincts que le
worker ne reçoit pas. Le POST annonce NTRIP2/chunked ; les octets transmis sont
toujours encodés en chunks, y compris après une réponse HTTP/1.1 200 OK. Une
réponse ICY/v1, un corps inattendu ou une authentification TLS invalide est refusé.
La révocation ferme le socket réel vers le caster, pas seulement un indicateur.

EN: The trusted Hub supervisor creates a verified TLS upload with a pinned numeric
endpoint, explicit CA and dedicated caster credential. No endpoint is supplied
by a worker. Request framing determines chunked output, never a legacy OK-prefix
match. Handshake is bounded at5s/8KiB, socket waits at1s; gate writes remain bounded
4096byte payloads and no retry. The gate accepts this concrete owned sink type
alongside raw sockets. Credentials are not forwarded through worker authentication.

Validation:11 focused tests pass:3 sink handshake/framing cases,7 gate regression
cases and1 actual local source-NTRIP -> authenticated TLS gate -> NTRIP/TLS sink
chain with exact wire-byte comparison. Endpoints and data are fixtures. Lifecycle
provisioning, revocation of legacy direct upload credentials, real Ginan process
ownership and qualified products remain necessary before operational activation.

### 0154 — Propriété du worker / Worker ownership

FR : WorkerSlot sérialise préparation, lancement et arrêt pour un seul worker.
Le journal est écrit avant le lancement ; un échec après lancement conserve le
processus possédé pour isolation. Un redémarrage sur un journal non inactif refuse
toute reprise automatique, rattachement à un PID ou nouveau lancement. Une preuve
d'arrêt doit correspondre au worker, à la génération et au nonce, et le processus
possédé doit être terminé avant de libérer le slot.

EN: Supply one exclusively locked StateStore for the slot lifetime, with an
explicitly provisioned idle journal. The in-process lock serializes concurrent
start requests; it does not replace StateStore's cross-process lock. Launch and
isolation callbacks must be independently bounded and administrator controlled.
Isolation must cover descendants/cgroup, not merely the parent process. No restart
reconciliation is inferred from persisted PID data. No product qualification or
publication authority follows from process health.

Validation: six Linux PC tests use harmless owned Python children: competing
starts create one child, stale isolation proof blocks reuse, changed inputs and
failed durable intent prevent launch, failed active commit retains ownership,
and restart refuses uncertain state. This is not actual Ginan or physical fencing.

### 0155 — Séparer publication supervisée et historique / Managed vs legacy

FR : `HUB_GINAN_MODE=managed` doit être configuré dans TOUS les services Hub du
même déploiement. Le générateur caster n'exporte plus le compte source historique
`ginan`. Le service gnss-ssr n'écrit plus stations.yaml/secret.yaml et affiche
l'état `managed`. Les modes inconnus sont refusés au démarrage. Le défaut
`legacy` préserve les installations existantes ; cela n'active aucune bascule.

EN: Managed mode removes the legacy Ginan upload credential from generated
source.auth and stops the periodic legacy configuration writer. It does not
terminate pre-existing caster sessions, erase existing secret files, or provision
the separate gate credential. Before enabling managed publication, the deployment
adapter must prove old workers/sessions isolated, generated caster configuration
applied, old worker credentials revoked, and the distinct gate-only account
provisioned. Never copy that account into a worker configuration. Uniform mode
configuration across services is an installation prerequisite. No running system
was changed by this patch.

Validation: two focused Rust tests cover clear/hashed credential omission, legacy
compatibility, invalid mountpoint and refused mode spellings. The gnss-ssr caller
is compiled separately. Real caster reload/revocation and migration of existing
sessions remain unqualified; this is not an automatic live migration procedure.

### 0156 — Source par travail / Per-job local source

FR : JobSource réserve un port local, un mountpoint aléatoire et un secret neuf
pour chaque travail. Il remplace toutes les destinations de publication du
bloc outputs.streams par une seule destination locale. Les paramètres des
messages sont conservés. Les identifiants du caster final ne sont jamais fournis
à cette classe. La fermeture détruit l'écouteur et refuse toute nouvelle émission
ou fin de message partiel après fermeture.

EN: Pass the returned bounded JSON/YAML-compatible document as the COMPLETE job
configuration, never merge it with unknown stream definitions or append another
configuration afterwards. Write it to the job's private 0600 immutable file, then
pin its hash with WorkerSlot. No filesystem write or engine launch is implicit.
Input/model/product validation is a separate responsibility. The template's
selected stream and input options must already have been reviewed for the exact
Ginan version. This adapter does not validate arbitrary engine options.

The source lifetime must be closed before releasing/reusing the worker slot.
Publication revocation remains the gate owner's responsibility; closing a source
cannot retract already transmitted bytes. The local credential is distinct from
the worker TLS authentication key and the Hub's caster credential.

Validation: nine source/configuration/loopback TLS chain tests and one additional
partial-chunk shutdown test pass. Fixed worker/generation are supplied by the
owner, never by HTTP input. Configuration generation and harmless bytes only;
actual pea configuration acceptance and end-to-end GNSS products are not proven.

### 0157 — Propriétaire intégré du worker / Integrated worker runtime

FR : WorkerRuntime possède le verrou durable, le fichier privé de configuration,
la source locale par génération et le processus du slot. La préparation ne lance
pas le calcul. Le lancement lie le processus aux empreintes exactes ; l'arrêt
ferme d'abord la source, puis exige l'isolation du processus avant de supprimer le
fichier privé et libérer le slot. Un échec d'isolation conserve verrou et preuves.

EN: An explicitly provisioned idle StateStore is required; no automatic bootstrap
or uncertain restart recovery. Configuration is written exclusively with 0600
and fsync, bounded by JobSource; the same file/hash is consumed by WorkerSlot.
Launch/isolation remain administrator-supplied bounded adapters. Callers must use
an actual OutputClient factory bound to worker/generation, and gate admission
remains independent. This runtime never grants publication from process liveness.

Validation: three Linux PC integration tests pass, including an actual harmless
child reading generated configuration and sending bytes through authenticated TLS,
exclusive-lock contention, incorrect product hash and failed isolation retaining
ownership. The child is not pea; scientific convergence, hardware isolation and
production deployment are not inferred from these tests.

### 0158 — Installation neuve explicite / Explicit first installation

FR : `bootstrap.py` prépare uniquement un nouveau dossier privé. Il refuse un
chemin déjà présent, même vide, les parents symboliques et les identités invalides.
Le journal Hub commence BLOQUÉ ; le journal DNS est inactif. Aucun service,
adaptateur, DNS ou base de données n'est contacté. Une installation partielle est
conservée pour examen et ne peut pas être réinitialisée par une deuxième commande.

EN: Run as the intended service account on a NEW absolute root whose parent
already exists. Example with documentation-only addresses:

```sh
python3 bootstrap.py --root /var/lib/rtkc-ha-new --node hub-site-b \
  --peer hub-site-a --local-address 198.51.100.10 --peer-address 192.0.2.10 \
  --dns-name hub.example.org --generation 1
```

Use the returned directories in service configuration. This is not a repair or
migration command and must never be used to replace old journals. Starting the
service from the blocked journal performs withdrawal; promotion remains forbidden
until explicit reconciliation/rejoin and the existing verified prerequisites.
Initial primary database/service installation and independent fencing must be
provided and qualified by the deployment adapter. No initial serving authority
is inferred from creating files. Four isolated filesystem tests pass, including
interrupted initialization and refusal to reset history.

### 0159 — Identité logique et fichier privé / Logical and private identities

FR : l'intégration a révélé qu'un hash du fichier complet ne peut pas être commun
aux deux workers : port et secret locaux sont différents. Le runtime lie désormais
deux documents immuables : le modèle logique commun (configuration complète et
label choisi), et le fichier réel spécifique au travail. L'état signé utilise
l'empreinte logique ; la disponibilité exige aussi l'intégrité du fichier réel.
Le lancement reçoit ce dernier, jamais le modèle. Toute modification du fichier
réel avant/pendant le lancement bloque la génération.

EN: Both sites must prepare the exact same logical template and products manifest.
Only the documented local upload routing/credentials are transformed by JobSource.
A matching logical hash is not proof of scientific validity. WorkerRuntime checks
the private runtime manifest independently before launch, afterwards and on every
snapshot. This supersedes0157's statement that the observed configuration hash is
the private job file hash. Health/proof consumers keep the common logical hash;
publication still requires independent evidence for that logical job identity.

Five runtime tests pass: real child-to-TLS path, hash refusal, failed isolation,
two prepared sites with matching logical hashes and different private hashes,
and tampering with the private runtime while preserving the logical hash.

### 0160 — Bascule intégrée de workers / Integrated worker handover

FR : le banc relie deux WorkerRuntime, leurs vrais processus enfants factices,
les journaux privés, les rapports de santé signés, le moniteur de panne, le
contrôleur de bascule et la sortie TLS. Après arrêt du premier processus, le
second démarre à froid sans publication. L'ancienne génération est refusée sans
consommer la destination disponible. Une nouvelle admission explicite est requise
avant les octets de la génération suivante. Le test passe.

EN: This local scenario exercises real process death, private files, durable
controller generation and actual loopback TLS bytes. Health MAC challenges are
in-process; the failure-window clock is accelerated. The qualification predicate
is expressly synthetic and never a production verifier. No measured WAN failover
time, real Ginan convergence, physical fencing or product accuracy is claimed.
It complements rather than replaces the earlier two-PostgreSQL/Hub fixture proof.

### 0161 — Révocation pendant la transition / Token grace-period revocation

FR : l'interface masquait la révocation d'un ancien jeton remplacé alors qu'il
pouvait rester utilisable pendant sa période de transition. Le bouton Révoquer
reste maintenant disponible pour tout jeton non révoqué, y compris remplacé ou
expiré. Remplacer reste limité aux jetons actifs. La confirmation précise que les
autres jetons ne sont pas affectés ; traduction anglaise mise à jour.

EN: The existing station-link UI now permits revocation of superseded credentials
without rotating them again. Tests exercise the actual rendering/action functions
with DOM/API substitutes: active/grace/expired/revoked states, exact DELETE target,
cancellation and English confirmation. This is not a browser visual or live Hub
qualification. Existing API authorization remains unchanged.

### Vérification de l’isolement pendant la promotion

La preuve d’isolement du pair est relue avec le même nonce avant la promotion
PostgreSQL, après celle-ci et après le démarrage des services. Toute perte
de preuve déclenche le retrait local et bloque la publication de l’adresse.
Le banc injecte les deux pertes tardives et vérifie l’absence de publication.
L’adaptateur d’installation doit fournir une preuve indépendante et durable.

L’adaptateur `PeerIsolation` lie le pair, la cible indépendante et le nonce
de promotion. Chaque revérification relit l’état de la cible. Le banc ferme
une liaison locale puis prouve que le secours reste bloqué tant que le primaire
jetable tourne. Après confirmation d’arrêt, le contrôleur peut promouvoir.
Les actions PostgreSQL et d’adresse sont simulées dans ce banc. Il ne mesure
ni les délais WAN ni l’isolement physique du site.
