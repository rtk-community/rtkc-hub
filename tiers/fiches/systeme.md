# Programmes du système (Debian)

Debian les installe et les corrige. En garder une copie ici laisserait des failles ouvertes : ils n'ont
donc pas de dossier. Leur version est celle de la machine.

| Programme | Rôle | Obligatoire |
|---|---|---|
| Docker et compose | lancer les services du hub (dépôt officiel de Docker, ou paquets Debian à défaut) | oui |
| systemd, apt, bash, coreutils | démarrage, mises à jour, nos scripts | oui |
| openssl, curl, git, gnupg, python3 | vérifier et télécharger les mises à jour, outils de l'hôte | oui |
| WireGuard | tunnel des bases distantes | non |
| nftables | pare-feu (`deploy/pare-feu/rtkc-pare-feu`) | non |
| chrony ou systemd-timesyncd | heure de la machine | l'un des deux |
| smartctl (smartmontools) | santé des disques, en lecture seule ; absent, l'état est « inconnu » | non |
| 7z | ouvrir les dalles de relief de l'IGN | non |

- Licence de smartmontools : texte de la GPL version 2, lu le 29/12/2026 dans
  <https://github.com/smartmontools/smartmontools/blob/master/smartmontools/COPYING>. « Version 2
  seulement » ou « ou ultérieure » : non vérifié.
- Licences des autres paquets : non vérifié. Debian les range dans `/usr/share/doc/PAQUET/copyright`.
