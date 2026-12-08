#!/usr/bin/env python3
"""Lecture des passages à profils de rover (mission « veille et trois constellations », docs/reel/protocole-3.md).

  python3 -I reel/profils-bilan.py DOSSIER [--tirages N] [--passages a,b,…] [--sans-passages a,b,…] [--decimales N]
      DOSSIER contient un sous-dossier par exécution (A, B, C ; § 5 du protocole), avec pour chaque passage
      « AAAA-MM-JJ-hHH-ETIQUETTE » les fichiers écrits par « vp_banc jouer » : .pr (--par-rover), .fausses, .journal.
      Écrit en Markdown : les quatre voies par profil et par tranche de distance, la règle d'acceptation (A contre
      B), trois constellations contre deux (E5), VBS+ contre VRS (E6), service complet contre service d'origine
      (E7), et la liste des épisodes de fausse fixation du VBS+ des profils à trois constellations.
      --passages / --sans-passages : ne lire que (ou tout sauf) les passages de ces étiquettes (« idf-a,idf-c »).
  python3 -I reel/profils-bilan.py --veille DOSSIER_ANCIENNE DOSSIER_NOUVELLE [DUREE_S]
      Veille seule sur des journées (journaux « AAAA-MM-JJ-… .journal ») : exclusions par base et par jour et part
      du temps hors service, ancienne contre nouvelle veille (E3).

Fausse fixation : comptée par le banc (plus de 5 cm en plan ou 10 cm en hauteur). Épisode : époques de fausse
fixation d'un même rover et d'une même voie séparées de 60 s au plus. Intervalles à 95 % : bootstrap par jour."""
import collections, csv, glob, math, os, random, re, sys

VOIES = ['base', 'vrs', 'vbs', 'vbs+']
PROFILS = ['G', 'GE', 'GEC', 'GER']
TRANCHES = [(0, 10, '0–10 km'), (10, 20, '10–20 km'), (20, 30, '20–30 km'), (30, 50, '30–50 km'), (50, 1e9, '> 50 km')]
GRAINE = 20261129


def tranche(km):
    for a, b, nom in TRANCHES:
        if a <= km < b: return nom
    return TRANCHES[-1][2]


def lire(dossier, garder=None, oter=None):
    """{(jour, heure, passage): {(evaluateur, station, profil, voie): compteurs}} et les épisodes."""
    P = {}
    for f in sorted(glob.glob(os.path.join(dossier, '*.pr'))):
        m = re.match(r'(\d{4}-\d\d-\d\d)-h(\d\d)-(.+)\.pr$', os.path.basename(f))
        simule = False
        if not m:
            # banc simulé : « scenario-mMAILLE-gGRAINE » ; la graine tient lieu de jour, la maille d'heure
            m2 = re.match(r'(.+)-m(\d+)-g(\d+)\.pr$', os.path.basename(f))
            if not m2: continue
            m = m2; simule = True
        if not os.path.exists(f[:-3] + '.txt'): continue
        cle = ('graine ' + m.group(3), m.group(2), m.group(1)) if simule else m.groups()
        if (garder and cle[2] not in garder) or (oter and cle[2] in oter): continue
        lignes = {}; rang = {}
        for r in csv.DictReader(open(f, encoding='utf-8')):
            c = {k: int(r[k]) for k in ('epoques', 'sans_correction', 'solutions', 'fixees', 'fausses', 'departs', 'departs_sans_fix')}
            c['km'] = float(r['base_km']); c['episodes'] = 0; c['liste'] = []
            # scène simulée : les copies d'un même rover (une par profil) portent des noms différents ; la distance les réunit
            nom = ('à %.1f km' % c['km']) if simule else r['nom']
            lignes[(int(r['evaluateur']), nom, r['profil'], r['voie'])] = c
            rang[int(r['rover'])] = (nom, r['profil'])
        # épisodes : gaps de 60 s au plus
        par = collections.defaultdict(list)
        ff = f[:-3] + '.fausses'
        if os.path.exists(ff):
            for r in csv.DictReader(open(ff, encoding='utf-8')):
                ir = int(r['rover'])
                if ir not in rang: continue
                par[(int(r['evaluateur']),) + rang[ir] + (r['voie'],)].append((int(r['t_s']), math.hypot(float(r['err_e']), float(r['err_n'])), float(r['err_u'])))
        for k, v in par.items():
            if k not in lignes: continue
            v.sort()
            ep = []
            for t, h, u in v:
                if ep and t - ep[-1][1] <= 60: ep[-1][1] = t; ep[-1][2] += 1; ep[-1][3] = max(ep[-1][3], h); ep[-1][4] = max(ep[-1][4], abs(u))
                else: ep.append([t, t, 1, h, abs(u)])
            lignes[k]['episodes'] = len(ep); lignes[k]['liste'] = ep
        P[cle] = lignes
    return P


def bootstrap(jours, stat, tirages):
    """Intervalle à 95 % d'une statistique calculée sur une liste de jours (tirés avec remise)."""
    if len(jours) < 2: return None
    alea = random.Random(GRAINE)
    v = []
    for _ in range(tirages):
        x = stat([alea.choice(jours) for _ in jours])
        if x is not None: v.append(x)
    if not v: return None
    v.sort()
    return v[int(0.025 * (len(v) - 1))], v[int(math.ceil(0.975 * (len(v) - 1)))]


DECIMALES = 1


def ic(x, fmt='%+.1f'):
    if fmt == '%+.1f' and DECIMALES != 1: fmt = '%%+.%df' % DECIMALES
    return '–' if x is None else ('[' + fmt + ' ; ' + fmt + ']') % x


def somme(P, cles, ev, profil, voie, champ, tr=None, stations=None):
    s = 0
    for c in cles:
        for (e, st, p, v), x in P.get(c, {}).items():
            if e == ev and p == profil and v == voie and (tr is None or tranche(x['km']) == tr) and (stations is None or st in stations): s += x[champ]
    return s


def principal(dossier, tirages, garder=None, oter=None):
    X = {x: lire(os.path.join(dossier, x), garder, oter) for x in ('A', 'B', 'C') if os.path.isdir(os.path.join(dossier, x))}
    if garder: print('Passages gardés : %s.\n' % ', '.join(sorted(garder)))
    if oter: print('Passages ôtés : %s.\n' % ', '.join(sorted(oter)))
    if 'A' not in X or not X['A']: sys.exit('aucun passage dans %s/A' % dossier)
    A = X['A']
    cles = sorted(A)
    jours = sorted({c[0] for c in cles})
    evs = sorted({k[0] for c in cles for k in A[c]})
    print('Passages lus : %d (exécution A) ; jours : %s ; rovers d\'évaluation : %s.\n' % (len(cles), ', '.join(jours), ', '.join(map(str, evs))))
    for x in ('B', 'C'):
        if x in X: print('Exécution %s : %d passages, dont %d communs avec A.' % (x, len(X[x]), len(set(X[x]) & set(A))))
    print()

    # 1. Les quatre voies, par profil et par tranche
    print('## Les quatre voies, par profil et par tranche de distance (exécution A)\n')
    trs = [t[2] for t in TRANCHES if any(tranche(x['km']) == t[2] for c in cles for x in A[c].values())]
    for ev in evs:
        print('### Rover d\'évaluation %d\n' % ev)
        print('| Tranche | Profil | Époques | ' + ' | '.join('%s : fixées, époques fausses (épisodes)' % v for v in VOIES) + ' |')
        print('|---|---|---:|' + '---|' * len(VOIES))
        for tr in trs + [None]:
            for p in PROFILS:
                n = somme(A, cles, ev, p, 'vbs+', 'epoques', tr)
                if n == 0: continue
                cells = []
                for v in VOIES:
                    e = somme(A, cles, ev, p, v, 'epoques', tr); f = somme(A, cles, ev, p, v, 'fixees', tr)
                    cells.append('%.1f %%, %d (%d)' % (100.0 * f / e if e else 0.0, somme(A, cles, ev, p, v, 'fausses', tr), somme(A, cles, ev, p, v, 'episodes', tr)))
                print('| %s | %s | %d | %s |' % (tr or '**toutes**', p, n, ' | '.join(cells)))
        print()

    # 2. La règle : A contre B
    if 'B' in X:
        Bx = X['B']; communs = [c for c in cles if c in Bx]
        print('## Règle d\'acceptation : nouvelle veille (A) contre ancienne (B), voie VBS+, %d passages communs\n' % len(communs))
        print('| Rover d\'évaluation | Profil | Unités | Époques fausses, ancienne → nouvelle | Unités avec plus | Unités avec moins | Épisodes, ancienne → nouvelle | Écart en épisodes, intervalle à 95 % | Époques fixées, ancienne → nouvelle |')
        print('|---|---|---:|---|---:|---:|---|---|---|')
        pires = []
        for ev in evs:
            for p in PROFILS + ['GE+GEC+GER']:
                ps = [p] if p in PROFILS else ['GE', 'GEC', 'GER']
                na = nb = plus = moins = unites = ea = eb = fa = fb = ep = 0
                for c in communs:
                    for q in ps:
                        a = somme(A, [c], ev, q, 'vbs+', 'fausses'); b = somme(Bx, [c], ev, q, 'vbs+', 'fausses')
                        if somme(A, [c], ev, q, 'vbs+', 'epoques') == 0: continue
                        unites += 1; na += a; nb += b
                        if a > b: plus += 1; pires.append((ev, q, c, b, a))
                        if a < b: moins += 1
                        ea += somme(A, [c], ev, q, 'vbs+', 'episodes'); eb += somme(Bx, [c], ev, q, 'vbs+', 'episodes')
                        fa += somme(A, [c], ev, q, 'vbs+', 'fixees'); fb += somme(Bx, [c], ev, q, 'vbs+', 'fixees'); ep += somme(A, [c], ev, q, 'vbs+', 'epoques')
                if unites == 0: continue
                def st(js, ps=ps, ev=ev):
                    cs = [c for j in js for c in communs if c[0] == j]
                    return sum(somme(A, cs, ev, q, 'vbs+', 'episodes') - somme(Bx, cs, ev, q, 'vbs+', 'episodes') for q in ps)
                print('| %d | %s | %d | %d → %d | %d | %d | %d → %d | %s | %.1f %% → %.1f %% |' % (ev, p, unites, nb, na, plus, moins, eb, ea, ic(bootstrap(jours, st, tirages), '%+d'),
                      100.0 * fb / ep if ep else 0, 100.0 * fa / ep if ep else 0))
        print()
        if pires:
            print('Unités avec plus de fausses fixations avec la nouvelle veille (ancienne → nouvelle) :\n')
            for ev, q, c, b, a in sorted(pires): print('- rover d\'évaluation %d, profil %s, %s %s h, %s : %d → %d' % (ev, q, c[0], c[1], c[2], b, a))
            print()
        # bases écartées pendant ces passages
        for x in ('B', 'A'):
            n = 0; np = 0
            for c in communs:
                j = os.path.join(dossier, x, '%s-h%s-%s.journal' % c)
                if not os.path.exists(j): continue
                np += 1
                for l in open(j, encoding='utf-8', errors='replace'):
                    m = re.match(r'\s*(-?\d+) s : veille, base \d+ : base écartée', l)
                    if m: n += 1
            print('Bases écartées par la veille pendant ces passages (chauffe comprise, sans panne), %s veille : %d en %d passages (%.2f par passage).' % ('ancienne' if x == 'B' else 'nouvelle', n, np, n / np if np else 0))
        print()

    # 3. Trois constellations contre deux (E5), appariées par station et par passage
    print('## Trois constellations contre deux, mêmes mesures, même service (exécution A)\n')
    print('| Rover d\'évaluation | Voie | Profil | Paires | Époques fixées : GE → profil | Écart (points), intervalle à 95 % | Époques fausses : GE → profil | Épisodes : GE → profil | Écart en épisodes, intervalle |')
    print('|---|---|---|---:|---|---|---|---|---|')
    for ev in evs:
        for v in VOIES:
            for p in ('GEC', 'GER', 'G'):
                paires = [(c, st) for c in cles for (e, st, q, vv) in A[c] if e == ev and q == p and vv == v and (ev, st, 'GE', v) in A[c]]
                if not paires: continue
                def taux(js, champ='fixees', p=p, v=v, ev=ev, paires=paires):
                    a = b = n = 0
                    for c, st in paires:
                        k = js.count(c[0])
                        if not k: continue
                        a += k * A[c][(ev, st, p, v)][champ]; b += k * A[c][(ev, st, 'GE', v)][champ]; n += k * A[c][(ev, st, 'GE', v)]['epoques']
                    if champ == 'fixees': return 100.0 * (a - b) / n if n else None
                    return a - b
                tot = lambda q, champ: sum(A[c][(ev, st, q, v)][champ] for c, st in paires)
                n = tot('GE', 'epoques')
                print('| %d | %s | %s | %d | %.1f %% → %.1f %% | %+.1f %s | %d → %d | %d → %d | %+d %s |' % (ev, v, p, len(paires), 100.0 * tot('GE', 'fixees') / n, 100.0 * tot(p, 'fixees') / n,
                      taux(jours), ic(bootstrap(jours, taux, tirages)), tot('GE', 'fausses'), tot(p, 'fausses'), tot('GE', 'episodes'), tot(p, 'episodes'),
                      taux(jours, 'episodes'), ic(bootstrap(jours, lambda js: taux(js, 'episodes'), tirages), '%+d')))
    print()

    # 4. VBS+ contre VRS (E6), par profil et par tranche jusqu'à 50 km
    print('## VBS+ contre VRS, par profil et par tranche (exécution A)\n')
    print('| Rover d\'évaluation | Profil | Tranche | Époques fixées : VRS, VBS+ | Écart (points), intervalle | Épisodes : VRS, VBS+ | Écart en épisodes, intervalle |')
    print('|---|---|---|---|---|---|---|')
    for ev in evs:
        for p in PROFILS:
            for tr in [t for t in trs if t != '> 50 km'] + ['jusqu\'à 50 km']:
                def val(js, voie, champ, tr=tr, p=p, ev=ev):
                    cs = [c for j in js for c in cles if c[0] == j]
                    if tr == 'jusqu\'à 50 km': return sum(somme(A, cs, ev, p, voie, champ, t) for t in trs if t != '> 50 km')
                    return somme(A, cs, ev, p, voie, champ, tr)
                n = val(jours, 'vbs+', 'epoques')
                if n == 0: continue
                def dtaux(js):
                    m = val(js, 'vbs+', 'epoques')
                    return 100.0 * (val(js, 'vbs+', 'fixees') - val(js, 'vrs', 'fixees')) / m if m else None
                dep = lambda js: val(js, 'vbs+', 'episodes') - val(js, 'vrs', 'episodes')
                print('| %d | %s | %s | %.1f %%, %.1f %% | %+.1f %s | %d, %d | %+d %s |' % (ev, p, tr, 100.0 * val(jours, 'vrs', 'fixees') / n, 100.0 * val(jours, 'vbs+', 'fixees') / n, dtaux(jours),
                      ic(bootstrap(jours, dtaux, tirages)), val(jours, 'vrs', 'episodes'), val(jours, 'vbs+', 'episodes'), dep(jours), ic(bootstrap(jours, dep, tirages), '%+d')))
    print()

    # 5. Service complet contre service d'origine (E7)
    if 'C' in X:
        C = X['C']; communs = [c for c in cles if c in C]
        print('## Service complet (A) contre service d\'origine (C), nouvelle veille, %d passages communs\n' % len(communs))
        print('| Rover d\'évaluation | Voie | Profil | Époques fixées : origine → complet | Écart (points), intervalle | Époques fausses : origine → complet | Épisodes : origine → complet |')
        print('|---|---|---|---|---|---|---|')
        for ev in evs:
            for v in VOIES:
                for p in ('GE', 'G'):
                    n = somme(C, communs, ev, p, v, 'epoques')
                    if n == 0: continue
                    def d(js, p=p, v=v, ev=ev):
                        cs = [c for j in js for c in communs if c[0] == j]
                        m = somme(C, cs, ev, p, v, 'epoques')
                        return 100.0 * (somme(A, cs, ev, p, v, 'fixees') - somme(C, cs, ev, p, v, 'fixees')) / m if m else None
                    print('| %d | %s | %s | %.1f %% → %.1f %% | %+.1f %s | %d → %d | %d → %d |' % (ev, v, p, 100.0 * somme(C, communs, ev, p, v, 'fixees') / n, 100.0 * somme(A, communs, ev, p, v, 'fixees') / n,
                          d(jours), ic(bootstrap(jours, d, tirages)), somme(C, communs, ev, p, v, 'fausses'), somme(A, communs, ev, p, v, 'fausses'),
                          somme(C, communs, ev, p, v, 'episodes'), somme(A, communs, ev, p, v, 'episodes')))
        print()

    # 6. Épisodes du VBS+ des profils à trois constellations
    print('## Épisodes de fausse fixation du VBS+, profils à trois constellations (exécution A)\n')
    n = 0
    for c in cles:
        for (ev, st, p, v), x in sorted(A[c].items()):
            if v != 'vbs+' or p not in ('GEC', 'GER'): continue
            for t0, t1, k, h, u in x['liste']:
                n += 1
                print('- %s %s h, %s, %s (%s, %.1f km), rover d\'évaluation %d : de %d à %d s, %d époques, jusqu\'à %.1f cm en plan et %.1f cm en hauteur' % (c[0], c[1], c[2], st, p, x['km'], ev, t0, t1, k, 100 * h, 100 * u))
    if n == 0: print('Aucun.')
    # ce que les voies ont servi
    sv = collections.defaultdict(list)
    for c in cles:
        j = os.path.join(dossier, 'A', '%s-h%s-%s.journal' % c)
        if not os.path.exists(j): continue
        for l in open(j, encoding='utf-8', errors='replace'):
            if 'satellites servis par époque' in l:
                for v, a, b, cc, d in re.findall(r'(base|vrs|vbs\+?) ([\d.]+)/([\d.]+)/([\d.]+)/([\d.]+)', l): sv[v].append((float(a), float(b), float(cc), float(d)))
    if sv:
        print('\n## Satellites servis par époque et par rover (GPS / Galileo / BeiDou / GLONASS), moyenne des passages de A\n')
        for v in VOIES:
            if sv[v]: print('- %s : %s' % (v, ' / '.join('%.1f' % (sum(x[i] for x in sv[v]) / len(sv[v])) for i in range(4))))


def veille(dossiers, duree):
    def poisson_haut(k, a=0.05):
        lo, hi = 0.0, 10.0 * (k + 5)
        for _ in range(80):
            m = 0.5 * (lo + hi)
            if sum(math.exp(-m) * m ** i / math.factorial(i) for i in range(k + 1)) > a: lo = m
            else: hi = m
        return 0.5 * (lo + hi)
    R = []
    for d in dossiers:
        n_ex = 0; jb = 0.0; t_ex = 0.0; joues = 0; par_base = collections.Counter(); temps = collections.Counter(); causes = collections.Counter()
        for f in sorted(glob.glob(os.path.join(d, '*.journal'))):
            if not os.path.exists(f[:-8] + '.txt'): continue
            noms = []; dehors = {}
            for l in open(f, encoding='utf-8', errors='replace'):
                m = re.match(r'  base +(\w{4}) : à ', l)
                if m: noms.append(m.group(1)); continue
                m = re.match(r'\s*(-?\d+) s : veille, base (\d+) : (base écartée|base revenue)(?: \(([^;)]*))?', l)
                if not m: continue
                t, q = int(m.group(1)), int(m.group(2))
                if m.group(3) == 'base écartée':
                    dehors[q] = max(t, 0)
                    if t >= 0: n_ex += 1; par_base[noms[q]] += 1; causes[(m.group(4) or '').strip()] += 1
                elif q in dehors:
                    if t > 0: t_ex += t - dehors[q]; temps[noms[q]] += t - dehors[q]
                    del dehors[q]
            for q, t0 in dehors.items(): t_ex += duree - t0; temps[noms[q]] += duree - t0
            jb += len(noms) * duree / 86400.0; joues += 1
        R.append((n_ex, jb, t_ex))
        if not joues: print('%s : aucun journal' % d); continue
        print('%s : %d journées-réseau, %.1f jours-base ; %d exclusions, soit %.3f par base et par jour (borne haute à 95 %% : %.3f) ; temps hors service : %.2f %% du temps-base' % (
            d, joues, jb, n_ex, n_ex / jb, poisson_haut(n_ex) / jb, 100.0 * t_ex / (jb * 86400.0)))
        print('  par base : ' + ', '.join('%s %d (%.1f h)' % (k, v, temps[k] / 3600.0) for k, v in par_base.most_common()))
        print('  par cause : ' + ', '.join('%s %d' % x for x in causes.most_common()))
    if len(R) == 2 and R[0][1] > 0 and R[1][1] > 0:
        (a, ja, ta), (b, jb, tb) = R
        print('ancienne → nouvelle : exclusions %d → %d ; temps hors service %.2f %% → %.2f %%' % (a, b, 100.0 * ta / (ja * 86400.0), 100.0 * tb / (jb * 86400.0)))
        if a < 10: print('E3 : non jugeable (l\'ancienne veille fait moins de 10 exclusions)')
        else: print('E3 : exclusions %s (au plus la moitié : %s) ; temps hors service %s' % ('tenu' if 2 * b <= a else 'NON tenu', '%d ≤ %.1f' % (b, a / 2), 'tenu' if 2 * tb <= ta else 'NON tenu'))


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a: sys.exit(__doc__)
    if a[0] == '--veille':
        veille(a[1:3], float(a[3]) if len(a) > 3 else 85500.0)
    else:
        tirages = 10000
        if '--tirages' in a: tirages = int(a[a.index('--tirages') + 1])
        if '--decimales' in a: DECIMALES = int(a[a.index('--decimales') + 1])
        garder = set(a[a.index('--passages') + 1].split(',')) if '--passages' in a else None
        oter = set(a[a.index('--sans-passages') + 1].split(',')) if '--sans-passages' in a else None
        principal(a[0], tirages, garder, oter)
