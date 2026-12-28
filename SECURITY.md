<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Sécurité / Security

**[Français](#français)** · **[English](#english)**

## Français

[English version](#english)

### Sécurité

- **Signaler une faille.** N'ouvrez jamais d'issue publique pour une faille. Utilisez le
  signalement privé de GitHub (« Report a vulnerability », onglet Security du dépôt).
- **Réglages sûrs par défaut** (décrits dans `deploy/install.sh`) :
  - les secrets du hub sont générés à l'installation, rangés dans `.env` en mode 0600, jamais
    dans le dépôt ; aucun mot de passe n'est connu d'avance : celui du compte « admin » est
    demandé ou généré, puis retiré de `.env` après le premier démarrage ;
  - un pare-feu de la machine est posé par défaut (`--sans-pare-feu` pour s'en passer) ;
  - l'authentification est active par défaut (`HUB_AUTH=on`) ; la couper déclenche une alerte
    critique au démarrage, et le hub refuse de démarrer sans authentification s'il est publié ;
  - les fonctions nouvelles arrivent éteintes par défaut.
- **Ne publiez pas l'administration sur Internet.** Gardez le back-office sur le réseau local ou
  derrière un accès que vous contrôlez.
- **Données personnelles.** Le hub est prévu pour respecter le RGPD par défaut : rien de personnel
  n'est gardé au-delà du strict nécessaire (par exemple, la position d'un rover sert en direct,
  puis est arrondie à 0,1° en fin de session). Le journal du caster ne garde que le réseau de chaque
  client (/24 en IPv4, /48 en IPv6) et la position des rovers à 0,1° près. Toute conservation plus
  longue est un réglage de l'administrateur, désactivé par défaut. Pour ce journal, l'administrateur
  peut garder à part les adresses entières et les positions exactes, 24 h ou en permanence (chaque
  ligne 30 jours au plus) : le choix est journalisé, les pages publiques « Vie privée » et « Rover »
  l'annoncent, et revenir en arrière efface tout.
- Ne mettez jamais de mot de passe, de clé ou de jeton dans un message public.

## English

[Version française](#français)

### Security

- **Reporting a vulnerability.** Never open a public issue for a vulnerability. Use GitHub private
  reporting ("Report a vulnerability", Security tab of the repository).
- **Safe settings by default** (described in `deploy/install.sh`):
  - the hub secrets are generated at installation, stored in `.env` in mode 0600, never in the
    repository; no password is known in advance: the "admin" password is asked for or generated,
    then removed from `.env` after the first start;
  - a host firewall is set up by default (`--sans-pare-feu` to skip it);
  - authentication is on by default (`HUB_AUTH=on`); turning it off raises a critical alert at
    start-up, and the hub refuses to start without authentication when it is published;
  - new features arrive disabled by default.
- **Do not publish the administration on the Internet.** Keep the back office on the local
  network or behind an access you control.
- **Personal data.** The hub is designed to comply with the GDPR by default: nothing personal is
  kept longer than strictly needed (for example, a rover position is used live, then rounded to
  0.1° at the end of the session). The caster log only keeps the network of each client (/24 for IPv4,
  /48 for IPv6) and rover positions to within 0.1°. Any longer retention is an administrator setting,
  disabled by default. For this log, the administrator can keep full addresses and exact positions
  separately, for 24 h or permanently (each line for 30 days at most): the choice is logged, the public
  "Privacy" and "Rover" pages state it, and going back erases everything.
- Never put a password, a key or a token in a public message.
