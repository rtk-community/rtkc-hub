#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prépare le certificat des Stations avant la première publication des ports."""
import ipaddress
import re
from pathlib import Path

LOCAUX = tuple(map(ipaddress.ip_network, (
    '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '127.0.0.0/8',
    '169.254.0.0/16', '::1/128', 'fc00::/7', 'fe80::/10')))


def local(nom):
    try:
        ip = ipaddress.ip_address(nom)
        return any(ip in bloc for bloc in LOCAUX)
    except ValueError:
        return nom.lower().endswith(('.local', '.lan', '.internal'))


def preparer(texte):
    env = {}
    lignes = texte.splitlines(keepends=True)
    for ligne in lignes:
        cle, _, valeur = ligne.partition('=')
        env[cle] = valeur.split(' #', 1)[0].strip().strip('"').strip("'")
    adresse = env.get('HUB_TLS_PUBLISH_LAN') or env.get('HUB_LAN_ADDR') or '127.0.0.2'
    tunnel = env.get('HUB_TLS_PUBLISH_TUNNEL') or '127.0.0.3'
    nom = env.get('PUBLIC_API_NAME', '')
    sans = [s.strip() for s in (env.get('HUB_TLS_SANS') or '127.0.0.1,10.88.0.1').split(',') if s.strip()]
    candidats = [s for s in (nom, adresse, tunnel) if s and s not in
                  ('127.0.0.2', '127.0.0.3', '0.0.0.0', '::')]
    for s in candidats:
        try:
            ipaddress.ip_address(s)
        except ValueError:
            parties = s.split('.')
            if (len(s) > 253 or len(parties) < 2 or not re.search(r'[a-zA-Z]', parties[-1])
                    or not all(re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?', p)
                               for p in parties)):
                raise SystemExit("Adresse des Stations incorrecte dans .env") from None
    # Nom de l'annonce en tête. Conserver les identités déjà déployées.
    publics = [s for s in candidats if not local(s)]
    ajouts = {'HUB_TLS_SANS': ','.join(dict.fromkeys(publics[:1] + sans + candidats))}
    if not all(local(s) for s in [adresse, tunnel] + ajouts['HUB_TLS_SANS'].split(',')):
        ajouts['HUB_TLS_ADMIN'] = 'vpn'
    for k, valeur in ajouts.items():
        indices = [i for i, ligne in enumerate(lignes) if ligne.startswith(k + '=')]
        if len(indices) > 1:
            raise SystemExit(f"Plusieurs définitions de {k} dans .env")
        if env.get(k) != valeur:
            ligne = f'{k}={valeur}\n'
            if indices:
                lignes[indices[0]] = ligne
            else:
                if lignes and not lignes[-1].endswith('\n'):
                    lignes[-1] += '\n'
                lignes.append(ligne)
    return ''.join(lignes)


if __name__ == '__main__':
    chemin = Path('.env')
    avant = chemin.read_text(encoding='utf-8')
    apres = preparer(avant)
    if apres != avant:
        chemin.write_text(apres, encoding='utf-8')
