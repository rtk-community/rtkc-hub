# Contrôler les livraisons du Hub en local

Utiliser Python 3.11 ou plus récent, sans optimisation des instructions de contrôle. Les exemples partent de la racine du dépôt. Remplacer la variable `CASTER_HUB` par le chemin local de l’exécutable du Hub à vérifier. Les scénarios démarrent leur propre processus temporaire sur la boucle locale. Les sources et les abonnements sont fictifs.

Pour les scénarios de transport ci-dessous, seul `test_temoin.py` est autonome, sans réseau ni exécutable à fournir. Il est rejoué par `make essai-temoin-rtcm` depuis `c/rtkc-hub`, et donc par `make check`. Les autres scénarios de transport demandent l’exécutable du Hub et se lancent à la main. La série `--incident-journal` dure plus d’une minute. Sa partie « collecteur absent » est aussi rejouée, sans attente, par `make essai-export-journal`.

## Réception transparente

```sh
python3 -B scripts/temoin_rtcm/test_temoin.py
python3 -B scripts/temoin_rtcm/reception.py --caster "$CASTER_HUB"
```

Le test ouvre deux abonnements, vérifie les réponses NTRIP 1 et 2, puis compare les octets reçus aux octets émis, pour quatre combinaisons de références 1005 et 1006. Une référence absente dans les deux copies doit être détectée, même si les copies sont identiques. Les types MSM et les longueurs servent à reconnaître le transport. Le contenu n’a aucune valeur géodésique. Les contrôles négatifs altèrent des copies en mémoire.

Pour deux captures locales brutes de la même fenêtre sans en-tête, sur un point sans conversion, utiliser `python3 -B scripts/temoin_rtcm/temoin.py entree.rtcm3 rover.rtcm3`. Les fichiers doivent être ordinaires et distincts, fermés, d’au plus 8 Mio chacun. Le code de sortie vaut 0 si les contrôles de structure et la concordance passent, 1 si un écart ou une absence de référence mérite examen et 2 si l’entrée est inexploitable. Deux fenêtres décalées peuvent produire un écart sans perte de transport. Ne pas publier les captures.

## Unités numérotées

```sh
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB"
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --palier
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree --palier
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --encadree --incident-journal "$EXPORT_JOURNAL"
```

Le test court dure quatre secondes utiles sur vingt lecteurs. L’option `--palier` ajoute la qualification directe de l’instrument, puis 200 lecteurs, une minute de chauffe, cinq minutes utiles et dix secondes de vidange. Avec `--incident-journal`, préciser le chemin local de `mh-export-journal`. Cette série distincte mesure 90 secondes utiles dont 60 d’indisponibilité du collecteur local. Elle vérifie aussi la reprise des événements. Le p99 est calculé par rang supérieur. La charge CPU est celle du générateur pendant la fenêtre utile et exclut le service.

## Contrôle du découpage

Le motif brut contient volontairement la suite D3 D4 D5. La mention RAW dans le catalogue est descriptive. Pour transporter des octets opaques, le banc inscrit ses vingt points fictifs dans `raw_mountpoints`. La série `--encadree` et les deux témoins conservent le découpage RTCM ordinaire.

Le mode brut ne décode et ne transforme aucune trame. Ne pas l’appliquer aux corrections qui doivent être filtrées. Le banc n’emploie ni filtre, ni conversion, ni NEAR. Les réglages de déploiement ne sont jamais modifiés.

```sh
python3 -B scripts/temoin_rtcm/decoupage.py --caster "$CASTER_HUB"
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --temoin-decoupage
python3 -B scripts/essai-transport-local.py --caster "$CASTER_HUB" --motif-sans-d3
```

Le premier diagnostic vérifie les octets à la réception. Sans déclaration brute, le découpeur attend une trame candidate de 219 octets à partir de l’offset 228. Il livre d’abord 228 octets sur 250. Au bout d’une seconde, le diagnostic envoie les 197 octets complémentaires, puis vérifie la restitution des 447 octets dans l’ordre. En brut, les 250 premiers octets doivent déjà être arrivés avant la suite. Cette expérience indépendante n’ajoute aucun octet au banc de charge.

Le deuxième appel est un témoin négatif. Le résultat attendu est un code de sortie 1 et 300 unités complètes sur 320 avant l’échéance. Le dernier appel conserve la même configuration et remplace uniquement D3 par D2 dans le motif fixe. Les 320 unités sont alors attendues. Garder les deux résultats avec leurs codes de sortie.

## Vigie et continuité des corrections

Les essais suivants utilisent le lecteur du Hub C et les outils de ce dossier. Le programme de comparaison en aval reste dans le banc et écrit uniquement des lignes JSON sur sa sortie standard. Il ne se connecte à aucune base de données.

Depuis la racine, avec les dépendances des essais Vigie disponibles (PostgreSQL, Node.js, Playwright Core et Chromium, Python 3, compilateur C23 et Valgrind), exécuter sous un compte non privilégié dans un environnement limité à la boucle locale. Ces cibles de contrôle sont rattachées à `make check`, sauf celle de Valgrind qui appartient à `make valgrind`.

```sh
make -C c/rtkc-hub test-temoin-qc check-qc-attente vigie-continuite-check essai-vigie-continuite
make -C c/rtkc-hub test-temoin-qc-valgrind
make -C c/rtkc-hub build/test-qc-san
c/rtkc-hub/build/test-qc-san
```

La cible Vigie lance les trois essais JavaScript et `test_suivi.py`. L’essai de bout en bout utilise `tools/base_jetable.sh` pour appliquer les migrations sur des bases neuves, exécuter `test_reseau.sql` et `test_suivi.sql`, puis ouvrir Signal et la fiche sous Chromium. La page virtuelle est testée séparément.

### Banc facultatif avec le programme Station

Ce banc se lance à la main. Aucune cible `make` ni la CI ne le rejoue : il demande un programme de la Station, un compte non privilégié et un espace réseau isolé, et chaque scénario dure deux à trois minutes. Le relancer après une modification du témoin QC, de la télémétrie des Stations ou des outils de ce dossier.

Préparer les programmes du Hub et du caster du dépôt local. Placer les programmes de PostgreSQL dans le PATH. Définir STATION avec le chemin absolu du binaire C de la Station qui prend en charge les sorties NTRIP et la télémétrie vers le Hub. Le pourcentage de disque utilisé est vérifié lorsqu’il est transmis. Seuls des points de montage et comptes fictifs sont créés dans le dossier temporaire.

```sh
make -C c/rtkc-hub -j4 all
sh scripts/caster-c23.sh
test -x "$STATION"
python3 -I -B scripts/temoin_rtcm/essai_flotte.py --station "$STATION"
python3 -I -B scripts/temoin_rtcm/essai_chaine.py --station "$STATION" --aval
```

Les deux scénarios refusent de démarrer sous le compte root ou si une interface autre que lo existe. Les exécuter successivement avec lo active dans un espace réseau Linux isolé. Le premier vérifie la découverte sans liaison préalable, les droits, la disparition puis le retour d’une base et la reprise après trois époques manquantes puis 23 secondes de gel à 10 Hz. Le second compare la référence locale à ce que reçoit le client TLS après trois suppressions et cent répétitions simulées en aval. Sans l’option `--aval`, ces défauts sont appliqués à la source. `suivi.py` traite les flux de ce banc sur ses descripteurs ouverts, sans aucun dépôt dans Vigie.
