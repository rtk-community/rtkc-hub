# R8. Intégrité : ce que le hub dit, et ce qu'il ne dit pas

**Objet.** Donner à un rover — et surtout à un drone ou un engin automatique — des indices honnêtes
sur la fiabilité des corrections, sans jamais laisser croire à une garantie.

## Ce que chaque réponse et chaque événement portent

| Indice | Source | Limite |
| --- | --- | --- |
| âge des corrections (`age_s`) | caster | ne dit rien de leur justesse |
| santé de la base (`health`, `state`) | QC du hub (fenêtres de 10 s) | statistique, en retard de quelques secondes |
| fraîcheur (`fresh`) | caster | une base fraîche peut être fausse |
| génération de référence | registre du hub (document 4) | dit qu'une coordonnée a changé, pas qu'elle est juste |
| verdict de position du réseau | contrôle croisé entre bases (document 9) | `stable` = rien d'anormal vu, pas une preuve |
| ligne de base (`baseline_km`) | GGA du rover et coordonnée de la base | dépend de la GGA annoncée |

## Ce que le hub ne fournit pas

- **Aucune précision ni intégrité de position** du rover : ni « 2 cm », ni rayon de protection, ni
  probabilité de faute. Un état « fixe » annoncé dans une GGA n'est pas vérifié par le hub.
- **Aucune certification** pour un usage critique (aviation, guidage autonome, sécurité des
  personnes). Ces indices aident une application à décider ; ils ne remplacent ni les règles de
  l'aviation civile, ni les contrôles du pilote automatique, ni ceux de l'opérateur.

## Recommandations aux applications

- Afficher l'âge des corrections et l'état de la base servie à côté de la qualité de position.
- Traiter `base_degraded`, `base_quarantined` et `reference_changed` (R7) comme des avertissements
  visibles par l'utilisateur.
- Pour un relevé, enregistrer avec chaque point : base servie, génération de référence, âge des
  corrections.
- Pour un drone : refuser un décollage en RTK si la base servie n'est pas `fresh` et `good`, et
  prévoir la perte des corrections en vol (repli autonome, PPK après coup, R9).

## Côté hub

Les indices existent (QC, contrôle de position, générations). Ce document fixe ce qu'on en dit.
Reprend les limites écrites avec un agent le 1/11–2/11 : aucune précision ni intégrité GNSS déduite
d'un état FIX, d'un score, d'un avis ou du nombre de stations.
