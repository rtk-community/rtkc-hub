# Rapport technique du Hub

Dans **Système → Serveur → Entretien**, un administrateur choisit **Voir le rapport…**. Le raccourci **Fonctions → Rapport technique** mène au même endroit, même si aucun relevé n'est encore arrivé. La lecture reste possible pendant une mise à jour. Le téléchargement reprend le texte affiché sans autre lecture.

Le fichier reste local. Relisez-le avant de le transmettre. Deux rapports du même serveur peuvent se reconnaître. **Signaler un problème** prépare un formulaire public avec la version, une catégorie de machine et les codes des signes à revoir. Seul **Ouvrir GitHub** ouvre le lien. Le fichier n'est jamais joint automatiquement. Pour une faille de sécurité, suivez [la procédure privée](../../SECURITY.md).

## Format 1

Le fichier UTF-8 est en français, avec fins de ligne LF, 110 colonnes et 64 Kio au maximum. Il commence par `RAPPORT TECHNIQUE RTKC`, le numéro du format, le produit, la version, la date UTC et la période observée. La version est celle de compilation, suivie de `-rc.N` quand l'étiquette installée, relevée par l'agent de la machine, est une version candidate de ce numéro. Un relevé de plus d'une heure, ou une machine muette depuis dix minutes, ne comptent pas : le hub a pu être mis à jour depuis. La dernière ligne est `FIN DU RAPPORT`. Si elle manque, la copie est incomplète.

Les rubriques apparaissent toujours dans cet ordre. Signes, Machine, Mémoire des programmes, Retards, Reconnexions, Redémarrages, Essais internes, Files et tâches, Disque et sauvegardes, Horloge, Erreurs comptées, Ce que ce fichier ne dit pas. Un nouveau titre, mot de niveau ou changement d'unité impose un nouveau numéro de format. Les ajouts de lignes restent compatibles.

Les cinq niveaux sont **GRAVE**, **À SURVEILLER**, **RIEN VU**, **PAS ASSEZ DE DONNÉES** et **NON MESURÉ**. Un nombre absent s'écrit « inconnu ». Une lecture en échec s'écrit « illisible ». Le reste du bilan demeure consultable. « RIEN VU » porte uniquement sur les observations disponibles.

Une explication fixe sous chaque signe précise les mesures retenues. Une lecture incomplète empêche le bilan « RIEN VU » sans masquer un avertissement observé. Les alertes ouvertes depuis sept jours et celles encore en cours, même plus anciennes, sont comptées séparément.

Le contrôle `rapport-technique-check` vérifie les empreintes des trois fichiers communs dans `rapport-technique.sha256`. Reprendre ensemble les trois fichiers et ce manifeste, à chemins relatifs identiques, lors du portage.

## Repères initiaux

Ces seuils sont testés sur des données fabriquées. Leur pertinence reste à confirmer en exploitation. Un Mo représente 1 048 576 octets.

| Signe | À surveiller | Grave |
| --- | --- | --- |
| Mémoire | Depuis le dernier démarrage, 48 h et 20 points au moins, hausse d'au moins 15 % et 50 Mo, r² ≥ 0,7 et au moins un quart de la hausse dans la seconde moitié | Même hausse avec limite atteinte dans moins de 7 jours |
| Retards | Médiane des 24 h au moins double des 6 jours précédents et hausse d'au moins 300 ms, ou 1 000 ms pour les bases | Au moins cinq fois et 2 000 ms de plus |
| Reconnexions | Au moins 10 connexions d'une même base en 24 h | — |
| Redémarrages | Au moins 3 démarrages de la machine ou relances automatiques du même programme en 7 jours, après 24 h de suivi | 3 relances automatiques du même programme en 24 h |
| Essais internes | Au moins 5 % de résultats en échec parmi au moins 20 résultats en 24 h, essais actifs uniquement | Au moins 20 % |
| Machine | Température ≥ 70 °C ou mémoire ≥ 80 % | Température ≥ 80 °C, mémoire ≥ 92 % ou bridage actuel |
| Disque | Occupation ≥ 80 %, SMART à vérifier ou 95 % prévus dans moins de 30 jours | Occupation ≥ 90 %, SMART en défaut ou 95 % prévus dans moins de 3 jours |
| Horloge | Non synchronisée maintenant ou sur plus de 10 % des relevés connus | — |
| Files | Au moins 1 h d'attente ou perte dans la file du journal du back-office | Au moins 6 h d'attente |
| Tâches | Agent muet 10 min, contrôle qualité muet plus de 5 min avec bases suivies et actives, purge en retard de 2 jours ou copie hors machine absente ou ancienne | Agent muet 24 h |

## Lecture et limites

`GET /api/v1/host/technical-report` demande un administrateur humain. Une seconde génération simultanée reçoit 409. Chaque groupe de lectures s'exécute en lecture seule avec un délai SQL de 3 s au plus et un budget global de 20 s pour démarrer les lectures. La réponse ne doit pas être mise en cache.

Un instantané toutes les deux heures sur quatorze jours donne au plus 168 points. Une recréation de conteneur coupe la série de mémoire. Les relances manuelles ou les mises à jour sont comptées séparément. Le compteur Docker et l'âge de la machine donnent des minima. La mémoire comprend le cache actif. Les bases de données, les services météo et les services non identifiés sont affichés sans jugement de pente. Le détail est borné à 48 services et 128 essais. La prévision du disque demande trois jours. La taille des tables est ponctuelle.

Les retards comparent au minimum 6 et 24 tranches de trois heures. Pour les bases, la lecture prend le dernier point des deux minutes avant une heure pleine et retient les bases présentes dans les deux périodes. Les connexions de sources distinctes sont dédupliquées. Aucune statistique sur les clients n'est incluse.

Les seules chaînes variables admises viennent de listes fermées ou de nombres relus. Le rapport ignore les identités, les coordonnées, les erreurs brutes, les noms de montage et la configuration. Le compteur de messages perdus appartient au seul processus du back-office et repart à zéro à son démarrage.

## Essais

Depuis `c/rtkc-hub`, lancer `make rapport-technique-check rapport-technique-valgrind essai-rapport-technique vigie-rapport-technique-check`. Les deux derniers essais nécessitent respectivement PostgreSQL temporaire et Chromium.
