# Santé du caster sur les relevés d’endurance

```sh
python3 -B scripts/sante_caster/test_bilan.py
python3 -I -B scripts/sante_caster/bilan.py --demo > exemple.html
python3 -I -B scripts/sante_caster/bilan.py --minutes minutes.jsonl --attendues 10080 > bilan.html
```

Le rapport est un fichier HTML autonome, sans dépendance distante. La démonstration porte la mention « EXEMPLE SYNTHÉTIQUE ». Le format des fenêtres suit le banc d’endurance de #132. Les données restent locales. Les champs libres, noms de compte, positions et PID ne sont pas publiés. Le rapport complète le verdict du banc, qui reste la référence pour les incidents et les reconnexions planifiées.

## Lecture

Chaque ligne JSON représente une minute numérotée à partir de 1. Préciser la durée attendue y compris si la collecte s’est arrêtée. Un doublon ou un ordre invalide interrompt la lecture. Une fenêtre absente reste indéterminée. Une anomalie prouvée prime sur une information manquante.

- Pour le profil synthétique à 1 Hz, signaler moins de 55 époques côté rover, un trou supérieur à 5 s, un 99e centile d’âge au-dessus de 2 s ou une erreur CRC. Le contrôle qualité amont demande au moins 40 époques par base sans erreur CRC. Ces règles ne changent aucun verdict public.
- Le bilan inclut aussi l’état du Hub, le décalage temporel de la collecte au-delà de 2 s et les changements de PID observés. Deux relevés consécutifs du même processus sont nécessaires pour estimer les cœurs consommés. Un changement de PID appelle une vérification des journaux.
- `services.caster.fd` indique les descripteurs ouverts. Les deux champs facultatifs `sessions` et `file_octets` sous `services.caster` ne sont pas fournis par la version initiale du banc. Le rapport laisse un tiret en leur absence. L’extension proposée consiste à enregistrer le nombre de sessions actives et la plus grande file d’écriture d’un rover, sans enregistrer son identité.

## Décisions de mise en service proposées

| Sujet | Preuve recherchée | Décision si la preuve manque |
|---|---|---|
| Réception et filtrage | Aucun écart d’octets en régime stable, aucune fin inventée, essai après rechargement et changement de base | Garder le réglage éprouvé et reproduire avec #133 |
| Bascule et maintenance | Réception confirmée sur le secours, temps du dernier rover et interruption de chaque session | Suspendre le déplacement des admissions selon #134 |
| Reconnexions et ressources | Paliers soutenables et files qui se résorbent, mesures du générateur séparées | Ne pas extrapoler les chiffres du modèle #135 |
| Choix NEAR | Explication du dernier recours, stabilité historique et motifs vérifiés sur plusieurs cadences | Garder la recommandation de #136 en observation seule |
| Retour arrière | Avant activation, tester configuration précédente et précédente version du binaire sur le nœud de secours | Suspendre l’activation si une session existante ou une nouvelle connexion régresse |

Objectifs soumis à revue, sans garantie de production. Pour 99,99 % sur 30 jours, le budget d’interruption est de 259,2 secondes. Des relevés par minute ne suffisent pas à établir ce chiffre. Il faut dater les interruptions de réception, définir le dénominateur, distinguer panne générale et coupures individuelles et publier la couverture des observations. Une semaine d’endurance sans redémarrage imprévu est une étape distincte.

La latence interne visée sous 50 ms au 99e centile demande des horodatages dans le caster. Comptabiliser séparément l’attente volontaire du filtre, avec une cible de 200 ms au maximum. Le pire 99e centile d’âge GNSS affiché concerne les fenêtres observées. Il ne permet de déduire aucun de ces deux temps.
