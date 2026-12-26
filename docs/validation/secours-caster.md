# Préparer une maintenance et une panne de caster

## Reproduction isolée

Sur Linux, utiliser la préparation d’essais de confiance du dépôt. Le script importe son module `tests/service.py`, crée deux répertoires temporaires et lance deux copies de `build/test/caster` sur 127.0.0.1. Les ports utilisés sont `CASTER_ESSAI_PORT` + 7 et + 8. Le script ne reçoit ni hôte ni identifiant de processus. L’injection de panne concerne uniquement son deuxième processus enfant.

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
