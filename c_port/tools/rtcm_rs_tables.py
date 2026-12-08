#!/usr/bin/env python3
"""Tables du décodeur RTCM complet (c_port/src/gc_rtcm_full.c), tirées des sources de la crate
rtcm-rs 0.11.0 (celle de crates/gnss-codec, Cargo.lock racine) : champs de données (df/dfs.rs,
macro `df!` et `df_88591_string_with_len!`), correspondances des signaux MSM
(msg/msm_mappings.rs), fragments et messages (msg/*.rs : `msg!`, `msg_len_middle!`,
`frag_vec!`, `frag_vec_with_len!`, `frag_grid16p!`, `msm_sat_frag!`, `msm_sig_frag!`,
`msm_data_seg_frag!`) et liste des messages (msg/message.rs, macro `message!`).

    python3 -I c_port/tools/rtcm_rs_tables.py ~/.cargo/registry/src/*/rtcm-rs-0.11.0/src \
        > c_port/src/gc_rtcm_tables.h

Les résolutions et biais sont recopiés tels quels en expressions C (suffixe « f » sur chaque
littéral quand le type Rust est f32 : rustc évalue alors l'expression en f32, comme le C).
Les quatre champs écrits à la main dans rtcm-rs (df_msg1029_utf8_str, df_msg1059_biases,
df_msg1065_biases, df_msg1230_biases) sont des sortes à part, décodées dans gc_rtcm_full.c.
"""
import re
import sys
from pathlib import Path

SPECIAUX = {'df_msg1029_utf8_str': 'GC_FR_UTF8', 'df_msg1059_biases': 'GC_FR_B1059',
            'df_msg1065_biases': 'GC_FR_B1065', 'df_msg1230_biases': 'GC_FR_B1230'}
CAPS = {}


def sans_commentaires(t):
    return re.sub(r'//[^\n]*', '', t)


def invocations(t, nom):
    """Corps (entre parenthèses) de chaque `nom!(…)`, parenthèses équilibrées."""
    out = []
    for m in re.finditer(r'\b' + re.escape(nom) + r'!\s*[\(\[]', t):
        i = m.end()
        prof = 1
        j = i
        while prof:
            c = t[j]
            if c in '([':
                prof += 1
            elif c in ')]':
                prof -= 1
            j += 1
        out.append(t[i:j - 1])
    return out


def cles(corps):
    """`cle: valeur,` au premier niveau (valeur : jusqu'à la virgule de premier niveau)."""
    d = {}
    i = 0
    n = len(corps)
    while i < n:
        m = re.compile(r'\s*(\w+)\s*:\s*').match(corps, i)
        if not m:
            break
        k = m.group(1)
        j = m.end()
        prof = 0
        while j < n:
            c = corps[j]
            if c in '([':
                prof += 1
            elif c in ')]':
                prof -= 1
            elif c == ',' and prof == 0:
                break
            j += 1
        d.setdefault(k, corps[m.end():j].strip())
        i = j + 1
    return d


def tuples(liste):
    """`[(a, b), (c, d)]` → [(a, b), (c, d)]."""
    return [tuple(x.strip() for x in m.group(1).split(',')) for m in re.finditer(r'\(([^()]*)\)', liste)]


def expr_c(e, f32):
    e = e.replace('_', '')
    if f32:
        e = re.sub(r'(?<![\w.])(\d+\.\d*(?:e-?\d+)?|\d+e-?\d+)', r'\1f', e)
    return '(' + e + ')'


def main():
    src = Path(sys.argv[1])
    msgmod = sans_commentaires((src / 'msg' / 'mod.rs').read_text())
    for m in re.finditer(r'pub const (\w+): usize = (\d+);', msgmod):
        CAPS[m.group(1)] = int(m.group(2))

    def cap(v):
        return CAPS[v] if v in CAPS else int(v)

    # ---- champs de données
    dfs = sans_commentaires((src / 'df' / 'dfs.rs').read_text())
    df_list = []
    for b in invocations(dfs, 'df'):
        d = cles(b)
        df_list.append(d)
    str_list = [cles(b) for b in invocations(dfs, 'df_88591_string_with_len')]

    # ---- signaux MSM
    mapp = sans_commentaires((src / 'msg' / 'msm_mappings.rs').read_text())
    gnss = []
    for b in invocations(mapp, 'msm_mappings'):
        d = cles(b)
        sig = [(int(a), int(bd), at.strip("'")) for a, bd, at in
               re.findall(r"(\d+)\s*=>\s*(\d+)\s*\|\s*('.')", d['mappings'])]
        gnss.append((d['gnss'], sig))

    # ---- fragments
    frags = {}   # nom → (sorte, données)
    ordre = []

    def ajoute(nom, v):
        if nom in frags:
            sys.exit(f'fragment en double : {nom}')
        frags[nom] = v
        ordre.append(nom)

    for d in df_list:
        ajoute(d['id'], ('df', d))
    for d in str_list:
        ajoute(d['id'], ('str', d))
    for k, v in SPECIAUX.items():
        ajoute(k, ('special', v))
    fichiers = sorted((src / 'msg').glob('msm*_sat.rs')) + sorted((src / 'msg').glob('msg[0-9]*.rs'))
    for f in fichiers:
        t = sans_commentaires(f.read_text())
        # ordre d'apparition dans le fichier
        evts = []
        for mac in ('msg', 'msg_len_middle', 'frag_vec', 'frag_vec_with_len', 'frag_grid16p',
                    'msm_sat_frag', 'msm_sig_frag', 'msm_data_seg_frag'):
            for m in re.finditer(r'\b' + mac + r'!\s*\(', t):
                evts.append((m.start(), mac))
        evts.sort()
        corps_par_mac = {mac: iter(invocations(t, mac)) for _, mac in evts}
        for _, mac in evts:
            brut = next(corps_par_mac[mac])
            d = cles(brut)
            if mac == 'msg':
                for tu in tuples(d['fields']):
                    if len(tu) != 2:
                        sys.exit(f'{f} : champ à longueur {tu}')
                ajoute(d['id'], ('struct', [('f', a, b) for a, b in tuples(d['fields'])]))
            elif mac == 'msg_len_middle':
                ch = [('f', a, b) for a, b in tuples(d['fields1'])]
                ch.append(('len', '', d['len_field']))
                ch += [('f', a, b) for a, b in tuples(d['fields2'])]
                vn, vf = re.search(r'vec_field\s*:\s*(\w+)\s*,\s*(\w+)', brut).groups()
                ch.append(('vec', vn, vf))
                ajoute(d['id'], ('struct', ch))
            elif mac == 'frag_vec':
                ajoute(d['id'], ('vec', d['frag_id'], cap(d['cap_name'])))
            elif mac == 'frag_vec_with_len':
                ajoute(d['id'], ('vecl', d['frag_id'], cap(d['cap']), int(d['len_bits'])))
            elif mac == 'frag_grid16p':
                ajoute(d['id'], ('grid', d['frag_id']))
            elif mac == 'msm_sat_frag':
                ajoute(d['id'], ('msat', [('f', a, b) for a, b in tuples(d['fields'])]))
            elif mac == 'msm_sig_frag':
                ajoute(d['id'], ('msig', d['gnss'], [('f', a, b) for a, b in tuples(d['fields'])]))
            elif mac == 'msm_data_seg_frag':
                ajoute(d['id'], ('mseg', d['sat_id'], d['sig_id']))

    # ---- messages
    mt = sans_commentaires((src / 'msg' / 'message.rs').read_text())
    corps = invocations(mt, 'message')[-1]
    messages = [(int(n), v, i) for v, i, n in re.findall(r'"msg\d+"\s*:\s*(\w+)\((\w+)\)\s*=\s*(\d+)', corps)]

    idx = {n: i for i, n in enumerate(ordre)}
    gidx = {g: i for i, (g, _) in enumerate(gnss)}
    champs = []  # (nom, rôle, frag)

    def champs_de(liste):
        debut = len(champs)
        for role, nom, fr in liste:
            if fr not in idx:
                sys.exit(f'fragment inconnu : {fr}')
            champs.append((nom, {'f': 'GC_CH_FIELD', 'len': 'GC_CH_LEN', 'vec': 'GC_CH_VEC'}[role], idx[fr]))
        return debut, len(champs) - debut

    o = sys.stdout
    w = o.write
    w('/* SPDX-License-Identifier: AGPL-3.0-or-later\n')
    w(' * Copyright (C) 2024-2026 RTK Community */\n')
    w('/* Produit par c_port/tools/rtcm_rs_tables.py depuis rtcm-rs 0.11.0 : NE PAS MODIFIER. */\n')
    w('#ifndef GC_RTCM_TABLES_H\n#define GC_RTCM_TABLES_H\n\n')
    w('/* clang-format off */\n')
    # signaux
    w('static const gc_rr_sig GC_RR_SIGS[] = {\n')
    sig_debut = []
    k = 0
    for g, sig in gnss:
        sig_debut.append((k, len(sig)))
        for n, bd, at in sig:
            w(f"\t{{{n}, {bd}, '{at}'}}, /* {g} */\n")
            k += 1
    w('};\n')
    w('static const gc_rr_gnss GC_RR_GNSS[] = {\n')
    for (g, _), (a, n) in zip(gnss, sig_debut):
        w(f'\t{{"{g}", {a}, {n}}},\n')
    w('};\n\n')
    # fragments
    lignes = []
    for nom in ordre:
        sorte, v = frags[nom][0], frags[nom][1]
        if sorte == 'df':
            d = v
            dt = d['dt']
            f32 = dt == 'f32'
            it = d['it']
            champsdf = [f'.kind = GC_FR_DF', f'.it = GC_IT_{it}', f'.len = {d["len"]}', f'.dt = GC_DT_{dt.upper()}']
            if 'res' in d:
                e = expr_c(d['res'], f32)
                if dt in ('f64', 'f32'):
                    champsdf.append(f'.res{"32" if f32 else "64"} = {e}')
                else:
                    champsdf.append(f'.res_i = {e}')
                champsdf.append('.has_res = true')
            if 'bias' in d:
                e = expr_c(d['bias'], f32)
                if dt in ('f64', 'f32'):
                    champsdf.append(f'.bias{"32" if f32 else "64"} = {e}')
                else:
                    champsdf.append(f'.bias_i = {e}')
                champsdf.append('.has_bias = true')
            if 'inv' in d:
                champsdf.append(f'.inv = {d["inv"]}')
                champsdf.append('.has_inv = true')
            lignes.append((nom, ', '.join(champsdf)))
        elif sorte == 'str':
            lignes.append((nom, f'.kind = GC_FR_STR88591, .len = {v["len_bits"]}, .cap = {cap(v["cap"])}'))
        elif sorte == 'special':
            lignes.append((nom, f'.kind = {v}'))
        elif sorte == 'struct':
            a, n = champs_de(v)
            lignes.append((nom, f'.kind = GC_FR_STRUCT, .first = {a}, .count = {n}'))
        elif sorte == 'vec':
            lignes.append((nom, f'.kind = GC_FR_VEC, .elem = {idx[v]}, .cap = {frags[nom][2]}'))
        elif sorte == 'vecl':
            lignes.append((nom, f'.kind = GC_FR_VECL, .elem = {idx[v]}, .cap = {frags[nom][2]}, .len = {frags[nom][3]}'))
        elif sorte == 'grid':
            lignes.append((nom, f'.kind = GC_FR_GRID16, .elem = {idx[v]}'))
        elif sorte == 'msat':
            a, n = champs_de(v)
            lignes.append((nom, f'.kind = GC_FR_MSAT, .first = {a}, .count = {n}'))
        elif sorte == 'msig':
            a, n = champs_de(frags[nom][2])
            lignes.append((nom, f'.kind = GC_FR_MSIG, .first = {a}, .count = {n}, .gnss = {gidx[v]}'))
        elif sorte == 'mseg':
            lignes.append((nom, f'.kind = GC_FR_MSEG, .elem = {idx[v]}, .elem2 = {idx[frags[nom][2]]}'))
    w('static const gc_rr_field GC_RR_FIELDS[] = {\n')
    for nom, role, fr in champs:
        w(f'\t{{"{nom}", {role}, {fr}}},\n')
    w('};\n\n')
    w('static const gc_rr_frag GC_RR_FRAGS[] = {\n')
    for i, (nom, l) in enumerate(lignes):
        w(f'\t{{{l}}}, /* {i} {nom} */\n')
    w('};\n\n')
    w('static const gc_rr_msg GC_RR_MSGS[] = {\n')
    for n, v, i in sorted(messages):
        w(f'\t{{{n}, "{v}", {idx[i]}}},\n')
    w('};\n')
    w('/* clang-format on */\n\n#endif\n')


if __name__ == '__main__':
    main()
