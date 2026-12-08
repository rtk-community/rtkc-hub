# Casters publics gérés par le back-office / Public caster management

## Catalogue (0162)

FR : le catalogue garde domaine, port clair propre à chaque caster, port TLS,
contact ACME, bases associées, état demandé et état réellement observé. Plusieurs
casters peuvent partager un port TLS grâce au routage SNI prévu ; un port clair
ne peut pas être partagé (NTRIP1 n'annonce pas toujours de nom). Une base peut
appartenir à plusieurs casters. Maximum64 casters et10000 associations par caster ;
les lectures d'associations sont paginées par100.

Les écritures exigent le rôle administrateur et le contrôle MFA existant. Une
révision attendue évite l'écrasement d'une modification concurrente. Configuration
et journal d'audit sont transactionnels. Une demande d'activation ne change pas
l'état observé : `accepted:true, applied:false` n'est PAS une mise en service.
Aucun DNS, certificat, port ou service n'est manipulé par ces routes.

EN: API routes under `/api/v1`:
- GET/POST `/public-casters`: bounded catalogue / create suspended configuration.
- GET `/public-casters/{id}/members?after=...`: coherent revision and100-member page.
- POST `/public-casters/{id}/members`: replace membership with expected_revision.
- POST `/public-casters/{id}/actions`: enable, suspend, remove or renew request with expected_revision.

Domain/port conflicts serialize under one transaction lock. Member replacement
rolls back on an unknown base; successful mutations alone are audited. Removed
identities remain reserved pending explicit lifecycle/retention handling.

## Livraison restante / Remaining delivery

Procédure de mise en service réelle (DNS, certificat, pare-feu de l'hébergeur ou routeur, selon
le cas vps, dedie ou maison) et outils à blanc : `docs/exploitation/mise-en-service-casters-publics.md`.

The UI, isolated caster instance rendering, DNS credentials vault, provider record
lifecycle, ACME controller and router workflows are separate integration steps.
No synthetic success may update observed_state to serving. Deployment must retain
nginx configuration validation before switching; production is excluded from PC
tests. DNS/ACME/router fixtures cannot prove public reachability or real issuance.

Validation0162: two Rust validation tests and17 checks against the actual Hub with
a disposable PostgreSQL pass. Two domains, membership separation/shared bases,
101-member paging, stale revisions, rollback, port races and audit counts covered.

## Interface (0163)

FR : Système > Casters permet de créer une configuration suspendue, demander
activation/suspension/renouvellement/retrait et modifier la liste des bases.
Les deux révisions et l'état observé restent visibles : une demande en attente
n'est jamais présentée comme une publication réussie. Les identités des bases
sont relues par pages cohérentes ; une modification concurrente oblige à relire.

EN: The former Server route remains compatible at #/serveur, now under System.
#/serveur/casters exposes catalogue administration. Admin-only forms use the
existing MFA-aware API; duplicate submission, stale page responses and inconsistent
membership revisions are guarded. TLS/plaintext port distinction is explained in
the form. French/English labels supplied. UI rendering/action tests use DOM/API
substitutes, not a visual browser qualification. DNS credentials, certificates and
router management still need their own server workflows and corresponding panels.

## Adresses par base / Per-base addresses (0164)

FR : le tiroir d'une base liste ses casters associés et les adresses HTTP/TLS
copiables pour les clients Station et rover. Aucun identifiant n'est inclus.
L'administrateur saisit les identifiants séparément dans le client NTRIP et choisit
le protocole compatible ; ces adresses ne constituent pas une connexion testée.
La disponibilité reste non confirmée tant que l'état observé, la demande et la
révision appliquée ne concordent pas. Le réglage des associations reste dans
Système > Casters.

EN: Operator-only GET /bases/{mp}/public-casters returns an explicit field
allowlist, without contact email or credentials. A shared base may have several
destinations; other bases only see their own memberships. Late drawer responses
are discarded. Actual local Hub/PostgreSQL: 22 checks pass. DOM/API-substitute
checks cover escaped addresses, encoded mountpoints, pending status and navigation.
No real listener, router, certificate issuance or DNS activation is qualified.

## Accès DNS chiffrés / Encrypted DNS access (0165)

FR : Système > Casters propose l'enregistrement et la suppression des accès
Cloudflare et OVHcloud. Les secrets ne sont jamais relus par le navigateur et les
champs sont effacés même après un échec. Les lectures sont réservées aux admins,
les écritures à leur authentification renforcée existante. Aucune requête vers
un fournisseur n'est faite : accès non vérifié reste affiché. Le test fournisseur,
la liaison aux casters et la rotation opérationnelle restent à raccorder.

EN: Server inventory uses an explicit field allowlist. ChaCha20-Poly1305 uses a
random nonce and a separately HKDF-derived key from the existing JWT_SECRET.
Authenticated data binds credential ID, provider and zone, preventing row swaps.
The DB alone cannot recover secrets; the server root secret remains sensitive.
Changing JWT_SECRET makes stored DNS credentials unreadable: a coordinated key
migration/re-entry is required, not silent fallback. Removing a record does not
revoke the provider's own token or erase older database backups. No provider
endpoint can be supplied in the credential body. Maximum64 records, bounded
secret fields, strict provider-specific schema, transactional audit and stale
revision refusal. Tests:3 Rust tests,11 actual disposable Hub/PostgreSQL checks,
plus DOM/API-substitute tests (not visual browser qualification).

## Association DNS / DNS assignment (0166)

FR : chaque caster propose « Associer un accès DNS » avec seulement les zones
compatibles. La dissociation se fait par « Aucun accès automatique ». Une révision
périmée ou un domaine extérieur à la zone est refusé côté serveur. Un accès encore
associé ne peut pas être supprimé, même si le caster est suspendu. Pour un caster
dont le retrait est demandé, la référence est conservée pour le futur nettoyage
DNS ; le réconciliateur de retrait devra la libérer après preuve du nettoyage.

EN: DNS assignment, deletion and FK protection prevent dangling references.
Domain equality or a full DNS label suffix is required; notexample.org cannot
use example.org credentials. Association increments desired revision and audits
only the credential ID. It never changes DNS or claims access verification.
18 actual local Hub/PostgreSQL checks and UI DOM/API-substitute checks pass.
Provider verification, removal reconciliation and live effects remain unqualified.

## Candidat de déploiement isolé / Isolated deployment candidate (0167)

FR : deploy/public_casters/plan.py prépare en mémoire un candidat par caster,
avec ports internes distincts, administration uniquement sur boucle locale,
fichiers d'accès et sourcetable propres. Aucun proxy global ou chemin VBS n'est
hérité. Le SNI inconnu n'a aucun caster de repli. Les casters suspendus/retirés
n'ont pas d'écouteur dans le candidat. Aucun processus n'est démarré.

EN: The deployment owner supplies pinned port allocations and certificate
revision metadata. This metadata is a prerequisite, NOT certificate validation.
The planner does not read/write files or perform network actions. Missing private
authentication/sourcetable artefacts remain explicit None values: this is not a
runnable deployment and activation_allowed stays false. The caller must export
an isolated DB snapshot, validate actual certificate files and run nginx -t
before activation under exclusive ownership. Six pure local tests pass. Nginx
is unavailable in the current WSL environment: syntax/runtime acceptance of the
new stream include has NOT been qualified. Existing deployment is unchanged.

## Deux instances réelles sur PC / Two real local instances (0168)

FR : le banc utilise le véritable caster compilé et Nginx1.24 extrait localement,
sans installation système. Il a révélé le champ obligatoire log_level manquant,
désormais ajouté au générateur. Deux processus caster, quatre connexions source
synthétiques TLS et un frontal temporaire :11 vérifications passent. Chaque
caster annonce sa base propre et SHARED en clair et en TLS ; il n'annonce pas
la base exclusive de l'autre. TLS sans SNI ou avec SNI inconnu est refusé.

EN: probe_instances.py validates nginx -t and actual TLS/source handshakes,
then reads isolated sourcetables over plaintext and TLS. All sockets listen on
loopback; generated public listener addresses alone are replaced with loopback
for this bench. Disposable self-signed certificates are fixture-only; client
certificate validation is deliberately disabled in this test, not in product
code. No ACME, provider, router, real receiver or scientific GNSS validation.
The table/auth files are fixture projections: DB export and automatic deployment
reconciliation are still missing. Existing user flows are untouched. The fixture
terminates only its own processes, waits for exit, then deletes its temporary
files. Binary hashes are recorded in the result. This supersedes the earlier
absence of Nginx syntax/runtime evidence for the rendered stream configuration.

## Projection de base cohérente / Consistent DB projection (0169)

FR : « Vérifier les bases associées » lit une photographie PostgreSQL cohérente
et explique les refus sans afficher les secrets. Seules les bases locales dans
un état publiable avec ligne STR valide et identifiants source valides sont
admissibles. Une base distante réclame un relais explicite : elle n'est pas
silencieusement ajoutée comme proxy global. Aucune coordonnée n'est inventée
pour remplacer une ligne STR manquante.

EN: REPEATABLE READ read-only transaction pins catalogue revision and at most
10000 associated members. Private snapshot types have no Serialize/Debug. The
worker projection emits only selected STR lines and SHA512-crypt source secrets;
it requires an independent admin credential and never inherits a global one.
No private file is returned by the HTTP endpoint. Four Rust tests,27 actual
Hub/PostgreSQL checks and DOM/API-substitute UI checks pass. Eligible means input
projection admissible, NOT deployed or connected. Private worker provisioning,
public DNS/ACME/router reconciliation and end-to-end Station publication remain.

## Préparation privée / Private staging (0170)

FR : caster_staging prépare les fichiers sous le verrou exclusif existant,
répertoires0700 et fichiers0600 dès leur création. L'intention est écrite avant
les fichiers ; chaque fichier et répertoire est synchronisé, puis le répertoire
préparé est renommé et journalisé. Aucune cible active n'est modifiée. Une
interruption laisse preparing et interdit une reprise implicite.

EN: The staging owner requires an explicitly initialized idle private journal,
all seven artifacts per isolated caster (including certificates), bounded sizes,
a pinned revision set, exclusive creation and a private SHA manifest. Unresolved
artifacts/path traversal are rejected before intent. It neither validates the
certificate nor runs nginx nor activates a process. The next worker step must
validate actual files against current DB desired state and complete reconciliation.
Four Linux PC tests pass: permissions, missing artifact refusal, path refusal,
and interrupted rename preserving blocked intent. Synthetic contents only.

## Vérification des accès DNS / DNS access checks (0171)

FR : Système > Casters permet une vérification explicite en lecture de la zone.
Administrateur et MFA requis ; intention auditée avant HTTP, résultat borné et
sans corps d’erreur fournisseur. Endpoints HTTPS fixes Cloudflare et OVHcloud EU,
aucun proxy, redirection ou nouvelle tentative automatique ; délai global15s,
réponse64Kio, une demande par accès et par60s. Le ticket de demande empêche une
ancienne réponse de remplacer une vérification plus récente. Une interruption
laisse un état non vérifié ; elle ne déclenche aucune reprise automatique.
Le résultat horodaté ne prouve ni les droits d’écriture, ni la résolution publique,
ni la capacité de renouveler un certificat. Aucun accès fournisseur réel réalisé
pendant la qualification : serveurs HTTP loopback et base PostgreSQL jetable.

EN: System > Casters offers an explicit read-only zone access check. Administrator
and MFA are required. Intent is audited before HTTP; provider error bodies are
never retained. Fixed Cloudflare and OVHcloud EU HTTPS endpoints, no proxies,
redirects or retries;15s total deadline,64KiB response and60s per-credential cooldown.
A unique request ticket prevents late results overwriting newer checks. Interrupted
checks remain unverified with no automatic retry. Timestamped read access does not
prove write permission, public DNS resolution or certificate renewal capability.
Qualification uses loopback HTTP fixtures and disposable PostgreSQL only.

## Browser failover control / Commandes de bascule dans l’interface (0172)

FR : Système > Serveur > Redondance propose aux administrateurs le contrôle local
promotion/réintégration, après confirmation et MFA. Les preuves d’isolation et de
réplication restent exclusivement collectées par le contrôleur. L’intention est
commise dans PostgreSQL avant l’envoi sur le socket privé Unix ; un UUID et la paire
commande/génération empêchent les répétitions, même après perte de réponse. Un
résultat incertain impose une lecture d’état. Les demandes restent conservées,
sans purge ni reprise automatique. Une base SQL en lecture seule ou indisponible
refuse l’action avant envoi : ceci ne constitue pas le chemin de secours autonome
d’un site dont la base n’est pas encore promue. La configuration initiale et la
qualification des adaptateurs du site restent requises. Le banc utilise le vrai
Hub/SQL mais un contrôleur Unix simulé ; aucune bascule matérielle n’est qualifiée.

EN: System > Server > Redundancy provides administrator-only local promote/rejoin
requests with confirmation and MFA. The controller alone collects fencing and
replication evidence. A PostgreSQL intent commits before private Unix socket I/O.
UUID and command/generation uniqueness prevent repeats, including after lost ACK.
Uncertain outcomes require a status query. Requests are retained without automatic
cleanup or replay. A read-only/unavailable database rejects control before dispatch;
this is not the autonomous standby bootstrap path. Initial site adapter setup and
qualification remain mandatory. Tests use actual Hub/PostgreSQL and a simulated
Unix controller, not hardware failover.

## Prepared artifact verification / Vérification des fichiers préparés (0173)

FR : Le worker peut relire les fichiers préparés sous verrou exclusif, comparer les
révisions à son instantané courant et vérifier exactement noms, tailles et SHA du
manifeste et des fichiers privés. Permissions, liens symboliques et liens physiques,
fichiers supplémentaires, dépassements de budget et modification pendant lecture
sont refusés. Le résultat privé reste en mémoire : jamais dans l’API ou les journaux.
Cette vérification n’active rien et ne valide ni certificat, ni configuration nginx,
ni fraîcheur de la base ; le worker doit obtenir et réadmettre son propre instantané.

EN: The worker can read prepared files under the exclusive lock and compare the
revisions to its current snapshot, checking exact manifest/file names, lengths and
SHA hashes. Permissions, symlinks, hard links, extra files, size overruns and changes
during reads are refused. Private bytes remain in memory, never in API responses or
logs. This does not activate anything or validate certificates, nginx configuration,
or database freshness; the worker must obtain and re-admit its own snapshot.

## Offline certificate admission / Admission hors ligne des certificats (0174)

FR : Vérification du certificat et de sa clé par une véritable négociation TLS en
mémoire, sans socket, DNS ou action externe. La confiance vient du magasin système
ou du magasin choisi par l’administrateur, jamais de la chaîne candidate. SAN exigé
(pas de repli CN), nom, dates, correspondance de clé et chaîne sont vérifiés ; refus
si moins de5minutes restent. Signal de renouvellement sous14jours. Les fichiers
privés temporaires0700/0600 sont supprimés après vérification. Budgets chaîne64Kio,
clé16Kio et négociation128Kio/32étapes. Aucun secret dans les erreurs. Ni ACME, ni
vérification de révocation OCSP/CRL, ni accessibilité publique ne sont qualifiés ici.

EN: A real in-memory TLS handshake verifies the candidate certificate and private
key without sockets, DNS or external actions. Trust comes from the system/admin
store, never the candidate chain. SAN is required (no CN fallback); hostname,
validity dates, key match and certificate chain are checked. Certificates with less
than5minutes remaining are refused; renewal is flagged below14days. Private temporary
0700/0600 files are removed after checking. Chain64KiB, key16KiB, handshake128KiB/32
steps are bounded. Errors contain no secrets. This does not qualify ACME, OCSP/CRL
revocation checking or public reachability.

## Activation contrôlée / Guarded activation

`public_caster_activation.activate` exige une confirmation explicite, la
révision courante et l’autorité exclusive. L’adaptateur doit vérifier la
configuration préparée, le certificat et la joignabilité avant la bascule.
Le journal conserve l’intention et bloque tout nouvel essai automatique
si le résultat est incertain. Aucun adaptateur de production n’est installé.
Les essais locaux couvrent le refus sans preuve, l’état incertain et
la bascule simulée avec preuves.

The site adapter owns the atomic switch and the route, certificate and serving
checks. The coordinator records intent and refuses automatic replay after
an uncertain result. Provider lifecycle, ACME renewal and router wiring remain
separate installation work.

L’adaptateur `PublicCasterSite` journalise la préparation via le coordinateur,
met à jour un enregistrement dédié déjà enregistré, contrôle le chemin du défi,
puis demande le certificat via le callback ACME explicite. L’admission du
certificat et la preuve de service précèdent la confirmation de réussite.
Les callbacks ACME, de joignabilité et de bascule atomique doivent être fournis
par l’installation. Création/suppression d’enregistrement et émission réelle
restent hors de ce banc. Les essais utilisent un DNS local et un ACME simulé.

### Après une activation interrompue

Garder le journal et relever la dernière étape, le nom DNS et ses deux
adresses. En cas de perte d’autorité, maintenir le caster local retiré
et laisser le DNS au propriétaire actuel. Une fois l’autorité exclusive
et la révision rétablies, l’adaptateur d’installation appelle
reconcile(store, site, confirmed=True) avec le même artefact.

Le retrait local doit être idempotent : un artefact dont l’absence est
prouvée est déjà retiré. Une configuration différente ne doit jamais
être retirée. Le retour DNS relit le fournisseur, ne fait aucune écriture
si l’ancienne adresse est déjà présente et refuse une adresse tierce.
Après une restauration confirmée, le journal revient à idle avec la
dernière interruption conservée. La commande d’exploitation reste à
intégrer au lot 6-E.
