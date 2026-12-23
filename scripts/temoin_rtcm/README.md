# Contrôler les livraisons du Hub en local

Utiliser Python 3.11 ou plus récent, sans optimisation des instructions de contrôle. Les exemples partent de la racine du dépôt. Remplacer la variable `CASTER_HUB` par le chemin local de l’exécutable du Hub à vérifier. Les scénarios démarrent leur propre processus temporaire sur la boucle locale. Les sources et les abonnements sont fictifs.

## Réception transparente

```sh
python3 -B scripts/temoin_rtcm/test_temoin.py
python3 -B scripts/temoin_rtcm/reception.py --caster "$CASTER_HUB"
```

Le test ouvre deux abonnements, vérifie les réponses NTRIP 1 et 2, puis compare les octets reçus aux octets émis, pour quatre combinaisons de références 1005 et 1006. Une référence absente dans les deux copies doit être détectée, même si les copies sont identiques. Les types MSM et les longueurs servent à reconnaître le transport. Le contenu n’a aucune valeur géodésique. Les contrôles négatifs altèrent des copies en mémoire.

Pour deux captures locales brutes de la même fenêtre sans en-tête, sur un point sans conversion, utiliser `python3 -B scripts/temoin_rtcm/temoin.py entree.rtcm3 rover.rtcm3`. Les fichiers doivent être ordinaires et distincts, fermés, d’au plus 8 Mio chacun. Le code de sortie vaut 0 si les contrôles de structure et la concordance passent, 1 si un écart ou une absence de référence mérite examen et 2 si l’entrée est inexploitable. Deux fenêtres décalées peuvent produire un écart sans perte de transport. Ne pas publier les captures.

## Unités numérotées

```sh
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree --palier
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree --incident-journal "$EXPORT_JOURNAL"
```

Le test court dure quatre secondes utiles sur vingt lecteurs. L’option `--palier` ajoute la qualification directe de l’instrument, puis 200 lecteurs, une minute de chauffe, cinq minutes utiles et dix secondes de vidange. Avec `--incident-journal`, préciser le chemin local de `mh-export-journal`. Cette série distincte mesure 90 secondes utiles dont 60 d’indisponibilité du collecteur local. Elle vérifie aussi la reprise des événements. Le p99 est calculé par rang supérieur. La charge CPU est celle du générateur pendant la fenêtre utile et exclut le service.

Sans `--encadree`, l’essai court injecte un motif brut contenant l’octet D3. Ce scénario peut échouer si des unités restent incomplètes à échéance. L’option `--motif-sans-d3` remplace uniquement cet octet du motif fixe par D2 dans un essai court distinct. Conserver les deux résultats. Un retour non nul signale une divergence ou un budget dépassé.
