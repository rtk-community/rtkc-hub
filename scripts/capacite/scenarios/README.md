# Préparer les séries A à E hors ligne

Depuis ce dossier, utiliser `python3 preparer.py` pour obtenir le plan JSON ou `python3 preparer.py parametres.json` pour préciser un profil. Le script ne lit que ce fichier et écrit sur la sortie standard. Il ne lance aucun service et n’exécute aucun scénario. Un plan ne constitue jamais une autorisation de mesure.

## Ordre et preuves

Le premier contrôle porte sur le repos, sans base ni rover. Viennent ensuite les deux passages courts sur le petit serveur, avant puis après les corrections de coût. Ne comparer que les points communs, au moins trois paires, en alternant les versions pour les répétitions. Chaque palier supérieur reste conditionnel. Les listes de points décrivent le programme complet prévu avant le départ.

Employer un fichier par comparaison avec toutes les répétitions. Les profils sont `pi4-simule`, `pi4`, `pi5`, `petit`, `intermediaire` et `grand`. Les paramètres facultatifs `graine` et `paires` fixent la reproductibilité. Les preuves synthétiques suivantes illustrent le format, sans valeur de mesure.

```json
{
  "profil": "petit",
  "graine": 1,
  "paires": 3,
  "repos": [{"machine": "petit", "revision": "de5d30a", "n": 0, "code": 0, "complet": true, "critere_ecrit": true}],
  "avant": [[{"machine": "petit", "revision": "de5d30a", "n": 100, "code": 4, "complet": false, "critere_ecrit": null}]]
}
```

Les listes `repos` et `progression` et chaque passage de `avant` ou `apres` contiennent les verdicts consécutifs fournis par le relecteur. Au repos, le critère écrit porte sur l’absence de fausse alerte. Pour une flotte il inclut la règle stricte des coupures. Un refus, une divergence, un relevé incomplet ou un critère inconnu interrompt la liste. Une reprise demande une autre série. `corrections_presentes` confirme la présence des deux corrections avant le second passage. La preuve du dernier palier valable de B n’est utilisée qu’à la fin de la série ou au premier arrêt.

Chaque côté contient une liste de passages sur le profil petit, dans l’ordre des paires (trois au minimum). Inscrire machine et révision dans chaque ligne. La preuve se saisit côté avant puis côté après, quel que soit l’ordre réel des passages. Un échec établi et documenté (1) termine un passage. Les codes 2 (lancement), 3 (banc saturé), 4 (non concluant), les lacunes et les divergences ne valident pas la campagne. Les paliers communs effectivement joués sont listés par paire, échec établi inclus.

## Variantes à fixer avant le départ

- A reprend les effectifs historiques. B progresse de 1 à 10 000. Les appels suivent les cadences du générateur du banc. Les effectifs supérieurs à 500 attendent la fin des deux campagnes courtes.
- C retient le dernier effectif valable de B. Fixer `lecteur_ms`, intervalle de lecture de 1 001 à 5 000 ms (2 000 par défaut). La variante lente concerne un lecteur sur vingt, arrondi à l’entier inférieur avec un minimum de un.
- D isole neuf activités. Le dictionnaire `volumes` associe à chaque activité du plan une quantité entière positive dans son unité. Les appareils Décipède sont simulés. PPP et SSR sont étudiés séparément.
- E reprend l’effectif stable après validation explicite des essais courts par `courts_valides`, `c_valide` et `d_valide`. Fixer `purge_min_utc` et `sauvegarde_min_utc` en minutes depuis minuit UTC. Après 24 h, observer 30 min au repos.

Une valeur nulle au sens JSON indique une préparation incomplète. Les séries restent « non jouées », y compris lorsque toutes les valeurs sont renseignées. Conserver séparément les paramètres de l’environnement retenu, les versions, les preuves et les journaux agrégés du protocole.

Pour vérifier les règles sans aucune charge, lancer `python3 -B test_scenarios.py`. Les essais emploient uniquement des nombres et verdicts fabriqués.
