#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prépare le certificat des Stations avant la première publication des ports."""
import ipaddress
import os
import re
import shutil
import sys
from pathlib import Path

LOCAUX = tuple(map(ipaddress.ip_network, (
    '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '127.0.0.0/8',
    '169.254.0.0/16', '100.64.0.0/10', '::1/128', 'fc00::/7', 'fe80::/10')))


def local(nom):
    try:
        ip = ipaddress.ip_address(nom)
        return any(ip in bloc for bloc in LOCAUX)
    except ValueError:
        return nom.lower() == 'localhost' or nom.lower().endswith(
            ('.local', '.lan', '.internal', '.home.arpa', '.fritz.box'))


def normaliser(cle, valeur, ligne):
    s = valeur.strip()
    if s.startswith('[') and s.endswith(']') and ':' in s:
        s = s[1:-1]
    if s.endswith('.'):
        s = s[:-1]
    if s.lower() == 'localhost':
        return '127.0.0.1'
    try:
        return str(ipaddress.ip_address(s))
    except ValueError:
        parties = s.split('.')
        if (len(s) > 253 or len(parties) < 2 or not re.search(r'[a-zA-Z]', parties[-1])
                or not all(re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?', p)
                           for p in parties)):
            raise SystemExit(f".env ligne {ligne} — {cle} incorrect ({valeur!r}). "
                             "Adresse IP ou nom complet attendu, sans port.") from None
        return s


def preparer(texte):
    env, positions = {}, {}
    lignes = texte.splitlines(keepends=True)
    for i, ligne in enumerate(lignes):
        cle, sep, valeur = ligne.partition('=')
        if sep:
            cle = cle.strip()
            env[cle] = re.split(r'\s+#', valeur, maxsplit=1)[0].strip().strip('"').strip("'")
            positions[cle] = i

    def lire(cle):
        return normaliser(cle, env[cle], positions[cle]+1) if env.get(cle) else ''

    adresse = lire('HUB_TLS_PUBLISH_LAN') or lire('HUB_LAN_ADDR') or '127.0.0.2'
    tunnel = lire('HUB_TLS_PUBLISH_TUNNEL') or '127.0.0.3'
    nom = lire('PUBLIC_API_NAME')
    cle = 'HUB_TLS_SANS'
    sans = [normaliser(cle, s, positions.get(cle, 0)+1)
            for s in (env.get(cle) or '127.0.0.1,10.88.0.1').split(',') if s.strip()]
    candidats = [s for s in (adresse, tunnel) if s not in ('127.0.0.2', '127.0.0.3', '0.0.0.0', '::')]
    # Le port publié détermine l'adresse annoncée. Le frontal HTTPS peut être distinct.
    premier = nom if not local(adresse) and nom else adresse if adresse in candidats else ''
    # Un autre nom en tête vient de l'administrateur : son ordre est conservé, le reste est ajouté à la fin.
    connus = {nom, adresse, tunnel, lire('HUB_LAN_ADDR'), '10.88.0.1', '0.0.0.0', '::', '::1'}
    if sans and sans[0] not in connus and not sans[0].startswith('127.'):
        premier = sans[0]
        if premier != nom and local(premier) and re.fullmatch(r'[0-9.]+|.*:.*', premier):
            print(f"Attention, HUB_TLS_SANS commence par {premier}, qui n'est pas l'adresse publiée. "
                  "Ce choix est conservé et annoncé aux Stations.", file=sys.stderr)
    ordre = [premier, *sans, *candidats, nom]
    ajouts = {cle: ','.join(dict.fromkeys(s for s in ordre if s))}
    if not local(adresse) or not local(tunnel):
        if not env.get('HUB_TLS_ADMIN'):  # vide : Compose le lirait comme « open »
            ajouts['HUB_TLS_ADMIN'] = 'vpn'
        elif env['HUB_TLS_ADMIN'] == 'open':
            print("Attention, le port des Stations est publié au-delà du réseau local. "
                  "Le choix HUB_TLS_ADMIN=open est conservé.", file=sys.stderr)
    for k, valeur in ajouts.items():
        if env.get(k) != valeur:
            ligne = f'{k}={valeur}\n'
            if k in positions:
                lignes[positions[k]] = ligne
            else:
                if lignes and not lignes[-1].endswith('\n'):
                    lignes[-1] += '\n'
                lignes.append(ligne)
    return ''.join(lignes)


def ecrire(chemin, texte):
    """Remplace le fichier en une fois : un échec laisse l'ancien entier."""
    chemin = chemin.resolve()
    etat = chemin.stat()
    neuf = chemin.with_name('.env.neuf')
    try:
        with open(os.open(neuf, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 'w',
                  encoding='utf-8', errors='surrogateescape') as f:
            f.write(texte)
        shutil.copymode(chemin, neuf)
        if (etat.st_uid, etat.st_gid) != (neuf.stat().st_uid, neuf.stat().st_gid):
            os.chown(neuf, etat.st_uid, etat.st_gid)
        os.replace(neuf, chemin)
    finally:
        neuf.unlink(missing_ok=True)


if __name__ == '__main__':
    chemin = Path('.env')
    try:
        # Les octets qui ne sont pas de l'UTF-8 (ancien éditeur) sont rendus tels quels.
        avant = chemin.read_text(encoding='utf-8', errors='surrogateescape')
        apres = preparer(avant)
        if apres != avant:
            ecrire(chemin, apres)
            print("Adresses et accès des Stations actualisés dans .env.")
    except (SystemExit, OSError) as exc:
        if '--mise-a-jour' not in sys.argv:
            raise
        print(f"Attention, {exc} Mise à jour poursuivie sans modifier .env.", file=sys.stderr)
