# Préparer les séries A à E hors ligne

Depuis ce dossier, utiliser `python3 preparer.py` pour obtenir le plan JSON ou `python3 preparer.py parametres.json` pour préciser un profil. Le script ne lit que ce fichier et écrit sur la sortie standard. Il ne lance aucun service et n’exécute aucun scénario. Un plan ne constitue jamais une autorisation de mesure.

## Ordre et preuves

Le premier contrôle porte sur le repos, sans base ni rover. Viennent ensuite les deux passages courts sur le petit serveur, avant puis après les corrections de coût. Ne comparer que les points communs, au moins trois paires, en alternant les versions pour les répétitions. Chaque palier supérieur reste conditionnel. Les listes de points décrivent le programme complet prévu avant le départ.

Employer un fichier par profil, révision et répétition. Les profils sont `pi4-simule`, `pi4`, `pi5`, `petit`, `intermediaire` et `grand`. Les paramètres facultatifs `graine` et `paires` fixent la reproductibilité. Les preuves synthétiques suivantes illustrent le format, sans valeur de mesure.

```json
{
  "profil": "petit",
  "graine": 1,
  "paires": 3,
  "repos": [{"n": 0, "code": 0, "complet": true, "critere_ecrit": true}],
  "avant": [{"n": 100, "code": 4, "complet": false, "critere_ecrit": null}]
}
```

Les listes `repos`, `avant`, `apres` et `progression` contiennent les verdicts consécutifs fournis par le relecteur. Au repos, le critère écrit porte sur l’absence de fausse alerte. Pour une flotte il inclut la règle stricte des coupures. Un refus, une divergence, un relevé incomplet ou un critère inconnu interrompt la liste. Une reprise demande une autre série. `b2_b3` confirme la présence des deux corrections avant le second passage. La preuve du dernier palier valable de B n’est utilisée qu’à la fin de la série ou au premier arrêt.

## Variantes à fixer avant le départ

- A reprend les effectifs historiques. B progresse de 1 à 10 000. Les appels suivent les cadences du générateur du banc. Les effectifs supérieurs à 500 attendent la fin des deux campagnes courtes.
- C retient le dernier effectif valable de B. Fixer `lecteur_ms`, intervalle de lecture supérieur à la seconde. La variante lente concerne un lecteur sur vingt, arrondi à l’entier inférieur avec un minimum de un.
- D isole neuf activités. Le dictionnaire `volumes` associe à chaque activité du plan une quantité entière positive dans son unité. Les appareils Décipède sont simulés. PPP et SSR sont étudiés séparément.
- E reprend l’effectif stable après validation explicite des essais courts par `courts_valides`. Fixer `purge_min_utc` et `sauvegarde_min_utc` en minutes depuis minuit UTC. Après 24 h, observer 30 min au repos.

Une valeur nulle au sens JSON indique une préparation incomplète. Les séries restent « non jouées », y compris lorsque toutes les valeurs sont renseignées. Conserver séparément les paramètres de l’environnement retenu, les versions, les preuves et les journaux agrégés du protocole.

Pour vérifier les règles sans aucune charge, lancer `python3 -B test_scenarios.py`. Les essais emploient uniquement des nombres et verdicts fabriqués.
