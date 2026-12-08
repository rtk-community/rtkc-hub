/* mnet-etat — état du réseau rapporté à une base maîtresse.
 *
 * Toutes les liaisons de --bases, fermeture du triangle, même CSV que
 * « gnss-vrs repetition fabrique --etat ».
 */

#include "liaison.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Sortie --bits : l'état complet en pleine précision, pour chaque base prise
 * tour à tour comme maîtresse (ce que rend gnss_net_state), au format de
 * l'oracle Rust (c/rtkc-net/oracle) :
 * sec_gps maîtresse base sauts sat ferme wl n1 el iono nondisp tropo sigma_iono sigma_nondisp,
 * les réels en bits IEEE 754 (16 chiffres hexadécimaux). */
typedef struct {
    FILE *f;
    char noms[8][64];
    int n;
} Bits;

static unsigned long long en_bits(double x)
{
    uint64_t u;
    memcpy(&u, &x, sizeof u);
    return (unsigned long long)u;
}

static void ecrire_bits(void *ud, const MnetPoint *p)
{
    Bits *b = ud;
    if (p->base < 0 || p->maitre < 0 || p->maitre >= b->n) return;
    fprintf(b->f, "%ld %s %s %d %c%02d %d %ld %ld %016llx %016llx %016llx %016llx %016llx %016llx\n", p->gps_sec,
            b->noms[p->maitre], p->nom, p->hops, p->sys == 1 ? 'G' : 'E', p->prn, p->ferme, p->wl, p->n1,
            en_bits(p->el), en_bits(p->iono), en_bits(p->nondisp), en_bits(p->tropo), en_bits(p->sig_i),
            en_bits(p->sig_n));
}


static void usage(FILE *sortie)
{
    fputs(
        "usage : mnet-etat --simule DOSSIER --etat F.csv --maitre NOM\n"
        "                  [--bases A,B,C] [--debut-h H] [--heures N] [--bits F.txt]\n"
        "\n"
        "Mêmes options que « gnss-vrs repetition fabrique --etat » pour\n"
        "l'état du réseau (pas la station virtuelle). --simule est le\n"
        "dossier écrit par « gnss-sim network ». Le CSV, une fois porté,\n"
        "aura une ligne par base auxiliaire et par satellite :\n"
        "AAAA MM JJ hh mm ss.sss,BASE,SAT,iono_m,nondisp_m,"
        "sigma_iono_m,sigma_nondisp_m,ferme,wl,n1\n",
        sortie);
}

/* Valeur qui suit une option. nullptr si elle manque. */
static const char *valeur(int argc, char **argv, int i, const char *option)
{
    if (i + 1 >= argc || argv[i + 1][0] == '-') {
        fprintf(stderr, "%s : valeur manquante\n", option);
        return nullptr;
    }
    return argv[i + 1];
}

static int est_nombre(const char *texte)
{
    char *fin = nullptr;

    if (texte == nullptr || texte[0] == '\0') {
        return 0;
    }
    errno = 0;
    (void)strtod(texte, &fin);
    return errno == 0 && fin != texte && *fin == '\0';
}

int main(int argc, char **argv)
{
    const char *simule = nullptr;
    const char *etat = nullptr;
    const char *maitre = nullptr;
    const char *bases = nullptr;
    const char *debut_h = nullptr;
    const char *heures = nullptr;
    const char *bits = nullptr;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            return 0;
        }
        if (strcmp(argv[i], "--simule") == 0) {
            simule = valeur(argc, argv, i, "--simule");
            if (simule == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--etat") == 0) {
            etat = valeur(argc, argv, i, "--etat");
            if (etat == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--bits") == 0) {
            bits = valeur(argc, argv, i, "--bits");
            if (bits == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--maitre") == 0) {
            maitre = valeur(argc, argv, i, "--maitre");
            if (maitre == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--bases") == 0) {
            bases = valeur(argc, argv, i, "--bases");
            if (bases == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--debut-h") == 0) {
            debut_h = valeur(argc, argv, i, "--debut-h");
            if (debut_h == nullptr) {
                return 2;
            }
            i++;
        } else if (strcmp(argv[i], "--heures") == 0) {
            heures = valeur(argc, argv, i, "--heures");
            if (heures == nullptr) {
                return 2;
            }
            i++;
        } else {
            fprintf(stderr, "option inconnue : %s\n", argv[i]);
            usage(stderr);
            return 2;
        }
    }

    if (simule == nullptr || etat == nullptr || maitre == nullptr) {
        fprintf(stderr, "options requises : --simule, --etat et --maitre\n");
        usage(stderr);
        return 2;
    }
    if ((debut_h != nullptr && !est_nombre(debut_h)) ||
        (heures != nullptr && !est_nombre(heures))) {
        fprintf(stderr, "--debut-h et --heures attendent un nombre\n");
        return 2;
    }

    {
        double h0 = debut_h != nullptr ? strtod(debut_h, nullptr) : 0.0;
        double nh = heures != nullptr ? strtod(heures, nullptr) : 24.0;
        FILE *csv;
        int code;
        if (bases == nullptr) {
            fprintf(stderr, "--bases doit nommer la maîtresse et les autres bases\n");
            return 2;
        }
        csv = fopen(etat, "w");
        if (csv == nullptr) {
            fprintf(stderr, "impossible d'écrire %s\n", etat);
            return 2;
        }
        if (bits == nullptr) {
            code = mnet_reseau(simule, maitre, bases, h0, nh, csv);
        } else {
            Bits b = {.f = fopen(bits, "w")};
            const char *p = bases;
            if (b.f == nullptr) {
                fprintf(stderr, "impossible d'écrire %s\n", bits);
                fclose(csv);
                return 2;
            }
            /* Mêmes noms, même ordre que mnet_reseau_ex. */
            while (*p && b.n < 8) {
                int n = 0;
                while (*p && *p != ',' && n < 63) b.noms[b.n][n++] = *p++;
                b.noms[b.n][n] = '\0';
                if (*p == ',') p++;
                if (b.noms[b.n][0]) b.n++;
            }
            code = mnet_reseau_ex(simule, maitre, bases, h0, nh, csv, ecrire_bits, &b);
            fclose(b.f);
        }
        fclose(csv);
        return code;
    }
}
