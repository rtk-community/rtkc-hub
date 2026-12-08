/* Lecture du fichier de seuils : clés connues, valeurs bornées, lignes bornées. */
#include <math.h>
#include <string.h>

#include "controle_recepteurs/cr_controle.h"
#include "t_commun.h"

static int lire(const char *t, cr_seuils *s, size_t *l) { return cr_seuils_lire(t, strlen(t), s, l); }

int main(void)
{
    cr_seuils s, d;
    cr_seuils_defaut(&d);
    size_t l = 99;
    s = d;
    VERIFIE(lire("", &s, &l) == GC_OK && !memcmp(&s, &d, sizeof s));
    VERIFIE(lire("# rien\n\n   \n", &s, &l) == GC_OK && !memcmp(&s, &d, sizeof s));
    VERIFIE(lire("dd_phase_rms_m 0.004\nmasque_deg = 10 # commentaire\r\n", &s, &l) == GC_OK);
    VERIFIE(s.dd_phase_rms_m == 0.004 && s.masque_deg == 10.0 && s.ligne_code_m == d.ligne_code_m);
    s = d;
    VERIFIE(lire("inconnue 1\n", &s, &l) == GC_ERR_ARG && l == 1 && !memcmp(&s, &d, sizeof s));
    VERIFIE(lire("masque_deg 10\nmasque_deg\n", &s, &l) == GC_ERR_ARG && l == 2 && !memcmp(&s, &d, sizeof s));
    VERIFIE(lire("masque_deg 10 11\n", &s, &l) == GC_ERR_ARG && l == 1);
    VERIFIE(lire("masque_deg nan\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("masque_deg inf\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("masque_deg 90\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("saut_cycles 0.5\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("masque_deg 1e\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("masque_degx 10\n", &s, &l) == GC_ERR_ARG);
    VERIFIE(lire("masque 10\n", &s, &l) == GC_ERR_ARG);
    char longue[300];
    memset(longue, ' ', sizeof longue);
    memcpy(longue, "masque_deg 10", 13);
    longue[299] = '\0';
    VERIFIE(lire(longue, &s, &l) == GC_ERR_ARG);
    char beaucoup[70 * 3 + 1];
    for (size_t i = 0; i < 70; i++) memcpy(beaucoup + 3 * i, "#x\n", 3);
    beaucoup[210] = '\0';
    VERIFIE(lire(beaucoup, &s, &l) == GC_ERR_ARG && l == 65);
    const char nul[] = "masque_deg 10\0 1\n";
    VERIFIE(cr_seuils_lire(nul, sizeof nul - 1, &s, &l) == GC_ERR_ARG);
    VERIFIE(cr_seuils_lire(nullptr, 3, &s, &l) == GC_ERR_NULL);
    /* Le fichier gelé du protocole (s'il est là) se lit sans erreur. */
    FILE *f = fopen("../../docs/mesures/seuils-quatre-recepteurs.txt", "rb");
    if (f) {
        char buf[CR_SEUILS_MAX_OCTETS + 1];
        size_t k = fread(buf, 1, sizeof buf, f);
        fclose(f);
        s = d;
        VERIFIE(k <= CR_SEUILS_MAX_OCTETS && cr_seuils_lire(buf, k, &s, &l) == GC_OK);
    }
    BILAN("t_seuils");
}
