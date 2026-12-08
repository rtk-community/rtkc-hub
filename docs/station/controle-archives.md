# Contrôle local des archives

Le téléchargement HTTP est progressif (blocs de 64 Kio), limité à quatre corps
ouverts et à la longueur constatée à l'ouverture du fichier. Une cinquième demande
reçoit HTTP 429. Le contenu d'un fichier modifié en place n'est pas figé.

Le contrôle RINEX web est un diagnostic limité : 16 Mio de fichier stocké,
64 Mio de texte décompressé, 500 000 lignes en entrée et une tâche à la fois.
Le permis reste détenu par le traitement même si le navigateur abandonne sa demande.
Les archives dépassant ces budgets restent téléchargeables pour analyse externe.
Gzip multi-membres et CRINEX 3 sont acceptés dans ces limites ; une erreur de lecture,
un CRC gzip invalide ou une limite dépassée rend HTTP 422, sans rapport de conformité.
Un fichier lisible mais non conforme produit un rapport HTTP 200 avec `conform: false`.

Les fichiers sont ouverts sans suivre un lien final et les fichiers spéciaux sont
refusés sous Linux. Pour lecture, contrôle et suppression, le dossier parent est
conservé ouvert ; ses ancêtres sont parcourus sans suivre de lien. Renommer la racine
ou le jour puis les remplacer par un lien ne redirige plus une opération déjà résolue.
Les chemins configurés doivent être normalisés (pas de `..`) et sans ancêtre lié.
Cette protection requiert Linux avec `/proc` disponible ; les autres systèmes
conservent la résolution précédente et ne reçoivent pas cette qualification.
Elle ne fige pas le contenu ni l'identité d'une entrée finale remplacée dans le
dossier autorisé. L'énumération utilise aussi des dossiers ouverts sous Linux.
Les plafonds d'entrée/sortie ne constituent pas une mesure de RSS maximale
du décodeur ni une qualification de temps CPU sur matériel.

Essais : tests `records::tests`, `crinex::tests::decompression_bornee_exactement`
et `scripts/station-download-local.py <binaire>`. Le dernier lance uniquement une
Station temporaire sur loopback, sans Hub, détection série ni chaîne active.
Il vérifie les téléchargements, clients lents, budgets du contrôle et reprise
après refus. Ces essais synthétiques ne prouvent pas la précision GNSS.
Le test `lecture_et_suppression_restent_dans_le_dossier_ouvert` remplace la racine
puis le jour par des liens après résolution ; il vérifie lecture, téléchargement,
suppression de fichier et de jour, avec préservation des témoins extérieurs.

La liste web partage ses budgets entre toutes les sorties : 16 384 entrées de
dossier examinées (hors détection du dépassement), 4 096 fichiers affichés,
366 jours et 64 sorties. Une seule liste se construit à la fois, hors du traitement
HTTP asynchrone. Une liste tronquée ou une lecture échouée porte `partial: true` ;
ses tailles sont des sous-totaux. Les sorties inaccessibles portent `unavailable`.
L'interface signale ces limites et interdit la suppression d'un jour entier sur
une liste partielle. Une erreur HTTP conserve la dernière liste avec avertissement
et désactive les suppressions jusqu'au prochain chargement réussi.
La sélection tronquée dépend de l'ordre d'énumération du système de fichiers : elle
ne garantit pas d'afficher les archives les plus récentes. La pagination reste à faire.

Une suppression confirmée est également exécutée hors du traitement HTTP asynchrone,
avec un seul créneau global. Une seconde reçoit HTTP 429 jusqu'à la fin du travail.
Abandonner la requête ne revient pas sur une suppression déjà autorisée et ne libère
pas prématurément le créneau. Un test retient volontairement le traitement en banc
local, annule l'attente HTTP simulée, puis vérifie refus concurrent et libération finale.
Le banc HTTP vérifie aussi le refus sans code et la suppression effective avec le code
éphémère de sa Station temporaire. Cela ne borne pas le temps d'une suppression sur
un disque en panne et ne constitue pas une transaction récupérable après coupure.

### Ajouts RTCM et tampons RINEX (0050)

Le parcours des dossiers est partagé avec les lectures web. Sous Linux, chaque
ancêtre est ouvert sans suivre de lien, puis le fichier est ouvert relativement
au dossier retenu. Ajout et lecture refusent les liens symboliques, les fichiers
spéciaux et les fichiers à plusieurs liens avant toute écriture. La lecture d'un
tampon est limitée à sa taille initiale ; son contenu n'est pas figé contre une
modification externe. Les autres plateformes ne bénéficient pas de la même
qualification des ancêtres. La publication finale RINEX reste une tranche séparée.

### Publication RINEX (0051)

Les observations et la navigation passent par un temporaire unique créé
exclusivement dans le dossier retenu, puis synchronisation et renommage.
Une erreur d'écriture conserve le fichier précédent et nettoie le temporaire.
La compression Hatanaka puis gzip est finalisée explicitement avant publication ;
les erreurs de fin ne sont plus laissées au destructeur. Sous Linux le dossier
reste ouvert jusqu'à la synchronisation suivant le renommage. Les deux fichiers
observations/navigation ne forment pas une transaction commune. Une erreur de
synchronisation du dossier après renommage peut signaler un échec alors que le
nouveau fichier est visible. Les coupures électriques ne sont pas qualifiées.

### Journal des envois (0052)

Le journal utilise le même ajout protégé que les archives. Une impossibilité de
journaliser est remontée parmi les erreurs, même si l'envoi a déjà réussi ; cela
ne déclenche pas de renvoi automatique. Les chemins transmis à rclone restent
à auditer séparément et le journal n'est pas encore soumis à une rotation bornée.

### Purge des jours (0053)

Sous Linux, la racine de purge est ouverte sans suivre ses ancêtres et reste
retenue pendant le parcours. Seuls les dossiers dont le nom est une date valide
AAAAMMJJ antérieure à la limite sont sélectionnés ; les liens sont ignorés.
Cette protection ne borne ni le nombre d'entrées ni le temps de suppression,
et ne fige pas l'identité d'une entrée finale remplacée dans le dossier autorisé.

### Budget du journal (0054)

Le journal est limité à 8 Mio et chaque ligne à 16 Kio. Les sorties de cette
Station partagent un verrou couvrant taille et ajout. À saturation, l'historique
est conservé et une erreur demande son archivage ; l'envoi déjà réalisé n'est pas
rejoué. Ce verrou n'est pas interprocessus et ne protège pas contre une écriture
externe concurrente. La rotation automatique reste hors de ce correctif.

### Sorties du processus d'envoi (0055)

Le lanceur rclone partagé lit simultanément stdout (1 Mio maximum) et stderr
(64 Kio maximum). Dépassement, erreur de lecture ou délai dépassé : arrêt et
récolte du processus direct, résultat refusé ; aucun succès sur sortie tronquée.
Le délai existant de 30 minutes reste inchangé. Les doublures locales couvrent
succès, erreur et dépassement de chaque canal. Aucun dépôt distant n'est testé ;
la terminaison d'éventuels descendants n'est pas qualifiée par ce correctif.

### Identité du fichier envoyé (0056)

Sous Linux, Station ouvre le fichier avec le lecteur d'archives protégé et garde
son descripteur jusqu'à la fin du processus. Rclone reçoit /proc/PID/fd/N et
--copy-links, pas le nom d'archive susceptible d'être remplacé. La destination
et le jour sont validés avant lancement. Hors Linux l'envoi refuse explicitement.
Le contenu n'est pas une copie instantanée : une modification du même fichier
ouvert n'est pas exclue. L'accès /proc doit être permis au processus rclone.

Essai réel local avec rclone v1.76.0 portable, configuration /dev/null : remplacement
du nom source par un lien avant lancement, 200 000 octets comparés exactement,
témoin extérieur préservé. Aucun backend distant ni système installé modifié.
La doublure teste aussi le refus d'un lien présent avant l'ouverture.
L'option est documentée par https://rclone.org/local/#symlinks-junction-points.

### Purge bornée et plate (0057)

Complète 0053 : au plus 16 384 entrées racine et 32 jours examinés par passage,
4 096 fichiers par jour. Sous Linux, le jour est ouvert sans suivre de lien ;
son inventaire complet est contrôlé avant suppression. Sous-dossier, lien,
fichier spécial ou budget dépassé : jour conservé avant toute suppression.
Les jours conformes sont supprimés sans récursion. Les refus et passages partiels
sont journalisés ; la purge automatique refuse hors Linux.

Une erreur de disque ou une modification concurrente après inventaire peut
laisser une suppression partielle. Le temps de réponse du disque n'est pas borné,
et un grand dossier ou des jours refusés peuvent nécessiter un nettoyage manuel.
Aucun ordre chronologique de parcours ni achèvement en un passage n'est garanti.

### Fenêtre avant époque GNSS (0058)

Les trames conservées pour amorcer une période sont limitées à 1 Mio et 4 096
trames par fenêtre. Un dépassement vide et invalide la fenêtre jusqu'à la prochaine
frontière d'époque décodée ; elle ne sert pas à ouvrir une nouvelle période.
L'événement est journalisé. Une période déjà ouverte conserve son écriture brute.
La fenêtre précédente et la courante sont distinctes ; cette borne ne prétend
pas borner toute la mémoire du décodeur GNSS. Le test injecte 10 000 fragments
sans frontière puis vérifie le refus et la reprise sur une fenêtre complète.

### Publication occupée (0059)

Une sortie garde désormais le handle de son travail de fermeture/envoi, au lieu
de lancer des tâches détachées. Une publication encore active interdit d'en empiler
une autre ; le tampon de la période fermée est gardé pour reprise au démarrage,
avec avertissement. La réception peut poursuivre la nouvelle période. À fermeture
du flux, la tâche active est attendue même si le tampon courant n'a pas pu ouvrir.
La reprise différée n'est pas un envoi automatique garanti : elle conserve les
limites de la reprise existante. Le délai d'arrêt peut inclure celui de rclone.
Le test bloque un travail, refuse 100 admissions, puis vérifie la reprise.

### Deux passes cohérentes (0060)

Les deux lectures conservent le même descripteur et la même longueur initiale.
Les ajouts ultérieurs au tampon restent pour la publication suivante. Une
troncature est refusée ; les empreintes SHA-256 des deux lectures doivent
correspondre avant publication du temporaire. Cela vérifie les octets effectivement
lus, sans prétendre verrouiller le fichier contre un écrivain externe.
Test : ajout après ouverture, remplacement du nom, modification des octets et
troncature ; les deux premiers gardent le cliché, les deux derniers sont refusés.

### Reprise après arrêt (0061)

Inventaire Linux hors boucle asynchrone, limité à 16 384 entrées et 32 candidats.
Seules les périodes strictement passées, alignées et correspondant au dossier du
jour sont reprises. Les dossiers et fichiers sont ouverts sans suivre de liens ;
la reprise garde le dossier source ouvert jusqu'au nettoyage. Après publication,
le type, l'identité et la longueur sont revérifiés avant suppression. Un tampon
sans observations est conservé pour examen, au lieu d'être effacé sur résultat zéro.
La reprise automatique refuse hors Linux. Une course entre la dernière vérification
et unlink dans le dossier autorisé reste possible ; aucun verrou contre les écrivains
externes n'est revendiqué. Le budget porte sur l'inventaire, pas sur la durée de
lecture des fichiers. La fermeture normale et les erreurs flush restent à revoir.

### Erreurs d'écriture du tampon (0062)

Un échec d'écriture est mémorisé pour la période. Le vidage périodique et la
fermeture vérifient leurs résultats ; une période en erreur n'est pas clôturée
comme un succès ni envoyée/nettoyée par cette clôture. Le tampon sur disque est
conservé. Ce drapeau est local au processus : la reprise ultérieure ne peut pas
reconstituer des octets perdus, et aucun engagement de zéro perte n'est revendiqué.
Une publication déjà commencée avant l'erreur reste à distinguer du nouvel état.
Tests avec écrivain défaillant, données en attente et cas normal ; aucun disque
ni service réel mis en défaut.

### Fermeture normale ancrée (0063)

Le tampon est ouvert en lecture-ajout et son descripteur est conservé après vidage.
La fermeture normale partage la publication/nettoyage de la reprise : identité et
longueur vérifiées avant et après publication dans le dossier retenu. Un fichier
remplacé reste intact et interdit la publication depuis cette clôture. Le test de
chaîne complet a détecté le mode écriture seule initial, corrigé avant livraison.
Tests de remplacement, reprise, fermeture complète et octets RINEX passent.
La course finale vérification/unlink dans le dossier autorisé n'est pas revendiquée
résolue ; la qualification reste locale Linux.

### Résultats en arrière-plan et erreurs récentes (0064)

Chaque sortie porte une révision locale, avancée aux changements de période et
aux erreurs d'écriture. Un succès de publication/envoi commencé avant cette
révision ne peut plus effacer l'erreur récente ni remplacer ses compteurs. Les
échecs restent signalés. Le contrôle s'effectue dans la mise à jour verrouillée
de l'état de sortie. Il ne rend pas atomique le contenu des fichiers avec leur
état affiché et ne constitue pas une preuve de complétude des observations.
