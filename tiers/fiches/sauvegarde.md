# age et rclone

- Rôle : chiffrer l'archive de sauvegarde (age) et l'envoyer au loin (rclone). Facultatifs, appelés par
  `deploy/host/rtkc-hub-backup.sh`.
- Version : celle des paquets Debian, installés à la main par l'administrateur (`apt install age rclone`).
- Licences, lues le 29/12/2026 : age, texte BSD à trois clauses
  (<https://github.com/FiloSottile/age/blob/main/LICENSE>) ; rclone, texte de la licence MIT
  (<https://github.com/rclone/rclone/blob/master/COPYING>).
- Pourquoi pas dans `tiers/` : paquets du système, corrigés par Debian.
