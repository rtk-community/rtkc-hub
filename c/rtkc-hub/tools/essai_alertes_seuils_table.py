#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""La table des seuils d'alerte montrés dans Vigie (src/alertes_seuils.c) dit la même chose que le code
qui applique ces seuils : valeurs d'origine et bornes de src/service_probe.c (rovers de contrôle) et
valeurs d'origine de src/config.c (ALERT_*), valeurs données par docker-compose.yml, et valeurs fixes relues là où elles s'appliquent (FIXES).
Aucun programme lancé à part l'essai unitaire
(« --table »), aucune base, aucun réseau.

    essai_alertes_seuils_table.py --essai build/test-alertes-seuils-san [--src src]
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ECHECS = []
# Valeurs fixes du programme : fichier, expression qui doit trouver la valeur UNE seule fois, diviseur.
FIXES = {
    ('serveur', 'agent_silent_s'): ('hote_muette.h', r'define MH_HOTE_MUET_S (\d+)', 1),
    ('flux', 'crc_ratio_warn'): ('qc_main.c', r'alert_set\(crc_ratio > ([0-9.]+),', 1),
    ('flux', 'score_min'): ('qc_main.c', r'alert_set\(w->frames > 0 && w->score < (\d+),', 1),
    ('flux', 'bench_spread_m'): ('banc.h', r'MH_BANC_ECART_MAX_M ([0-9.]+)', 1),
    ('surveillance', 'offline_min_s'): ('watch.c', r'silent_s\.v > fmax\(silent_after_s, ([0-9.]+)\)', 1),
    ('surveillance', 'rtk_ppp_disagree_s'): ('hybrid.h', r'MH_HYBRID_INCONSISTENT_ALERT_MS (\d+)', 1000),
    ('surveillance', 'jump_m'): ('../../../c_port/include/gnss_engine/ge_motion.h', r'define GE_JUMP_M ([0-9.]+)', 1),
    ('surveillance', 'adoption_wait_s'): ('adoption_diffusion.h', r'define MH_ADOPTION_ALERTE_S ([0-9.]+)', 1),
    ('surveillance', 'common_ratio'): ('fleet.h', r'define MH_FLEET_COMMON_RATIO ([0-9.]+)', 1),
    ('serveur', 'caster_failures'): ('poller.c', r'if \(p->failures == (\d+)\)', 1),
    ('serveur', 'relay_stalled_s'): ('poller.c', r"status_at < now\(\) - interval '(\d+) minutes'", 1 / 60),
    ('serveur', 'ginan_silent_s'): ('ginan.h', r'define MH_GINAN_SILENT_AFTER_S (\d+)', 1),
    ('serveur', 'offsite_backup_h'): ('host.h', r'define MH_HORS_MACHINE_HEURES (\d+)', 1),
    ('serveur', 'temp_c'): ('routes_host.c', r't >= ([0-9.]+), "host:temp"', 1),
    ('serveur', 'disk_used_pct'): ('routes_host.c', r'd >= ([0-9.]+), "host:disk"', 1),
    ('serveur', 'mem_used_pct'): ('routes_host.c', r'd >= ([0-9.]+), "host:mem"', 1),
    ('serveur', 'volume_warn_pct'): ('host.c', r'if \(used >= ([0-9.]+)\)', 1),
    ('serveur', 'volume_crit_pct'): ('host.c', r'used >= ([0-9.]+) \? "crit"', 1),
    ('serveur', 'qc_stalled_s'): ('poller.c', r'has_qc && age_s > ([0-9.]+)', 1),
    ('serveur', 'cert_warn_days'): ('frontal.h', r'MH_FRONTAL_WARN_DAYS (\d+)', 1),
    ('serveur', 'cert_crit_days'): ('frontal.h', r'MH_FRONTAL_CRIT_DAYS (\d+)', 1),
}


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--essai', required=True)
    ap.add_argument('--compose', default=str(Path(__file__).resolve().parents[3] / 'docker-compose.yml'))
    ap.add_argument('--src', default=str(Path(__file__).resolve().parent.parent / 'src'))
    a = ap.parse_args()
    src = Path(a.src)
    sonde = (src / 'service_probe.c').read_text(encoding='utf-8')
    config = (src / 'config.c').read_text(encoding='utf-8')

    # Valeurs d'origine de mh_probe_settings_default : « .champ = valeur ».
    defaut = re.search(r'void mh_probe_settings_default\(.*?\n}\n', sonde, re.S)
    verifier(defaut is not None, 'service_probe.c : mh_probe_settings_default trouvée')
    origine = {m[1]: float(m[2]) for m in re.finditer(r'\.(\w+) = ([0-9.]+)', defaut[0])} if defaut else {}
    # Lectures de l'environnement : num(get, ctx, "VARIABLE", origine, min, max, …).
    lectures = {}
    for m in re.finditer(r'num\(get, ctx, "(SERVICE_PROBE_\w+)", ([\w.]+), (\d+), (\d+),', sonde):
        d = m[2]
        lectures[m[1]] = (origine.get(d[2:]) if d.startswith('d.') else float(d), float(m[3]), float(m[4]))
    # Champ de la structure que chaque variable règle : « s->champ = … v … » juste après la lecture.
    champs = {m[1]: m[2] for m in re.finditer(
        r'num\(get, ctx, "(SERVICE_PROBE_\w+)"[^;]*;\s*s->(\w+) =', sonde)}
    alertes = {m[1]: float(m[2]) for m in re.finditer(r'get_(?:i64|f64)\("(ALERT_\w+)", "([0-9.]+)"', config)}

    # docker-compose.yml donne toujours une valeur à ces variables : « NOM: ${NOM:-valeur} ».
    compose = {m[1]: float(m[2]) for m in re.finditer(r'^\s+(\w+): \$\{\1:-([0-9]+(?:\.[0-9]+)?)\}$',
                                                      Path(a.compose).read_text(encoding='utf-8'), re.M)}

    table = subprocess.run([a.essai, '--table'], capture_output=True, text=True, check=True).stdout.split('\n')
    lignes = [l.split() for l in table if l.strip()]
    verifier(len(lignes) == 9 + len(FIXES), f'table : {9 + len(FIXES)} seuils ({len(lignes)})')
    fixes_vus = set()
    vus = set()
    for groupe, ident, variable, org, borne, mn, mx in lignes:
        org, mn, mx = float(org), float(mn), float(mx)
        vus.add(variable)
        if variable != '-':
            verifier(compose.get(variable) == org,
                     f'{variable} : docker-compose.yml donne la valeur d’origine {org:g} ({compose.get(variable)})')
        if (groupe, ident) in FIXES:
            fixes_vus.add((groupe, ident))
            fichier, motif, facteur = FIXES[(groupe, ident)]
            lues = [float(v) / facteur for v in re.findall(motif, (src / fichier).read_text(encoding='utf-8'))]
            verifier(variable == '-' and borne == '0' and lues == [org],
                     f'{groupe}/{ident} : valeur fixe {org:g} comme {fichier} ({lues})')
        elif groupe == 'flux':
            verifier(alertes.get(variable) == org and borne == '0',
                     f'{variable} : valeur d’origine {org:g} comme config.c ({alertes.get(variable)})')
        elif variable == '-':
            verifier(origine.get(ident) == org and f's->{ident}' in sonde and
                     not re.search(r's->' + ident + r' =', sonde),
                     f'{ident} : valeur fixe {org:g} comme service_probe.c ({origine.get(ident)}), sans variable')
        else:
            verifier(lectures.get(variable) == (org, mn, mx) and borne == '1',
                     f'{variable} : origine {org:g}, bornes {mn:g} à {mx:g} comme service_probe.c ({lectures.get(variable)})')
            verifier(champs.get(variable) == ident, f'{variable} : règle bien « {ident} » ({champs.get(variable)})')
    verifier(fixes_vus == set(FIXES), f'les {len(FIXES)} valeurs fixes sont toutes dans la table')
    # Les trois variables ALERT_* de seuil sont toutes là.
    for v in ('ALERT_SILENT_AFTER_S', 'ALERT_LATENCY_MS', 'ALERT_POSITION_M'):
        verifier(v in vus and v in alertes, f'{v} : dans config.c et dans la table')
    print(f'table des seuils d’alerte : {"OK" if not ECHECS else str(len(ECHECS)) + " échec(s)"}')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
