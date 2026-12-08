# Consigne pour un agent : enregistrer STN, STN2, STN3 et lancer le contrôle croisé

À suivre **à la lettre**, sur le PC du propriétaire seulement. Protocole :
`docs/mesures/protocole-quatre-recepteurs.md` ; seuils gelés :
`docs/mesures/seuils-quatre-recepteurs.txt`. Rien ne se fait depuis un agent du cloud.

## 0. Règles

- Lire **seulement** STN, STN2 et STN3 sur crtk.net, en lecture seule (décision du propriétaire du
  15/12/2026). **Jamais STN4**, jamais un autre point de montage STN*, jamais la sourcetable dans un
  dépôt.
- Trois connexions au plus, une par flux ; client NTRIP générique ; **arrêt au premier refus**
  (code HTTP autre que 200, `ERROR - Bad Password`, `SOURCETABLE` au lieu du flux, ou message des
  exploitants) : ne pas réessayer, prévenir le propriétaire.
- Fichiers **hors de tout dépôt** : `~/mesures-hors-depot/` ; jamais commités ni partagés. Source à
  citer dans les résultats : « Centipede-RTK ».
- Rien à changer sur la station d'essai pour cette mesure.

## 1. Construire l'outil (commit du gel ou plus récent, sans changement de `c_port/controle-recepteurs/`)

```bash
git fetch origin && git switch --detach origin/travail/controle-recepteurs
make -C c_port/controle-recepteurs normes
```

Noter le commit (`git rev-parse HEAD`) dans les résultats.

## 2. Séance de réglage (1 h, jour J)

Vérifier d'abord, flux par flux, que la réponse est `200` (en-têtes seulement) :

```bash
mkdir -p ~/mesures-hors-depot/reglage
for m in STN STN2 STN3; do
  curl -sS -o /dev/null -D - --max-time 10 -H 'Ntrip-Version: Ntrip/2.0' -A 'NTRIP generic' \
    "http://crtk.net:2101/$m" | head -n 1
done
```

Si les trois disent `200`, enregistrer une heure, les trois en même temps :

```bash
for m in STN STN2 STN3; do
  curl -sS --max-time 3600 -H 'Ntrip-Version: Ntrip/2.0' -A 'NTRIP generic' \
    -o ~/mesures-hors-depot/reglage/$m.rtcm "http://crtk.net:2101/$m" &
done; wait
sha256sum ~/mesures-hors-depot/reglage/*.rtcm
```

Puis lancer l'outil (date du jour J) :

```bash
B=c_port/controle-recepteurs/build/normes-gcc
$B/controle-recepteurs --date AAAA-MM-JJ --seuils docs/mesures/seuils-quatre-recepteurs.txt \
  --texte ~/mesures-hors-depot/reglage/resultat.txt --json ~/mesures-hors-depot/reglage/resultat.json \
  ~/mesures-hors-depot/reglage/<STN>.rtcm ~/mesures-hors-depot/reglage/<STN2>.rtcm ~/mesures-hors-depot/reglage/<STN3>.rtcm
```

Le réglage sert à vérifier la chaîne : trames lues, CRC justes, messages présents, **éphémérides
présentes** (sinon le verdict est « non concluant » : prévenir le propriétaire, la suite est une
action réelle sur la station d'essai, à décider par lui, pas avant le 18/12/2026). **Ne changer aucun seuil.**

## 3. Épreuve (24 h, une seule fois)

Le premier jour UTC complet qui commence au moins 48 h après la fin du réglage : même commande,
de 00:00 à 24:00 UTC (`--max-time 86400`, lancée juste avant minuit UTC et arrêtée à 24:00), dans
`~/mesures-hors-depot/epreuve/`. Coupure de plus de 10 min d'un flux : épreuve déclarée « non
concluante », avec sa cause ; recommencer le jour UTC complet suivant et le dire.

## 4. Résultats

Une branche `travail/mesure-quatre-recepteurs` avec `docs/mesures/resultats-quatre-recepteurs.md` :
commit de l'outil, empreintes SHA-256 des fichiers, verdict, puis pour chaque paire et chaque
récepteur chaque critère (valeur, seuil, passé ou non), chaque signal séparément, la liste des
sauts entre récepteurs ; le texte et le JSON de l'outil joints. **Jamais les fichiers de flux,
jamais une position absolue.** Source citée : « Centipede-RTK ». Prévenir le propriétaire.
