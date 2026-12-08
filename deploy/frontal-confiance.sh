# Confiance du réseau frontal. Sourcé par deploy/install.sh.
# HUB_TRUSTED_PROXIES n'est réécrit que s'il est vide ou égal à <ancien préfixe>.2
# (172.31.254.2 si le préfixe était absent). Une autre valeur est conservée, et dite.
# HUB_FRONTAL_CHECK suit toujours le nouveau préfixe.
poser_confiance_frontale() {
  local prefix=$1 ancien="" actuel="" historique nouveau
  if grep -qE '^FRONTAL_SUBNET_PREFIX=' .env; then
    ancien="$(envget FRONTAL_SUBNET_PREFIX)"
  fi
  ancien="${ancien:-172.31.254}"
  if grep -qE '^HUB_TRUSTED_PROXIES=' .env; then
    actuel="$(envget HUB_TRUSTED_PROXIES)"
  fi
  historique="${ancien}.2"
  nouveau="${prefix}.2"
  envset FRONTAL_SUBNET_PREFIX "$prefix"
  if [ -z "$actuel" ] || [ "$actuel" = "$historique" ] || [ "$actuel" = "$nouveau" ]; then
    envset HUB_TRUSTED_PROXIES "$nouveau"
  else
    say "HUB_TRUSTED_PROXIES conservé ($actuel) : valeur personnelle, pas mise à $nouveau"
  fi
  envset HUB_FRONTAL_CHECK "${prefix}.2:443"
}
