# Bascule automatique côté rover et retour manuel

## Utiliser le client local

Le client ouvre trois paires d'abonnements NTRIP 2.0 sur 127.0.0.1. Chaque paire lit directement les deux casters. Le premier flux de sortie est destiné au rover, les deux autres paires participent au vote. Aucun port d'écoute, aucune modification du DNS, de la configuration du Hub ou des casters.

Sous Linux avec Python 3.11 ou plus récent et deux ports locaux déjà alimentés, lancer par exemple

```sh
python3 -I -B scripts/secours/bascule.py 24207 24208 > rover.rtcm
```

Les deux flux bruts sans encodage de transfert doivent reproduire la même source BASE1, sans authentification. Par défaut, le profil attend la station RTCM 23 et une seule 1077 GPS complète par époque à 20 Hz. Les options communes au client et à l'essai sont `--station` (0 à 4095), `--msm` (4 ou 7) et `--hz` (1, 2, 5, 10 ou 20). Les autres messages ne sont pas livrés. Les horloges sont alignées, le décalage GPS − UTC du banc vaut 18 s. Ne pas utiliser ce profil pour alimenter un récepteur de terrain. Le client écrit les trames sur la sortie standard et les changements d'état sur la sortie d'erreur. Un consommateur qui bloque la sortie arrête le client avec une erreur.

Chaque lien conserve sa dernière époque au-delà des reconnexions. Une trame incomplète, sans cellule, répétée, en retard de plus de 150 ms, en avance de plus de 20 ms ou au CRC incorrect ne rafraîchit pas le lien. Le passage de semaine GPS est accepté. Le délai des nouvelles tentatives double avec une dispersion aléatoire, jusqu'à 1,5 s.

Toutes les 50 ms, un témoin examine ses deux abonnements. Si A est fermé ou ne progresse plus depuis une période nominale augmentée de 100 ms et que B fournit des observations fraîches plus récentes que celles livrées, le témoin cumule les tours de panne. Il faut trois tours consécutifs et une progression de B pendant le vote. À 1, 2 et 5 Hz, un secours stable peut aussi voter au troisième tour si ses deux trames précédentes sont identiques aux deux dernières livrées, que la nouvelle suit la cadence à un quart de période près et que son âge ne dépasse pas 350 ms. Cela évite d'attendre une époque entière de plus.

Deux voix sur trois déclenchent le passage à B. Chaque rover récupère ses propres trames récentes, en ordre, sans réémettre une époque déjà livrée. La réserve est limitée à 32 trames et au plus grand des deux délais entre 600 ms et une période augmentée de 350 ms. Une correction absente des deux côtés ou sortie de la réserve peut être perdue. L'absence de majorité de flux actifs frais pendant trois tours est signalée par `degrade`.

Si une seule connexion est interrompue, la sortie concernée peut reprendre sa propre copie sur l'autre caster sans déplacer le groupe. Il faut que les deux autres témoins du caster actif aient reçu exactement les mêmes octets et que l'époque ait au plus 150 ms. Une différence, même avec un CRC valide, empêche cette réparation. Envoyer SIGHUP au client affiche le côté actif, le nombre de trames ainsi récupérées par sortie et l'état dégradé. Ce contrôle d'identité concerne la réparation isolée. La bascule collective suppose deux sources équivalentes.

Le rétablissement de A ne suffit jamais à revenir. Sur le seul processus du client local, SIGUSR1 demande une maintenance vers B et SIGUSR2 un retour vers A. Chaque chemin cible doit avoir reçu au moins trois époques distinctes sur au moins 100 ms, sans dépasser le délai de silence du profil, et être encore à jour. Ces preuves sont remises à zéro à la déconnexion et après un déplacement pour le chemin quitté. Un refus laisse le flux actif intact. Si B tombe après la bascule, l'alerte reste active jusqu'à sa reprise ou à un retour explicite accepté. Ces délais concernent le banc local. Les trois abonnements ne représentent pas trois sites géographiques indépendants.

## Vérification en continu

Avec la préparation d'essais ci-dessous, lancer

```sh
python3 -I -B scripts/secours/test_bascule.py
python3 -I -B scripts/secours/essai_bascule.py "$B"
python3 -I -B scripts/secours/essai_bascule.py "$B" --cas arret --hz 1 --msm 4 --station 4095
```

L'essai démarre deux processus temporaires et six abonnements. Trois consommateurs lisent séparément les octets au bout de trois paires de sockets locales. Le générateur continue à produire 40 corrections à la cadence choisie, sans attendre la décision. Le vote ignore le scénario. La maintenance est le seul cas où le banc envoie une demande de déplacement. Le décodeur du témoin RTCM compare les octets lus à la séquence de référence.

| Cas | Incident à partir de la correction 13 | Attendu par rover |
|---|---|---|
| `arret` | Arrêt brutal du processus A créé par le test | 40 corrections, une bascule |
| `silence` | A garde la connexion mais cesse de transmettre, puis reprend | 40 corrections, maintien sur B |
| `rejeu` | A répète la dernière correction avec un CRC valide | 40 corrections, maintien sur B |
| `secours_fige` | A muet et B figé jusqu'à la correction 20 incluse | 32 corrections, alerte puis bascule après la reprise de B |
| `double_silence` | Les deux flux s'arrêtent de 13 à 20 inclus | 32 corrections, alerte, aucune bascule |
| `maintenance` | Déplacement demandé vers B, interruption de A, rétablissement puis retour demandé | 40 corrections, deux déplacements explicites |
| `liaison` | Première connexion à A coupée de 13 à 20, les deux autres restent alimentées | 40 corrections sur chaque sortie, sans bascule |
| `desaccord` | Même coupure, B fournit une autre distance avec un CRC valide | 32 corrections pour la première sortie et 40 pour les autres, sans bascule |

Le JSON indique les numéros perdus, les doublons, les ajouts, les inversions et les erreurs CRC. `trou_panne_ms` mesure le temps entre la lecture de la correction 12 et la première suivante, `trou_max_ms` le plus grand intervalle de lecture et `attente_max_ms` le pire délai entre injection et réception. Ces mesures incluent l'ordonnancement local. Un délai de réception reste possible même si toutes les corrections finissent par arriver. Toute perte différente de la liste attendue ou tout écart de contenu, d'ordre ou de décision fait échouer l'essai. Pour isoler un scénario, ajouter par exemple `--cas rejeu`.

## Préparation et ancien essai de reconnexion

Sur Linux, utiliser la préparation d’essais de confiance du dépôt. Le script importe le module `caster/tests/service.py`, crée deux répertoires temporaires et lance deux copies de `build/test/caster` sur 127.0.0.1. Les ports utilisés sont `CASTER_ESSAI_PORT` + 7 et + 8. Le script ne reçoit ni hôte ni identifiant de processus. L’injection de panne concerne uniquement son deuxième processus enfant.

```sh
B=$(mktemp -d)
sh tools/migration-caster/preparer.sh caster "$B" essais
make -C "$B" build/test/caster
python3 -I -B scripts/secours/deux_casters.py "$B"
```

Le test écrit une ligne JSON. Un délai expiré, des octets anciens, un échec d’ouverture ou une correction manquante rendent l’essai non concluant avec un code de sortie non nul.

## Ce que l’on vérifie

- **Maintenance prévue.** Trois connexions sont servies par A. La même correction est obtenue sur B avant la fermeture des anciennes connexions. Les nouvelles continuent après l’arrêt normal de A.
- **Panne.** A redémarre avec une source synthétique. Un témoin reçoit une correction avant l’arrêt brutal de B. Les trois clients constatent la fermeture, se reconnectent à A et vérifient l’époque suivante.
- **Temps de reprise.** `reprise_groupe_ms` va de la dernière réception du groupe sur B à la validation complète sur A. Trois attentes volontaires de 50 ms sont incluses. Le banc contrôle le scénario et les octets à quelques instants. Il ne prouve ni un délai maximal, ni une diffusion continue entre les jalons.
- **Autonomie.** Les deux casters fonctionnent ici avec leurs fichiers, sans Hub ni PostgreSQL. Cela ne démontre pas à lui seul la tenue du service intégré quand la base de données se coupe.

## Proposition d’exploitation à valider séparément

| Étape | Condition de passage | En cas de doute |
|---|---|---|
| Préparer B | Configurations cohérentes, mêmes droits, sources disponibles et corrections récentes reçues par un témoin | Conserver A |
| Déplacer les admissions | Réduire les nouvelles admissions sur A. Observer files, processeur, mémoire, descripteurs et âge des corrections sur B | Interrompre le déplacement, revenir à A |
| Maintenir A | Attendre la fin des sessions existantes ou programmer leur renouvellement par lots avec un délai dispersé | Conserver les sessions. Ne jamais fermer en bloc sur simple échéance |
| Retirer A | Aucune session restante et témoin stable sur B | Réadmettre sur A avec la dernière configuration validée |
| Revenir | Valider A par des réceptions réelles avant de répartir les nouvelles connexions | Maintenir B tant qu’il sert correctement |

Une session TCP existante reste attachée à son serveur. Un changement de poids DNS ne la transfère pas. Les clients du banc connaissent les deux adresses et savent se reconnecter. Pour les autres, mesurer séparément la résolution, les délais de reconnexion et la reprise de la première correction. La réplication des sources et le routage automatique restent hors de ce banc.

## Preuves avant activation

Compléter les scénarios locaux `scripts/pannes/p01-postgresql-30s.sh`, `p02-postgresql-10min.sh` et `p04-hub-tue-pendant-ecriture.sh` par le suivi simultané d’une session existante et d’une nouvelle. Quantifier les trous à l’échelle de chaque rover, y compris les déconnexions. Une absence de données fraîches sur les deux nœuds doit être signalée. Elle ne justifie pas une alternance permanente entre deux services incertains.


## Comptage des corrections lues

Chaque occurrence attendue ne peut servir qu’une fois. Deux trames identiques attendues et une seule lue donnent une absence. Les rangs partent de 1. Les inversions, octets invalides, CRC incorrects, ajouts et répétitions sont distincts. Le résultat de transport exige la même séquence non vide. Le bilan d’un scénario de panne peut réussir quand il retrouve exactement les pertes injectées. Cela ne signifie pas que la réception a été continue.

Le module commun est dans `scripts/temoin_rtcm/livraison.py`. Vérifier son contrat avec `python3 -I -B scripts/temoin_rtcm/test_livraison.py`.
