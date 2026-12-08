# Stockage des confirmations locales

> **11/11/2026 — remplacé.** Le code d'action et la double authentification par geste sont supprimés (décision du propriétaire, choix A) : un seul mot de passe de connexion, demandé une fois, session jusqu'à « Se déconnecter ». Voir le manuel, « Connexion : un seul mot de passe ». Ce document reste pour l'historique.

Le code d'action fixe est chargé par la même lecture bornée que les autres secrets :
128 octets au plus, fichier ordinaire, sans suivre le fichier ni son dossier immédiat.
Après normalisation historique des espaces, tirets et minuscules, il doit compter
dix caractères ASCII alphanumériques. Un contenu invalide reste en place et fait
échouer le chargement ; il n'entraîne aucune rotation automatique du code.

Seule l'absence permet une création. Celle-ci utilise un fichier privé complet,
sa synchronisation et une publication exclusive dans le dossier ouvert. Deux
créations concurrentes relisent le même gagnant. Les fichiers nouvellement créés
sont en mode 0600 et le dossier `secrets` en mode 0700 sous Unix.

La régression de lien final est reproduite sur l'ancien code et refusée après
correction. Les tests couvrent également dossier lié, FIFO, contenu trop long,
caractères non ASCII et deux créations concurrentes. Les bancs de premier
démarrage et TOTP utilisent uniquement des secrets temporaires locaux.

Ces protections ne modifient pas le mécanisme d'autorisation HTTP, ne remplacent
pas le code du propriétaire et ne qualifient pas les courses sur tous les ancêtres
du dossier ni les coupures électriques réelles. Aucun secret réel n'est livré dans
les preuves.
