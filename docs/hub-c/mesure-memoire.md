# Mémoire du Hub et des Stations en service continu

Ce protocole de diagnostic distingue une montée au démarrage, un changement de niveau
et une croissance persistante. Il ne modifie aucun critère de capacité ou de publication.
Les mesures de la journée du 31 décembre 2026 au 1er janvier 2027 sont déjà connues.
Leur relecture est rétrospective. Les règles ci-dessous précèdent les nouveaux profils.

## Conditions

N’utiliser que des sources simulées, un réseau isolé sans routage et des données
temporaires. Conserver les versions, les paramètres, les horodatages et les compteurs
de réception. Aucun autre essai lourd en parallèle. Une interruption arrête le passage.
Conserver alors le relevé partiel sans raccorder deux passages. Un essai court de bon
fonctionnement du collecteur ne compte jamais dans la durée annoncée.

- Journée de référence de 24 h. Un Hub et quatre Stations. Une ligne par service et par
  minute. Vérifier la continuité des 1 440 fenêtres, les redémarrages et les reconnexions.
  Comparer la première et la dernière heure par médiane et publier toutes les médianes de
  15 minutes. Les incidents et tâches périodiques figurent à côté des mesures.
- Contrôle qualité (QC). Pendant 60 minutes, quatre bases locales fictives distinctes,
  une époque par seconde et par base, même jeu de messages et même cadence pendant tout
  le passage. Un serveur NTRIP factice en boucle locale et une base PostgreSQL jetable.
  Démarrer le chronomètre quand les quatre lecteurs sont connectés. Vérifier le nombre
  d’époques servies, les écritures QC pour chaque base et la continuité des connexions.
  Une perte de source invalide le passage. Pas d’archivage brut ni d’interface ouverte.
- Station. Deux passages distincts de 120 minutes, l’un avec l’allocateur d’origine,
  l’autre avec une seule arène (`MALLOC_ARENA_MAX=1`), sans changer l’installation.
  Même binaire, même graine et un récepteur synthétique à 1 Hz avec une sortie TCP lue
  en continu. Le premier message 1077 fixe le départ. Comparer les minutes 1 à 15
  et 106 à 120. Ce profil isole le programme et ne reproduit pas tout le réseau de 24 h.

## Compteurs et attribution

1. Relever chaque minute les pages résidentes (RSS), la part proportionnelle (PSS),
   sa composante anonyme, celle des fichiers et celle de mémoire partagée lorsque
   `smaps_rollup` les expose. Conserver aussi les tailles privées et partagées.
2. Sur la Station et QC, enregistrer les allocations et les libérations avec heaptrack,
   avec symboles de débogage. Relever toutes les dix secondes l’état des arènes de la
   bibliothèque C par `mallinfo2`. Distinguer les blocs utilisés, les réserves libres
   et les allocations par mappage. Les réserves de l’allocateur ne sont pas toutes
   résidentes. Ne pas additionner ces grandeurs aux pages du processus.
3. Pour PostgreSQL, sommer les PSS des processus du seul serveur jetable afin de ne pas
   attribuer les pages partagées une fois par processus. Distinguer les pages de fichiers
   et la mémoire partagée. Relever la taille configurée de `shared_buffers` et, lorsque
   la vue `pg_buffercache` est disponible, les tampons utilisés. Ces indicateurs décrivent
   des ensembles qui se recouvrent. La mémoire partagée peut aussi être classée anonyme.
4. Dans les relevés des groupes de contrôle de la journée initiale, `file` comprend
   notamment la mémoire partagée sur fichiers temporaires. Ne pas l’assimiler à un
   cache disque pur. Une composante non enregistrée reste indisponible. Le service
   `host` désigne un programme du Hub, pas la consommation de toute la machine.

## Règle de lecture fixée avant les nouveaux profils

Pour chaque série complète, regrouper les observations par blocs de cinq minutes
(quinze pour la journée). Utiliser la médiane de chaque bloc. Écarter du classement
les quinze premières minutes de mise en route (une heure pour la journée), en les
gardant sur le graphique. Fixer la tolérance de lecture au plus grand de 256 Kio
et 2 % de la médiane des quatre derniers blocs. Appliquer le calcul séparément à
chaque série, en Mio. Ce choix évite de donner un sens à quelques pages isolées.

- **Palier observé** si au moins six blocs consécutifs jusqu’à la fin tiennent
  dans une bande dont l’amplitude totale ne dépasse pas la tolérance. Dater le
  début du plus long intervalle final qui la respecte.
- **Croissance persistante sur le passage** si aucun palier n’est établi, si la
  médiane des trois derniers blocs dépasse celle des trois précédents de plus
  que la tolérance et si au moins quatre des cinq dernières variations sont positives.
- **Non tranché** dans les autres cas et en cas de relevé incomplet. Conserver
  les pointes et les changements de niveau dans le rapport.

Un passage fini ne démontre jamais à lui seul une croissance sans fin. Une montée
de RSS sans hausse correspondante du tas ne prouve pas une fuite. Pour attribuer
un défaut, identifier les piles d’allocation qui accumulent des blocs vivants,
le cycle de vie attendu et la ligne qui omet leur libération. Reproduire le défaut
avant toute correction, puis refaire le même essai. Un solde à l’arrêt ou une
corrélation avec un événement ne suffisent pas.
