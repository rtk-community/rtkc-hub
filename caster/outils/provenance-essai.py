# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essai du comparateur de provenance (outils/provenance.py).

Lancer : python3 -I outils/provenance-essai.py
Fabrique deux dossiers d'essai (code C écrit ici, factice), lance l'outil et vérifie :
- une fonction recopiée puis renommée est retrouvée (fichier « à examiner ») ;
- un fichier sans lien reste bas ;
- un fichier vide est « non évaluable » ;
- ni la sortie écran ni le fichier de résultats ne contiennent le moindre mot du code
  (marqueurs uniques placés dans les sources) ;
- le calibrage donne le bruit de fond de la meilleure fonction de chaque fichier ;
- un dossier illisible ou absent fait échouer l'outil sans afficher de code.
"""
import os, subprocess, sys, tempfile

ICI = os.path.dirname(os.path.abspath(__file__))
OUTIL = os.path.join(ICI, 'provenance.py')

COMMUN = r'''
static int MARQUEURcompterzz(const unsigned char *MARQUEURtamponzz, int MARQUEURlongzz)
{
	int total = 0;
	for (int i = 0; i < MARQUEURlongzz; i++) {
		if (MARQUEURtamponzz[i] == 0xD3 && i + 2 < MARQUEURlongzz) {
			int l = ((MARQUEURtamponzz[i + 1] & 3) << 8) | MARQUEURtamponzz[i + 2];
			total += l;
			i += l + 5;
		} else if (MARQUEURtamponzz[i] == '\n') {
			total--;
		}
	}
	return total > 0 ? total : -1; /* "MARQUEURchainezz" */
}
'''

SANS_LIEN = r'''
struct MARQUEURpointzz { double x, y; };
double MARQUEURairezz(const struct MARQUEURpointzz *p, unsigned n)
{
	double s = 0.0;
	unsigned j = n - 1;
	for (unsigned k = 0; k < n; j = k++)
		s += (p[j].x + p[k].x) * (p[j].y - p[k].y);
	return s / 2.0;
}
'''

def ecrire(chemin, texte):
    os.makedirs(os.path.dirname(chemin), exist_ok=True)
    with open(chemin, 'w') as f:
        f.write(texte)

def renomme(texte):
    # Copie « déguisée » : noms changés, espaces et commentaires changés.
    return (texte.replace('MARQUEURcompterzz', 'MARQUEURautrenomzz')
                 .replace('MARQUEURtamponzz', 'MARQUEURbufzz')
                 .replace('MARQUEURlongzz', 'MARQUEURnzz')
                 .replace('total', 'MARQUEURacczz')
                 .replace('\t', '    ')
                 .replace('/* "MARQUEURchainezz" */', '// autre commentaire MARQUEURcomzz'))

def lancer(*args):
    return subprocess.run([sys.executable, '-I', OUTIL, *args], capture_output=True, text=True)

def main():
    echecs = []
    def verifie(cond, msg):
        if not cond:
            echecs.append(msg)
    with tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, 'nouveau'), os.path.join(t, 'ancien')
        ecrire(os.path.join(a, 'copie.c'), renomme(COMMUN) + '\n')
        ecrire(os.path.join(a, 'propre.c'), SANS_LIEN)
        ecrire(os.path.join(a, 'vide.h'), '/* rien */\n')
        ecrire(os.path.join(b, 'sous/origine.c'), '#include <stddef.h>\n' + COMMUN)
        ecrire(os.path.join(b, 'autre.c'), 'int MARQUEURmainzz(void) { return 0; }\n')
        sortie = os.path.join(t, 'resultats.tsv')
        r = lancer(a, b, sortie)
        verifie(r.returncode == 0, 'code de retour %d' % r.returncode)
        lignes = {}
        if os.path.exists(sortie):
            with open(sortie) as f:
                contenu = f.read()
            for l in contenu.splitlines()[1:]:
                c = l.split('\t')
                if c and c[0] == 'fichier':
                    lignes[c[1]] = c
        else:
            contenu = ''
            verifie(False, 'pas de fichier de résultats')
        tout = r.stdout + r.stderr + contenu
        verifie('MARQUEUR' not in tout, 'un mot du code apparaît dans la sortie')
        verifie('0xD3' not in tout and '{' not in tout, 'du code apparaît dans la sortie')
        if 'copie.c' in lignes:
            c = lignes['copie.c']
            verifie(c[2] == 'sous/origine.c', 'meilleur fichier de copie.c : %r' % c[2])
            verifie(float(c[3]) >= 90.0, 'part fichier de copie.c trop basse : %s' % c[3])
            verifie(float(c[4]) >= 90.0, 'meilleure fonction de copie.c trop basse : %s' % c[4])
        else:
            verifie(False, 'copie.c absent des résultats')
        if 'propre.c' in lignes:
            verifie(float(lignes['propre.c'][3]) < 30.0, 'propre.c trop haut : %s' % lignes['propre.c'][3])
        else:
            verifie(False, 'propre.c absent des résultats')
        verifie('vide.h' in lignes and lignes['vide.h'][6].startswith('non évaluable'),
                'vide.h devrait être non évaluable')
        r3 = lancer('--calibre', sortie)
        verifie(r3.returncode == 0, 'calibrage : code de retour %d' % r3.returncode)
        verifie('meilleure fonction par fichier' in r3.stdout,
                'calibrage : pas de bruit de fond pour la meilleure fonction de chaque fichier')
        verifie('MARQUEUR' not in r3.stdout + r3.stderr, 'calibrage : un mot du code apparaît')
        r2 = lancer(a, os.path.join(t, 'absent'), os.path.join(t, 'r2.tsv'))
        verifie(r2.returncode != 0, 'dossier absent accepté')
        verifie('MARQUEUR' not in r2.stdout + r2.stderr, 'code affiché sur erreur')
    if echecs:
        for e in echecs:
            print('ÉCHEC :', e)
        sys.exit(1)
    print('essai du comparateur : 0 échec')

if __name__ == '__main__':
    main()
