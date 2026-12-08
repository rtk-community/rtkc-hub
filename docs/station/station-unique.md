# Station unique — décisions et livraison

Le propriétaire a validé la conception des lots 4.1 et 4.2. Les lots
4.3 à 4.5 appliquent les décisions suivantes.

1. Un deuxième récepteur distinct déclenche une **proposition** de mode
   pro dans l’interface, après dédoublonnage des ports du même matériel.
   L’activation exige une confirmation. Cette dérogation à AGENTS.md est
   validée par le propriétaire. Débrancher un récepteur ne rétrograde
   pas le mode.
2. Une configuration ancienne valide au-delà des limites de l’écran
   **continue de tourner**. L’interface indique les éléments hors limite
   et préserve les chaînes, sorties et réglages existants.
3. Le Hub et la Station sont mis à jour ensemble. Une seule version de
   Station, un seul manifeste signé par version et architecture, une
   seule image par architecture. Les lots 4.3 à 4.5 retirent le champ
   d’édition du protocole, de l’inventaire et de la sélection de mise à
   jour. Le nom Master disparaît des exécutables, des paquets et des
   options d’installation. Les contrats 17, 18, 20 et 21, les guides et
   les exemples sont mis à jour ensemble.

## Configuration et retour arrière de la station d'essai

Une installation neuve démarre en simple. Le mode pro donne accès aux
réglages avancés. Le moteur valide les configurations historiques avec
les limites qui leur permettaient de fonctionner. Une configuration
valide uniquement en Master implique pro. Pour la station d'essai, l’installateur
connaît la provenance Master et choisit pro, même si ses trois chaînes
et le port 5016 sont valides en simple. Sans indice fiable, le démarrage
garde les chaînes et leurs sorties sans écrire de mode dans le TOML.

Le démarrage du 4.2 conserve le fichier historique octet pour octet, avec
ou sans marqueur A/B, y compris pour une installation manuelle ou Docker.
Pendant un essai de mise à jour, toute écriture incompatible avec
l’ancien parseur doit attendre la confirmation ou être couverte par une
restauration automatique de la copie privée d’origine. Préserver les
identifiants, clés, réglages, historiques, archives et enregistrements.
Conserver aussi la reprise RTKBase de la station d'essai et ses fichiers privés.

## Critères d’acceptation

| Lot | Essais |
| --- | --- |
| 4.2 — Cœur | Configuration historique inchangée après deux démarrages, avec et sans marqueur A/B. Relecture par l’ancien binaire. |
| 4.3 — Interface | Proposition, refus puis confirmation avec deux récepteurs distincts. Débranchement, dépassement des limites et message, conservation des réglages et des flux. |
| 4.4 — Hub et paquets | Appairage, identité conservée, migration SQL sur PostgreSQL jetable. Un manifeste signé par version et architecture, refus d’un paquet corrompu, retour A/B. |
| 4.5 — Installation | Installation neuve et mise à jour coordonnée Hub–Station en environnement isolé. Retour arrière vers les binaires et la configuration sauvegardés. |

La fixture locale de la station d'essai comporte trois chaînes, une entrée mosaic SBF,
les sorties A/B/C actives et D arrêtée, et le port 5016. Les secrets sont
fictifs et séparés. Le banc doit vérifier la continuité des trois sorties,
le lien Hub et le retour arrière. Aucun résultat simulé ne vaut essai
sur la station d'essai.
