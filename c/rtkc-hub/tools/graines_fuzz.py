#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Graines de fuzz_sky, fuzz_archive et fuzz_probe (issue #124), et des cibles qui n'en avaient pas.

Ces trois cibles n'avaient pas de dossier dans fuzz/seeds/ : « make fuzz » s'arrêtait sur la
première, et les cibles suivantes n'étaient jamais jouées. Ce script fabrique leurs graines, de
façon reproductible, à partir des trames RTCM déjà versionnées dans les graines des autres
cibles (fuzz_qc, fuzz_rinex, fuzz_transform : données d'essai, aucune donnée réelle nouvelle).
Chaque graine suit le découpage que sa cible attend (voir fuzz/fuzz_sky.c, fuzz_archive.c et
fuzz_probe.c) : octet de commande, puis morceau du flux. Les autres graines (graines_simples) sont de
petits textes ou enregistrements écrits ici.

    python3 -I tools/graines_fuzz.py            # réécrit les dossiers
    python3 -I tools/graines_fuzz.py --verifier # échoue si les graines versionnées diffèrent

Les valeurs de réglage (compte, mot de passe, adresses) sont visiblement factices.
"""
import json
import os
import struct
import sys

ICI = os.path.dirname(os.path.abspath(__file__))
GRAINES = os.path.join(ICI, '..', 'fuzz', 'seeds')


def crc24q(b):
    c = 0
    for x in b:
        c ^= x << 16
        for _ in range(8):
            c <<= 1
            if c & 0x1000000:
                c ^= 0x1864CFB
    return c & 0xFFFFFF


def trames(d):
    """Trames RTCM 3 entières (préambule, longueur, CRC-24Q juste) trouvées dans `d`."""
    i, out = 0, []
    while i + 6 <= len(d):
        if d[i] == 0xD3 and d[i + 1] & 0xFC == 0:
            n = ((d[i + 1] & 3) << 8) | d[i + 2]
            if i + 6 + n <= len(d) and crc24q(d[i:i + 3 + n]) == int.from_bytes(d[i + 3 + n:i + 6 + n], 'big'):
                out.append(bytes(d[i:i + 6 + n]))
                i += 6 + n
                continue
        i += 1
    return out


def type_de(t):
    return (t[3] << 4) | (t[4] >> 4)


def reserve():
    """Trames des graines existantes, par type de message, dans un ordre fixe."""
    par_type = {}
    for cible in ('fuzz_qc', 'fuzz_rinex', 'fuzz_transform'):
        d = os.path.join(GRAINES, cible)
        for nom in sorted(os.listdir(d)):
            with open(os.path.join(d, nom), 'rb') as f:
                for t in trames(f.read()):
                    l = par_type.setdefault(type_de(t), [])
                    if t not in l:
                        l.append(t)
    return par_type


def decouper(flux, modulo, tailles, choix):
    """Découpe `flux` en morceaux précédés d'un octet de commande c, avec c % modulo = taille du
    morceau. `tailles` : suite (cyclique) des tailles voulues ; `choix(candidats, rang)` rend
    l'octet de commande retenu parmi ceux qui donnent cette taille."""
    out, i, rang = bytearray(), 0, 0
    while i < len(flux):
        k = min(tailles[rang % len(tailles)], modulo - 1, len(flux) - i)
        cands = [c for c in range(k, 256, modulo)]
        out.append(choix(cands, rang))
        out += flux[i:i + k]
        i += k
        rang += 1
    return bytes(out)


def graines_sky(r):
    eph = b''.join(r[1019][:12] + r.get(1020, []))
    obs = b''.join(r[t][0] for t in (1077, 1087, 1097, 1127) if t in r)
    pos = r[1006][0] + r[1005][0]
    flux = pos + eph + obs + obs
    premier = lambda c, n: c[0]
    dernier = lambda c, n: c[-1]
    alterne = lambda c, n: c[n % len(c)]
    return {
        # station connue, éphémérides communes, un seul analyseur, grands morceaux
        'eph_puis_obs': bytes([1 | 4]) + decouper(flux, 113, [112], premier),
        # deux analyseurs servis tour à tour (bit 0 de la commande), sauts de temps plus grands
        'deux_bases': bytes([1 | 2 | 4]) + decouper(flux, 113, [97, 64], alterne),
        # sans station ni éphémérides communes
        'sans_station': bytes([0]) + decouper(flux, 113, [112], dernier),
        # trames coupées en petits morceaux ; taille 11 : fenêtre close à chaque morceau
        'petits_morceaux': bytes([1 | 4]) + decouper(flux, 113, [7, 11, 3, 31], premier),
        # observations seules, fenêtres closes souvent (tailles multiples de 11)
        'fenetres': bytes([1]) + decouper(obs + pos + obs, 113, [110, 99, 88], premier),
        # flux abîmé : une trame tronquée au milieu, puis le flux reprend
        'trame_coupee': bytes([1 | 4]) + decouper(pos + obs[:150] + eph[:300] + obs, 113, [112, 45], premier),
    }


def moitie_eph(flux, tailles, choix):
    return decouper(flux, 71, tailles, choix)


def entree(jour, heure, contenu):
    """Une entrée de l'arbre d'archive : nom du jour, nom de l'heure (terminés par un zéro), puis
    le contenu, dont le premier octet donne aussi sa longueur (modulo 200)."""
    assert 1 <= len(contenu) < 200 and contenu[0] % 200 == len(contenu), (len(contenu), contenu[0])
    return jour.encode() + b'\0' + heure.encode() + b'\0' + contenu


def contenu(flux, n):
    """n octets dont le premier vaut n : la longueur lue par la cible, puis un bout de flux."""
    assert len(flux) >= n - 1
    return bytes([n]) + flux[:n - 1]


def assembler(e, a):
    """La cible coupe l'entrée en deux moitiés : les éphémérides d'abord, l'archive ensuite."""
    while len(e) < len(a):
        e += b'\0'  # commande 0 : morceau vide, et un passage par due()
    while len(a) < len(e):
        a += b'\x07'  # 7 jours de conservation pour la purge (dernier octet % 90)
    return e + a


def graines_archive(r):
    eph = b''.join(r[1019][:8] + r.get(1020, []))
    obs = b''.join(r[t][0] for t in (1077, 1087, 1097, 1127) if t in r) * 3
    lent = lambda c, n: c[0]           # quelques millisecondes entre deux morceaux
    minutes = lambda c, n: c[-1]       # bit 7 : des minutes entre deux morceaux
    # « maintenant » de la cible : 31/10/2026 + (premier octet de l'archive) × 30 jours ; avec un
    # jour qui commence par « 2 » (50) : décembre 2030.
    recent = (entree('20301208', '07.rtcm3', contenu(obs, 120)) + entree('20301209', '00.rtcm3', contenu(obs, 60)) +
              entree('20301209', '01.rtcm3', contenu(obs, 199)) + entree('20301101', '23.rtcm3', contenu(obs, 9)))
    ancien = (entree('20261102', '06.rtcm3', contenu(obs, 150)) + entree('20261102', '07.rtcm3.gz', contenu(obs, 30)) +
              entree('20260923', '07.rtcm3', contenu(obs, 80)) + entree('20261102', '24.rtcm3', contenu(obs, 5)))
    bizarre = (entree('+262142 1231', '23.rtcm3', contenu(obs, 40)) + entree('x', 'y', contenu(obs, 3)) +
               entree('20301209', 'notes.txt', contenu(obs, 12)) + entree('20301209', '7.rtcm3', contenu(obs, 20)))
    return {
        'eph_et_heures_recentes': assembler(moitie_eph(eph, [70], lent), recent),
        'eph_lent_et_vieux_jours': assembler(moitie_eph(eph, [70, 35], minutes), ancien),
        'eph_morceaux_et_noms_inattendus': assembler(moitie_eph(eph, [5, 10, 15], lent), bizarre),
        # saut d'horloge énorme (commande 0xff) au milieu des éphémérides
        'eph_saut_d_horloge': assembler(moitie_eph(eph[:400], [70], lent) + b'\xff' + moitie_eph(eph[400:], [70], lent),
                                         recent),
    }


def texte(s):
    b = s.encode()
    return bytes([len(b)]) + b



def reglages(valeurs):
    """11 réglages SERVICE_PROBE_* dans l'ordre de la cible : octet « présent » (bit 0), puis
    longueur et texte. None : réglage absent."""
    out = bytearray()
    for v in valeurs:
        if v is None:
            out.append(0)
        else:
            assert len(v.encode()) < 24
            out.append(1)
            out += texte(v)
    return bytes(out)


def graines_probe(r):
    obs = b''.join(r[t][0] for t in (1077, 1087, 1097, 1127) if t in r)
    pos = r[1006][0]
    flux = pos + obs + obs + obs
    defaut = [None] * 11
    complet = ['10', '20', '5', '3000', '2000', '8', '2', '2', 'auto', 'sonde-factice', 'motdepasse-factice']
    hors_bornes = ['0', '999', '0', 'abc', '-1', '201', '', '101', 'peut-etre', 'sonde-factice', None]

    def adresse(url, hote):
        assert len(url.encode()) < 64 and len(hote.encode()) < 32
        return texte(url) + texte(hote)

    premier = lambda c, n: c[0]
    dernier = lambda c, n: c[-1]
    return {
        'reglages_par_defaut': reglages(defaut) + adresse('https://hub.exemple.test', 'caster.exemple.test') +
        decouper(flux, 97, [96], premier),
        'reglages_complets': reglages(complet) + adresse('https://hub.exemple.test:8443/', '') +
        decouper(flux, 97, [96, 48], dernier),
        'reglages_hors_bornes': reglages(hors_bornes) + adresse('pas une adresse', 'caster.exemple.test') +
        decouper(flux, 97, [96], premier),
        'tls_force': reglages([None] * 8 + ['on', None, None]) + adresse('http://[2001:db8::1]:8080', '') +
        decouper(flux, 97, [13, 29], dernier),
        'flux_sans_position': reglages(defaut) + adresse('', '') + decouper(obs, 97, [96], premier),
        'flux_vide': reglages(complet) + adresse('https://hub.exemple.test', 'caster.exemple.test'),
    }


def objet(**valeurs):
    return json.dumps(valeurs, ensure_ascii=False).encode()


def graines_simples():
    """Cibles sans flux RTCM : une ou deux entrées acceptées, et une refusée quand cela sert."""
    def offre(base, note):
        return bytes([len(base)]) + base.encode() + note.encode()

    def near(*lignes):
        return b''.join(struct.pack('<ddB', la, lo, k) for la, lo, k in lignes)

    # (jour, x, y, z) : une base par quart de l'entrée, vitesse régulière, en Europe
    points = b''.join(struct.pack('<4d', 30.0 * i, 0.01 * i, 0.02 * i, 0.01 * i) for i in range(48))
    recepteur = {'brand': 'Marque', 'model': 'M1', 'compat': 'compatible', 'note_fr': 'essai'}
    return {
        'fuzz_bases_offres': {'note': offre('BASE1', 'Nouvelle antenne posée le 3 mars.\nMême mât.'),
                              'note_refusee': offre('BASE2', 'texte\r\ncoupé'), 'sans_note': offre('BASE3', '')},
        'fuzz_bases_absentes': {'reglage': objet(relayees=True, absence_jours=30, fermer_alertes=False),
                                'horloge': b'-86400'},
        'fuzz_bases_regles': {'code': b'hors_plaque', 'curseur': b'1767225600000000.42.BASE1', 'mer': b'mer'},
        'fuzz_demande_moyenne': {'demande': objet(mountpoint='QVNT', reason='antenna_moved', comment='Antenne déplacée.'),
                                 'refus': 'Position déjà vérifiée.'.encode(),
                                 'autre_base': objet(mountpoint='BASE1', reason='other')},
        'fuzz_etat_public': {'reglage': objet(enabled=True), 'langue': b'en-GB,en;q=0.8,fr;q=0.5',
                             'table': b'STR;BASE1;Ville;RTCM 3.2;1005(10),1077(1);2;GPS;RESEAU;FRA;48.9;2.4;0;0;R;none;B;N;9600;'},
        'fuzz_messages_hub': {'simple': 'PPS du récepteur absent'.encode(),
                              'parametres': "inclinaison de l'antenne changée de 2.5° (seuil 1°) ; le PPP du hub "
                                            "confirmera ou non un déplacement".encode()},
        'fuzz_mouvement': {'quatre_bases': bytes([0x09]) + points, 'positions_brutes': bytes([0x08]) + points},
        'fuzz_near': {'motif': b'avance de NEAR ramen\xc3\xa9e \xc3\xa0 2 km',
                      'yaml': b'port: 2101\n  hysteresis_m: 2000.0\n',
                      'bases_et_rovers': near((48.9, 2.4, 1), (49.2, 2.4, 3), (48.95, 2.4, 0), (49.1, 2.41, 6))},
        'fuzz_osnma': {'en_service': objet(state='en_service', code=1, age_s=2, since_s=600,
                                           authenticated_sats=['E01', 'E24'], spoofed_sats=[], time_delta_s=0,
                                           alert={'active': False}),
                       'usurpation': objet(state='en_service', authenticated_sats=[], spoofed_sats=['E11'],
                                           alert={'active': True, 'reason': 'usurpation'})},
        'fuzz_publiques_recepteurs': {'premiere_liste': objet(receivers=[recepteur]),
                                      'liste_changee': objet(receivers=[recepteur], history=[]) + b'\0' +
                                      objet(receivers=[{**recepteur, 'compat': 'partial'}]),
                                      'historique_abime': b'{"receivers": [], "history": [null]}\0{"receivers": []}'},
        'fuzz_rovers_comptes': {'compte': b'\x0aalice\nBASE1', 'tous': b'\x07bob-2\n@GROUPE',
                                'mot_de_passe': b'\x0cmot de passe factice', 'controle': b'\x01al:ice\x01\nBASE 1'},
        'fuzz_vigie_entetes': {'gzip': b'\x01gzip, deflate;q=0.5, br;q=0', 'etiquettes': b'\x01"zz", "0123456789abcdef01234567"',
                               'etiquette_faible': b'\0W/"0123456789abcdef01234567-gz"'},
    }


def main():
    verifier = '--verifier' in sys.argv[1:]
    r = reserve()
    for t in (1005, 1006, 1019, 1077):
        if t not in r:
            sys.exit(f'graines_fuzz : aucune trame {t} dans les graines existantes')
    ecarts = 0
    for cible, graines in (('fuzz_sky', graines_sky(r)), ('fuzz_archive', graines_archive(r)),
                           ('fuzz_probe', graines_probe(r)), *graines_simples().items()):
        d = os.path.join(GRAINES, cible)
        if not verifier:
            os.makedirs(d, exist_ok=True)
        presents = set(os.listdir(d)) if os.path.isdir(d) else set()
        for nom, octets in sorted(graines.items()):
            assert len(octets) <= 8192, (cible, nom, len(octets))
            chemin = os.path.join(d, nom)
            if verifier:
                try:
                    with open(chemin, 'rb') as f:
                        if f.read() != octets:
                            print(f'{cible}/{nom} : différent')
                            ecarts += 1
                except OSError:
                    print(f'{cible}/{nom} : absent')
                    ecarts += 1
            else:
                with open(chemin, 'wb') as f:
                    f.write(octets)
        for nom in sorted(presents - set(graines)):
            print(f'{cible}/{nom} : graine écrite à la main (gardée)')
        print(f'{cible} : {len(graines)} graines, {sum(len(o) for o in graines.values())} octets')
    if ecarts:
        sys.exit(f'graines_fuzz : {ecarts} graine(s) à régénérer')


if __name__ == '__main__':
    main()
