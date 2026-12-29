# Images de base (Debian, Ubuntu)

- Rôle : fond de nos propres images (hub, caster, vbsd, Ginan construit par nous).
- Version : dans la ligne `FROM` de chaque Dockerfile, avec son empreinte. La liste est dans
  [`docs/images-epinglees.md`](../../docs/images-epinglees.md), contrôlée par
  `tools/images_epinglees.py`.
- Licence : celle de chaque paquet de l'image. Non vérifié paquet par paquet.
- Pourquoi pas dans `tiers/` : la ligne `FROM` doit rester dans le Dockerfile.
