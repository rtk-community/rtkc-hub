/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Contrôles propres au C : fichier BLQ au format d'Onsala (issue #174).
 *
 * Le fichier standard (OLOAD_GO.BLQ) écrit le nom d'une station suivi de son numéro DOMES
 * (« ALIC 50137M001 ») et finit parfois une ligne de phases par un commentaire « $$ ».
 * Attendu : aucun bloc rejeté, et la station trouvée par son code (« ALIC »), par un marqueur
 * RINEX long (« ALIC00AUS ») ou par son nom complet. Avant la correction : le bloc à « $$ »
 * final était rejeté et seul le nom complet trouvait la station.
 *
 * Un nom complet absent ne prend jamais une autre station : « ALIC 50137M002 » (numéro DOMES
 * différent) ne trouve pas « ALIC 50137M001 ». Le raccourci par les 4 premiers caractères ne
 * vaut que pour un marqueur sans espace. */
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_tides.h"

static const char BLQ_ONSALA[] =
    "$$ Ocean loading displacement\n"
    "$$ COLUMN ORDER:  M2  S2  N2  K2  K1  O1  P1  Q1  MF  MM SSA\n"
    "$$\n"
    "  ALIC 50137M001\n"
    "$$ Complete FES2004\n"
    "$$ ALIC 50137M001,            RADI TANG  lon/lat:  133.8855  -23.6701  603.242\n"
    "  .00249 .00087 .00078 .00022 .00221 .00245 .00074 .00064 .00032 .00016 .00013\n"
    "  .00166 .00074 .00032 .00018 .00175 .00107 .00058 .00024 .00004 .00001 .00001\n"
    "  .00034 .00012 .00012 .00003 .00089 .00071 .00029 .00018 .00013 .00008 .00006\n"
    "   144.5  -60.1  101.7  -54.8    4.7    9.2    5.4    0.0 -177.1  179.9 -179.4\n"
    "    80.4  104.3   71.0  106.0 -169.1  174.7 -169.2  157.7  -54.2 -107.3 -165.2\n"
    "   -48.4  -88.5  -66.1  -84.0  -27.0  -49.3  -26.9  -60.8   11.0   -1.5   -0.4\n"
    "$$\n"
    "  ABMF          97103M001\n"
    "$$ ABMF 97103M001,            RADI TANG  lon/lat:  298.4725   16.2623  -25.562\n"
    "  .01090 .00347 .00252 .00089 .00373 .00392 .00123 .00092 .00114 .00057 .00043\n"
    "  .00214 .00079 .00044 .00023 .00036 .00037 .00012 .00007 .00007 .00002 .00000\n"
    "  .00410 .00109 .00090 .00027 .00030 .00020 .00010 .00006 .00003 .00002 .00001\n"
    "    70.7   96.1   50.0   91.9   32.9   32.8   32.8   10.0  178.8  178.0  179.3\n"
    "    57.9   79.8   48.1   74.0   81.7   56.5   82.5   25.4  145.5  126.1   53.2\n"
    "  -156.7 -127.3 -175.5 -126.0  -63.0 -115.5  -62.7 -126.0 -174.8  176.2  179.3 $$\n"
    "$$ END TABLE\n";

static bool trouve(const ge_blq *b, const char *q, const char *attendu)
{
    const ge_ocean_loading *o = ge_blq_station(b, q, strlen(q));
    return o && o->station.len == strlen(attendu) && memcmp(o->station.s, attendu, o->station.len) == 0;
}

void run_c_blq_onsala(void)
{
    ge_blq b;
    C_CHECK(ge_parse_blq(BLQ_ONSALA, sizeof BLQ_ONSALA - 1, &b) == GC_OK, "BLQ d'Onsala : lecture");
    C_CHECK(b.n_rejets == 0, "BLQ d'Onsala : aucun bloc rejeté (« $$ » en fin de ligne de phases)");
    C_CHECK(b.n_stations == 2, "BLQ d'Onsala : deux stations");
    C_CHECK(trouve(&b, "ALIC", "ALIC 50137M001"), "BLQ d'Onsala : marqueur de 4 caractères (« ALIC »)");
    C_CHECK(trouve(&b, "alic00aus", "ALIC 50137M001"), "BLQ d'Onsala : marqueur long (« ALIC00AUS »)");
    C_CHECK(trouve(&b, "ALIC 50137M001", "ALIC 50137M001"), "BLQ d'Onsala : nom complet");
    C_CHECK(trouve(&b, "ABMF", "ABMF          97103M001"), "BLQ d'Onsala : bloc à « $$ » final trouvé");
    if (b.n_stations == 2)
        C_CHECK(b.stations[1].phase_deg[2][10] == 179.3, "BLQ d'Onsala : dernière phase lue avant « $$ »");
    C_CHECK(ge_blq_station(&b, "ALI", 3) == nullptr && ge_blq_station(&b, "BRST", 4) == nullptr &&
                ge_blq_station(&b, "50137M001", 9) == nullptr,
            "BLQ d'Onsala : code incomplet, station absente ou DOMES seul : rien");
    C_CHECK(ge_blq_station(&b, "ALIC 50137M002", 14) == nullptr,
            "BLQ d'Onsala : nom complet absent (autre numéro DOMES) : rien, pas l'autre station");
    C_CHECK(ge_blq_station(&b, "alic\t50137M002", 14) == nullptr,
            "BLQ d'Onsala : nom complet absent, séparé par une tabulation : rien");
    C_CHECK(ge_blq_station(&b, "ABMF 97103M001", 14) == nullptr,
            "BLQ d'Onsala : nom complet écrit autrement que dans le fichier : rien");
    ge_blq_free(&b);
}
