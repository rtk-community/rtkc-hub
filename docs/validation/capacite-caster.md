# Dimensionner la reprise du service NTRIP

## Scénario reproductible sans réseau

```sh
python3 -B scripts/capacite/test_scenario_caster.py
python3 -B scripts/capacite/scenario_caster.py --dispersion 0
python3 -B scripts/capacite/scenario_caster.py --dispersion 10
python3 -B scripts/capacite/scenario_caster.py --dispersion 60
```

Le modèle suit 1 000 bases et 10 000 rovers logiques. La graine par défaut vaut 42. Chaque rover dispose de deux bases autorisées. Le simulateur connaît directement l’état des sources. Il ne reproduit ni la géométrie, ni le temps de détection du caster, ni les tentatives réseau répétées. Il change de base quand l’autre peut assurer le service et exige trois secondes fraîches avant de préférer à nouveau une base rétablie. En l’absence de meilleure alternative il conserve le dernier choix et décompte les secondes sans correction fraîche.

| Secondes simulées | Incident |
|---|---|
| 10 à 21 | Silence d’une base sur dix |
| 24 à 35 | Répétition d’anciennes observations sur un autre groupe |
| 38 à 49 | Retard persistant |
| 52 à 63 | Alternance de silence et de reprise |
| 65 à 67 | Rejeu sur toutes les bases, y compris les secours |
| 75 | Perte de toutes les connexions puis admissions plafonnées sur le serveur de secours |

## Compromis observé dans le modèle

À 250 admissions par seconde, avec une file d’attente sans abandon, les trois variantes couvrent 180 secondes chacune. La dispersion est uniforme entre zéro et la durée indiquée, bornes incluses. Le pas est d’une seconde. Un client repris au même pas ne cumule aucune seconde de déconnexion.

| Dispersion | Pic de demandes par seconde | File maximale après admissions | Plus longue période sans correction fraîche |
|---|---:|---:|---:|
| 0 s | 10 000 | 9 750 | 39 s |
| 10 s | 984 | 7 250 | 39 s |
| 60 s | 191 | 0 | 60 s |

Une file vide peut donc coïncider avec la pire interruption. Suivre ensemble le délai du dernier rover et la pression sur le serveur. Les 30 000 secondes-rover de rejeu représentent trois secondes pendant lesquelles les dix mille clients reçoivent des données périmées. Elles ne comptent pas comme du service frais.

## Décisions à éprouver sur un banc isolé

1. Mesurer séparément le coût du générateur et du caster. Prévoir des paliers de 10/100, 100/1 000, 500/5 000 et 1 000/10 000 bases/rovers. Vérifier la marge en processeur, mémoire résidente, descripteurs, files d’écriture et bande passante avant chaque palier.
2. Comparer les reconnexions groupées et dispersées à ressources égales. Relever les déconnexions, le temps jusqu’à la première correction valide et les percentiles par rover. Dimensionner un seuil d’admission sur des mesures reproductibles. Ne pas imposer de quota global sur la seule foi de la simulation.
3. Interrompre la montée si les corrections manquent en régime stable, si la file croît sans se résorber, si le générateur sature ou si une limite d’exploitation est atteinte. Redescendre au dernier palier vérifié et isoler la cause.
4. Réserver la campagne de sept jours de #132 à une validation séparée et explicitement déclenchée. Conserver les fenêtres absentes, les incidents et les redémarrages. Le présent outil ne lance aucune charge, aucun processus externe et aucune campagne.
