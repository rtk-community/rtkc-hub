# Mesurer la correction reçue par le rover

## Rejouer sous Linux

Utiliser une préparation de confiance du dépôt. Le banc importe son module de tests et lance son binaire de test dans un dossier temporaire. Aucune destination distante ni configuration en exploitation. Deux sources synthétiques, trois rovers au maximum et des sockets sur la boucle locale.

```sh
B=$(mktemp -d)
sh tools/migration-caster/preparer.sh caster "$B" essais
make -C "$B" build/test/caster
python3 -I -B scripts/continuite/reception.py "$B"
# Avec la fermeture des époques de la PR #121 ou une branche qui la reprend
python3 -I -B scripts/continuite/reception.py "$B" --verifier-fin
```

Le code de sortie vaut zéro lorsque les comparaisons aboutissent. Les temps sont des mesures, sans couperet dépendant de la vitesse de la machine. La dernière ligne est un objet JSON. Les valeurs d’époque identifient les trames synthétiques, elles ne datent pas un flux GNSS réel.

## Ce que prouve l’essai

1. Chaque MSM7 GPS est attendu à l’identique en direct et en MSM4 sur NEAR4 avec l’alias historique `msm7_3`. Un seul envoi est en vol. Le vecteur attendu est encodé avec sa propre longueur et son CRC. Les mesures fines sont nulles afin d’isoler le transport et la sélection du format.
2. En option, une fin Galileo ôtée par le filtre doit fermer le fragment GPS. Un fragment isolé doit arriver en conservant son indicateur de suite.
3. Le retrait du filtre suivi du rechargement laisse le rover existant en MSM4 et rend le MSM7 à une nouvelle connexion. C’est aussi la limite du retour arrière par configuration. Pour revenir au comportement initial sur toutes les sessions, rétablir la configuration précédente, vérifier une connexion témoin puis renouveler progressivement les sessions concernées.
4. Après fermeture de la première source, les deux abonnements NEAR4 doivent recevoir la première époque de la suivante sans nouvelle GGA. La station et l’époque changent. Une reprise tardive est comptée puis signalée comme un échec.

## Interpréter le bilan

| Champ | Mesure |
|---|---|
| `trajet_p99_ms` | 99e valeur sur 100, entre l’envoi local et la lecture de la trame filtrée, horloge monotone. Inclut noyau, ordonnanceur, caster et client. |
| `fragment_ms` | Temps du fragment isolé, nul en JSON si le cas est désactivé. Examiner un dépassement de 200 ms en isolant le coût du banc. |
| `bascule_ms` | Écart entre deux réceptions, y compris les 100 ms programmées avant l’émission sur la base de secours. |
| `envois_avant_reprise` | Époques injectées sur la seconde base avant la première réception réussie. |

L’objectif proposé de 50 ms de latence interne au 99e centile demande des mesures distinctes à l’entrée et à la mise en file du caster, hors attente volontaire du filtre. Une mesure de boucle locale ne valide ni ce budget interne, ni une disponibilité mensuelle. La qualité de positionnement et l’âge GNSS demandent d’autres essais.
