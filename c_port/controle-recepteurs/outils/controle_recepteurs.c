/*
 * controle-recepteurs : contrôle croisé de 2 à 4 flux RTCM 3 enregistrés sur une même antenne.
 *
 *   controle-recepteurs --date AAAA-MM-JJ [--seuils FICHIER] [--texte SORTIE] [--json SORTIE]
 *                       FICHIER1 FICHIER2 [FICHIER3 [FICHIER4]]
 *
 * Code de sortie : 0 conforme, 1 anomalie, 3 non concluant, 2 erreur d'usage ou de lecture.
 * Lecture seule des fichiers donnés ; aucune connexion réseau.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "controle_recepteurs/cr_controle.h"

static size_t lire_fichier(void *ctx, uint8_t *tampon, size_t cap) { return fread(tampon, 1, cap, (FILE *)ctx); }

static void usage(void)
{
    fprintf(stderr, "usage : controle-recepteurs --date AAAA-MM-JJ [--seuils FICHIER] [--texte SORTIE] [--json SORTIE]\n"
                    "                            FICHIER1 FICHIER2 [FICHIER3 [FICHIER4]]\n");
}

static int ecrire(const char *chemin, const char *texte)
{
    if (!chemin) return fputs(texte, stdout) < 0 ? 2 : 0;
    FILE *f = fopen(chemin, "w");
    if (!f) {
        fprintf(stderr, "controle-recepteurs : écriture impossible : %s\n", chemin);
        return 2;
    }
    int rc = fputs(texte, f) < 0 ? 2 : 0;
    if (fclose(f) != 0) rc = 2;
    return rc;
}

static const char *base(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

int main(int argc, char **argv)
{
    const char *date = nullptr, *fseuils = nullptr, *ftexte = nullptr, *fjson = nullptr;
    const char *fichiers[CR_MAX_RECEPTEURS];
    size_t n = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char **cible = !strcmp(a, "--date") ? &date : !strcmp(a, "--seuils") ? &fseuils
                           : !strcmp(a, "--texte") ? &ftexte : !strcmp(a, "--json") ? &fjson : nullptr;
        if (cible) {
            if (i + 1 >= argc) {
                usage();
                return 2;
            }
            *cible = argv[++i];
        } else if (a[0] == '-') {
            usage();
            return 2;
        } else if (n < CR_MAX_RECEPTEURS) {
            fichiers[n++] = a;
        } else {
            fprintf(stderr, "controle-recepteurs : 4 fichiers au plus\n");
            return 2;
        }
    }
    unsigned y = 0, m = 0, d = 0;
    char reste = 0;
    if (!date || sscanf(date, "%4u-%2u-%2u%c", &y, &m, &d, &reste) != 3 || y < 1990 || y > 2100 || m < 1 || m > 12 ||
        d < 1 || d > 31 || n < CR_MIN_RECEPTEURS) {
        usage();
        return 2;
    }
    cr_seuils s;
    cr_seuils_defaut(&s);
    if (fseuils) {
        FILE *f = fopen(fseuils, "rb");
        if (!f) {
            fprintf(stderr, "controle-recepteurs : seuils illisibles : %s\n", fseuils);
            return 2;
        }
        char buf[CR_SEUILS_MAX_OCTETS + 1];
        size_t k = fread(buf, 1, sizeof buf, f);
        fclose(f);
        size_t ligne = 0;
        if (k > CR_SEUILS_MAX_OCTETS || cr_seuils_lire(buf, k, &s, &ligne) != GC_OK) {
            fprintf(stderr, "controle-recepteurs : fichier de seuils refusé (ligne %zu)\n", ligne);
            return 2;
        }
    }
    FILE *f[CR_MAX_RECEPTEURS] = {nullptr};
    cr_source src[CR_MAX_RECEPTEURS];
    int code = 0;
    for (size_t i = 0; i < n; i++) {
        f[i] = fopen(fichiers[i], "rb");
        if (!f[i]) {
            fprintf(stderr, "controle-recepteurs : lecture impossible : %s\n", fichiers[i]);
            code = 2;
        }
        src[i] = (cr_source){lire_fichier, f[i], base(fichiers[i])};
    }
    cr_resultat r;
    cr_verdict v = {0};
    char *t = nullptr, *j = nullptr;
    if (!code) {
        int rc = cr_analyser(src, n, ge_epoch_from_utc(y, m, d, 12, 0, 0.0), &s, &r);
        if (rc != GC_OK) {
            fprintf(stderr, "controle-recepteurs : analyse impossible (%d)\n", rc);
            code = 2;
        } else {
            if (cr_conclure(&r, &s, &v) != GC_OK || cr_texte(&r, &s, &v, &t) != GC_OK || cr_json(&r, &s, &v, &j) != GC_OK) {
                fprintf(stderr, "controle-recepteurs : mémoire épuisée\n");
                code = 2;
            } else {
                code = !v.conclu ? 3 : v.conforme ? 0 : 1;
                int e = ecrire(ftexte, t);
                if (!e && fjson) e = ecrire(fjson, j);
                if (e) code = 2;
            }
            cr_resultat_liberer(&r);
        }
    }
    for (size_t i = 0; i < n; i++)
        if (f[i]) fclose(f[i]);
    free(t);
    free(j);
    cr_verdict_liberer(&v);
    return code;
}
