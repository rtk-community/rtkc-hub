#!/usr/bin/env bash
# P10 : le certificat TLS du HTTPS des Stations est expiré.
#   VARIANTE=a (défaut) : le hub redémarre et trouve sur son disque un certificat expiré.
#   VARIANTE=b : pareil, mais le hub ne peut pas en écrire un nouveau (dossier data/tls devenu
#                non inscriptible) pendant DUREE secondes (défaut 150) ; puis la cause est réparée.
# Le certificat expiré est un vrai certificat, signé par l'autorité du hub d'essai avec openssl
# (dates passées). La clé de l'autorité ne sort pas du dossier de travail, détruit à la fin.
# En service, un certificat n'expire que si son renouvellement (30 jours avant, essayé toutes les
# 6 h) échoue pendant 30 jours : la variante b rejoue cette cause.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
VARIANTE=${VARIANTE:-a}; DUREE=${DUREE:-150}
case "$VARIANTE" in a|b) ;; *) echo "VARIANTE=a ou b" >&2; exit 2 ;; esac
TLS="$M/data/tls"

# Fabrique dans $SEC/expire un lot « server-bundle.json » dont le certificat a expiré hier.
lot_expire() {
  local d="$SEC/expire"; mkdir -p "$d/ac"; chmod 700 "$d"
  python3 - "$TLS" "$d" <<'PY'
import json, os, sys
tls, d = sys.argv[1], sys.argv[2]
ca = json.load(open(tls + "/ca-bundle.json", encoding="ascii"))
for nom, cle in (("ca.pem", "ca_cert_pem"), ("ca.cle", "ca_key_pem")):
    fd = os.open(d + "/" + nom, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    os.write(fd, ca[cle].encode("ascii")); os.close(fd)
PY
  : > "$d/ac/index.txt"; echo 1000 > "$d/ac/serial"
  cat > "$d/ac.cnf" <<CNF
[ca]
default_ca = ac
[ac]
dir = $d/ac
database = $d/ac/index.txt
new_certs_dir = $d/ac
serial = $d/ac/serial
default_md = sha256
policy = pol
unique_subject = no
[pol]
commonName = supplied
[ext]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth
subjectAltName = IP:127.0.0.1,IP:10.88.0.1
CNF
  openssl ecparam -name prime256v1 -genkey -noout 2>/dev/null | openssl pkcs8 -topk8 -nocrypt -out "$d/serveur.cle" 2>/dev/null
  chmod 600 "$d/serveur.cle"
  openssl req -new -key "$d/serveur.cle" -subj "/CN=Hub de RTK Community" -out "$d/serveur.csr" 2>/dev/null
  openssl ca -batch -config "$d/ac.cnf" -cert "$d/ca.pem" -keyfile "$d/ca.cle" -in "$d/serveur.csr" -out "$d/serveur.pem" \
    -startdate "$(date -u -d '-91 days' +%Y%m%d%H%M%SZ)" -enddate "$(date -u -d '-1 day' +%Y%m%d%H%M%SZ)" \
    -extensions ext -notext > "$d/ca.log" 2>&1 || { cat "$d/ca.log" >&2; echo "fabrication du certificat expiré en échec" >&2; exit 2; }
  python3 - "$TLS" "$d" <<'PY'
import json, os, sys, time
tls, d = sys.argv[1], sys.argv[2]
lot = json.load(open(tls + "/server-bundle.json", encoding="ascii"))
lot["cert_pem"] = open(d + "/serveur.pem", encoding="ascii").read()
lot["key_pem"] = open(d + "/serveur.cle", encoding="ascii").read()
lot["not_after"] = int(time.time()) - 86400
lot["issued_at"] = int(time.time()) - 91 * 86400
fd = os.open(d + "/server-bundle.json", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
os.write(fd, json.dumps(lot).encode("ascii")); os.close(fd)
PY
}
# Échéance (secondes Unix) du certificat servi en ce moment sur le port des Stations ; vide si rien.
echeance_servie() {
  local fin
  fin=$(echo | timeout 5 openssl s_client -connect "127.0.0.1:$PORT_T" 2>/dev/null | openssl x509 -noout -enddate 2>/dev/null | cut -d= -f2)
  [ -n "$fin" ] && date -d "$fin" +%s
}

monter
chauffe 30
lot_expire
refus=$(openssl verify -CAfile "$SEC/ca-epinglee.pem" "$SEC/expire/serveur.pem" 2>&1 || true)
attendu "un client qui épingle l'autorité du hub refuse ce certificat parce qu'il est expiré (openssl verify)" \
  sh -c "echo '$refus' | grep -q 'certificate has expired'"

if [ "$VARIANTE" = a ]; then
  debut_panne "le hub redémarre et trouve un certificat expiré sur son disque"
  dc stop backoffice >/dev/null 2>&1
  install -o 10001 -m 600 "$SEC/expire/server-bundle.json" "$TLS/server-bundle.json"
  dc start backoffice >/dev/null 2>&1
  fin_panne
  attendre_retour 120
  e=$(echeance_servie || true)
  attendu "le hub émet seul un nouveau certificat au démarrage : valable encore $(( (${e:-0} - $(date +%s)) / 86400 )) jour(s)" \
    [ "${e:-0}" -gt "$(( $(date +%s) + 80 * 86400 ))" ]
  attendu "la Station revient sans geste de son propriétaire (même autorité épinglée) : API des Stations bonne $(m station_retour_s) s après le redémarrage (≤ 60 s)" le "$(m station_retour_s)" 60
  attendu "le rover n'est pas coupé (≤ 3 s) : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" 3
  note "l'alerte de l'attendu ne se juge pas ici : le certificat expiré n'est jamais servi (voir la variante b)"
  controle_donnees
  conclure P10a "certificat TLS expiré trouvé au redémarrage du hub"
  exit
fi

debut_panne "certificat expiré, et le hub ne peut pas en écrire un nouveau, $DUREE s"
dc stop backoffice >/dev/null 2>&1
install -o 10001 -m 600 "$SEC/expire/server-bundle.json" "$TLS/server-bundle.json"
chown 0:0 "$TLS"; chmod 755 "$TLS"
dc start backoffice >/dev/null 2>&1
sleep "$DUREE"
e=$(echeance_servie || true)
a=$(alertes)
h=$(curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null || echo "pas de réponse")
j=$(dc logs backoffice 2>&1 | grep -ciE 'certificat|tls|https' || true)
chown 10001 "$TLS"
fin_panne
attendre_retour 120
seul=$(m station_retour_s)
if [ -z "$e" ]; then note "pendant la panne, le port HTTPS des Stations ne répond pas du tout (aucun certificat servi)"
elif [ "$e" -le "$(date +%s)" ]; then note "pendant la panne, le hub sert le certificat expiré"
else note "pendant la panne, le hub sert un certificat valable"; fi
note "/health pendant la panne : $h"
note "lignes du journal du hub qui parlent du certificat ou du HTTPS : $j"
attendu "la Station voit la panne : API des Stations en échec $(m station_coupure_max_s) s (≥ $((DUREE - 15)) s)" [ "$(m station_coupure_max_s)" -ge $((DUREE - 15)) ]
attendu "une alerte part pendant la panne : ${a:-aucune}" [ -n "$a" ]
attendu "le rover n'est pas coupé (≤ 3 s) : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" 3
attendu "une fois la cause réparée, le hub renouvelle seul et la Station revient sans geste en ≤ 120 s : $seul" le "$seul" 120
if [ "$seul" = jamais ]; then
  # Le geste qui manque, chronométré à part : redémarrer le service du hub.
  g0=$(date +%s); dc restart backoffice >/dev/null 2>&1
  for _ in $(seq 1 60); do [ -n "$(echeance_servie || true)" ] && break; sleep 1; done
  note "geste nécessaire : redémarrer le hub (docker compose restart backoffice) ; HTTPS des Stations revenu $(( $(date +%s) - g0 )) s après ce geste"
fi
controle_donnees
conclure P10b "certificat TLS expiré et renouvellement impossible, $DUREE s"
