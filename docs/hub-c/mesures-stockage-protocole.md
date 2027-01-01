# Mesurer le stockage des contrôles de qualité et du ciel

Cette comparaison porte sur des tables PostgreSQL jetables et des valeurs fabriquées.
Elle ne mesure ni la capacité du réseau ni le débit du caster.

## Données et ordre des opérations

1. Relever le commit du hub, la version de PostgreSQL, son fuseau et la taille des blocs.
   Utiliser les mêmes migrations, index et paramètres avant et après le résumé.
2. Préparer sur la boucle locale trois bases fictives et quatre jours de mesures par base.
   Reprendre les fenêtres de dix secondes du contrôle qualité de `tools/essai_qc_resume.sh`.
   Ajouter une observation du ciel par minute, avec douze satellites et deux signaux par
   satellite. Faire varier le signal, les pertes de verrouillage et les statistiques de cadence.
   Les cas particuliers ne participent pas aux mesures de place.
3. Relever séparément les octets de chaque relation avec `pg_total_relation_size`, index et
   stockage TOAST compris, après `VACUUM FULL` sur les copies jetables. Relever aussi le nombre
   de lignes et les bornes temporelles. Répéter après le résumé de deux jours sur quatre,
   en conservant exactement les mêmes mesures et sans nouvelle acquisition.
4. Donner les octets et les Mio par base et par jour, divisés par douze journées de base.
   Signaler les heures incomplètes qui restent détaillées. Le gain est la différence divisée
   par la taille avant résumé. Les octets de la table vide ne sont pas soustraits.
   Une purge ordinaire réutilise la place libérée sans forcément la rendre au système.
   En exploitation, cette procédure ne demande aucun `VACUUM FULL`.
5. Si les tables sont partitionnées, additionner les partitions, y compris les anciennes et
   celle par défaut. Inclure les mêmes index et décrire la transition. Comparer à données
   identiques. Une partition vide ne constitue pas un gain de place.

## Vérifications préalables à l’interprétation

- Garder un témoin avant purge. Vérifier les totaux, les moyennes pondérées par le nombre
  de valeurs présentes, les valeurs manquantes, le dernier instantané et les limites des heures.
  Une donnée absente ne vaut pas zéro. Vérifier aussi les rapports sur une journée UTC.
- Vérifier une seconde purge, une mesure tardive, l’arrêt d’une transaction en cours et la
  reprise. Un hub sans réglage de détail garde son historique à la mise à jour.
- Lire les séries dans l’API et les pages sur ordinateur et téléphone. Distinguer visiblement
  les périodes résumées. Une observation ancienne ne doit pas devenir une position actuelle.
- Conserver les sorties même en cas d’écart. Une mesure incomplète ou une perte inattendue
  ne permet pas de conclure. Ne pas extrapoler une taille de production à partir de ces données.
