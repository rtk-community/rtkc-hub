/* VBS+ : sortie RTCM d'une session rover (voir vp_sortie.h). */
#include "vbs_plus/vp_sortie.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "gnss_vrs/gv_tuiles.h"

#define RECEPTEUR_VIRTUEL "RTKC VBS+"
#define MICROLOGICIEL_VIRTUEL "0.1.0"
/* Le bit « d'autres messages suivent » d'un MSM : 12 + 12 + 30 bits après le début de la charge. */
#define OCTET_SUITE 6
#define MASQUE_SUITE 0x02u

/* Un signal du flux : début de son arc continu, dernière mesure d'entrée. */
typedef struct {
    gc_sat sat;
    gc_signal sig;
    int64_t debut_ms, vu_ms;
    bool has_verrou;
    uint64_t verrou_ms; /* temps de verrouillage d'entrée, à la dernière époque émise */
    bool rompu_attente; /* saut reçu sur une mesure qui n'a pas été émise : dû à la prochaine phase émise */
} arc;

struct vp_sortie {
    vp_reglages_sortie r;
    int64_t cadence_ms;
    ge_msm7_encoder enc;
    bool has_ref, alterne;
    bool repartir_attente; /* nouveau départ demandé, pas encore émis */
    vp_reference ref;
    bool has_dernier;
    int64_t dernier_ms;
    bool has_station;
    int64_t station_ms;
    bool gps, glonass, galileo;
    arc *arcs;
    size_t n_arcs, cap_arcs;
    vp_sortie_compteurs c;
};

void vp_reglages_sortie_defaut(vp_reglages_sortie *r)
{
    if (!r) return;
    *r = (vp_reglages_sortie){.cadence_s = VP_SORTIE_CADENCE_S,
                              .station_s = VP_SORTIE_STATION_S,
                              .tolerance_s = VP_SORTIE_TOLERANCE_S,
                              .absence_s = VP_SORTIE_ABSENCE_S,
                              .id_alterne = VP_SORTIE_ID_ALTERNE};
}

int vp_sortie_creer(const vp_reglages_sortie *r, vp_sortie **out)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    vp_reglages_sortie d;
    vp_reglages_sortie_defaut(&d);
    if (r) d = *r;
    double ms = d.cadence_s * 1e3;
    if (!(ms >= 1.0 && ms <= 3600e3) || fabs(ms - round(ms)) > 1e-6) return GC_ERR_DOMAIN;
    if (!(d.station_s > 0.0) || !isfinite(d.station_s) || !(d.tolerance_s >= 0.0 && d.tolerance_s <= 0.0005) ||
        !(d.absence_s > 0.0))
        return GC_ERR_DOMAIN;
    vp_sortie *s = calloc(1, sizeof *s);
    if (!s) return GC_ERR_NOMEM;
    s->r = d;
    s->cadence_ms = (int64_t)round(ms);
    ge_msm7_encoder_init(&s->enc);
    *out = s;
    return GC_OK;
}

void vp_sortie_liberer(vp_sortie *s)
{
    if (!s) return;
    ge_msm7_encoder_free(&s->enc);
    free(s->arcs);
    free(s);
}

const vp_sortie_compteurs *vp_sortie_cumuls(const vp_sortie *s) { return s ? &s->c : nullptr; }

static size_t longueur(const char *c)
{
    size_t n = 0;
    while (n < VP_SORTIE_CHAINE - 1 && c[n]) n++;
    return n;
}

/* Ajoute une trame à `out`. `*n` avance même quand la place manque (taille nécessaire). */
static void ajouter_trame(const uint8_t *charge, size_t len, uint8_t *out, size_t cap, size_t *n, size_t *trames)
{
    uint8_t trame[GC_MAX_FRAME];
    size_t w = 0;
    gc_frame_error fe;
    if (gc_try_encode_frame(charge, len, trame, sizeof trame, &w, &fe) != GC_OK) return;
    if (*n + w <= cap) memcpy(out + *n, trame, w);
    *n += w;
    if (trames) (*trames)++;
}

int vp_sortie_trames_station(const vp_reference *ref, bool gps, bool glonass, bool galileo, uint8_t *out, size_t cap,
                             size_t *out_len)
{
    if (!ref || !out_len || (!out && cap)) return GC_ERR_NULL;
    *out_len = 0;
    for (int z = 0; z < 3; z++)
        if (!isfinite(ref->position[z])) return GC_ERR_DOMAIN;
    double hauteur = ref->virtuelle ? 0.0 : ref->hauteur_antenne_m;
    if (!(hauteur >= 0.0 && hauteur <= GC_MAX_ANTENNA_HEIGHT_M)) return GC_ERR_DOMAIN;
    gc_station_position p = {.msg_type = 1005,
                             .station_id = ref->station_id,
                             .itrf_year = 0,
                             .gps = gps,
                             .glonass = glonass,
                             .galileo = galileo,
                             .non_physical = ref->virtuelle,
                             .single_oscillator = true,
                             .quarter_cycle = 0,
                             .x = ref->position[0],
                             .y = ref->position[1],
                             .z = ref->position[2]};
    uint8_t charge[GC_1033_MAX_LEN + 8];
    size_t len = 0, n = 0;
    if (gc_encode_1005(&p, charge, sizeof charge, &len) != GC_OK) return GC_ERR_DOMAIN;
    ajouter_trame(charge, len, out, cap, &n, nullptr);
    p.msg_type = 1006;
    p.has_antenna_height = true;
    p.antenna_height = hauteur;
    if (gc_encode_1005(&p, charge, sizeof charge, &len) != GC_OK) return GC_ERR_DOMAIN;
    ajouter_trame(charge, len, out, cap, &n, nullptr);

    const char *antenne = ref->virtuelle ? GV_ANTENNE_NULLE : ref->antenne;
    size_t n_antenne = ref->virtuelle ? strlen(GV_ANTENNE_NULLE) : longueur(ref->antenne);
    gc_receiver_info ri;
    memset(&ri, 0, sizeof ri);
    ri.station_id = ref->station_id;
    gc_rtcm_str_set(&ri.antenna, antenne, n_antenne);
    if (ref->virtuelle) {
        gc_rtcm_str_set(&ri.receiver, RECEPTEUR_VIRTUEL, strlen(RECEPTEUR_VIRTUEL));
        gc_rtcm_str_set(&ri.firmware, MICROLOGICIEL_VIRTUEL, strlen(MICROLOGICIEL_VIRTUEL));
    } else {
        gc_rtcm_str_set(&ri.antenna_serial, ref->numero_antenne, longueur(ref->numero_antenne));
        gc_rtcm_str_set(&ri.receiver, ref->recepteur, longueur(ref->recepteur));
        gc_rtcm_str_set(&ri.firmware, ref->micrologiciel, longueur(ref->micrologiciel));
        gc_rtcm_str_set(&ri.receiver_serial, ref->numero_recepteur, longueur(ref->numero_recepteur));
    }
    if (gc_encode_1033(&ri, charge, sizeof charge, &len) != GC_OK) return GC_ERR_DOMAIN;
    ajouter_trame(charge, len, out, cap, &n, nullptr);
    if (gv_encode_1008(ref->station_id, antenne, n_antenne, charge, sizeof charge, &len) != GC_OK) return GC_ERR_DOMAIN;
    ajouter_trame(charge, len, out, cap, &n, nullptr);
    *out_len = n;
    return n <= cap ? GC_OK : GC_ERR_BUF;
}

static bool meme_reference(const vp_reference *a, const vp_reference *b)
{
    if (a->virtuelle != b->virtuelle || a->station_id != b->station_id) return false;
    /* Le 1005 porte la position au dixième de millimètre. */
    for (int z = 0; z < 3; z++)
        if (!(fabs(a->position[z] - b->position[z]) < 0.5e-4)) return false;
    if (a->virtuelle) return true;
    return fabs(a->hauteur_antenne_m - b->hauteur_antenne_m) < 0.5e-4 &&
           strncmp(a->antenne, b->antenne, VP_SORTIE_CHAINE) == 0 &&
           strncmp(a->numero_antenne, b->numero_antenne, VP_SORTIE_CHAINE) == 0 &&
           strncmp(a->recepteur, b->recepteur, VP_SORTIE_CHAINE) == 0 &&
           strncmp(a->micrologiciel, b->micrologiciel, VP_SORTIE_CHAINE) == 0 &&
           strncmp(a->numero_recepteur, b->numero_recepteur, VP_SORTIE_CHAINE) == 0;
}

static arc *arc_de(vp_sortie *s, gc_sat sat, gc_signal sig, bool *nouveau)
{
    *nouveau = false;
    for (size_t i = 0; i < s->n_arcs; i++)
        if (gc_sat_cmp(s->arcs[i].sat, sat) == 0 && gc_signal_eq(s->arcs[i].sig, sig)) return &s->arcs[i];
    if (s->n_arcs == s->cap_arcs) {
        size_t cap = s->cap_arcs ? 2 * s->cap_arcs : 64;
        arc *p = realloc(s->arcs, cap * sizeof *p);
        if (!p) return nullptr;
        s->arcs = p;
        s->cap_arcs = cap;
    }
    arc *a = &s->arcs[s->n_arcs++];
    *a = (arc){.sat = sat, .sig = sig};
    *nouveau = true;
    return a;
}

/* Copie de l'époque réduite à ce qu'un MSM7 sait porter. */
[[nodiscard]] static int filtrer(const ge_epoch_obs *obs, ge_epoch_obs *e, size_t *non_emis)
{
    *e = (ge_epoch_obs){.t = obs->t, .station_id = obs->station_id};
    for (size_t i = 0; i < obs->n_sats; i++) {
        const ge_sat_obs *o = &obs->sats[i];
        if (o->sat.sys == GC_NAVIC) {
            *non_emis += o->n_signals;
            continue;
        }
        ge_sat_obs so = {.sat = o->sat, .has_glo_channel = o->has_glo_channel, .glo_channel = o->glo_channel};
        int rc = GC_OK;
        for (size_t q = 0; q < o->n_signals && rc == GC_OK; q++) {
            const ge_obs_signal *g = &o->signals[q];
            bool code = g->has_code && isfinite(g->code), phase = g->has_phase && isfinite(g->phase);
            if ((!code && !phase) || !ge_msm_signal_ok(o->sat.sys, g->sig)) {
                (*non_emis)++;
                continue;
            }
            ge_obs_signal c = *g;
            c.has_code = code;
            c.has_phase = phase;
            rc = ge_sat_obs_push(&so, &c);
        }
        if (rc == GC_OK && so.n_signals > 0) rc = ge_epoch_obs_push(e, &so);
        ge_sat_obs_free(&so);
        if (rc != GC_OK) {
            ge_epoch_obs_free(e);
            return rc;
        }
    }
    return GC_OK;
}

/* Les sauts de l'époque reçue sont notés avant tout refus : si la phase du signal n'est pas émise cette fois-ci
 * (hors grille, époque ancienne, phase absente), son temps de verrouillage repart à la prochaine émise. */
static void noter_sauts(vp_sortie *s, const ge_epoch_obs *obs, int64_t t_ms)
{
    for (size_t i = 0; i < obs->n_sats; i++)
        for (size_t q = 0; q < obs->sats[i].n_signals; q++) {
            const ge_obs_signal *g = &obs->sats[i].signals[q];
            if (!g->slip) continue;
            for (size_t z = 0; z < s->n_arcs; z++) {
                arc *a = &s->arcs[z];
                if (gc_sat_cmp(a->sat, obs->sats[i].sat) != 0 || !gc_signal_eq(a->sig, g->sig)) continue;
                if (a->debut_ms < t_ms) a->rompu_attente = true;
                break;
            }
        }
}

int vp_sortie_emettre(vp_sortie *s, const vp_reference *ref_demandee, const ge_epoch_obs *obs, bool repartir, uint8_t *out,
                      size_t cap, size_t *out_len, vp_sortie_bilan *bilan)
{
    if (!s || !out_len || !bilan || (!out && cap)) return GC_ERR_NULL;
    *out_len = 0;
    *bilan = (vp_sortie_bilan){.verdict = VP_SORTIE_RIEN};
    if (!obs || obs->n_sats == 0) {
        if (repartir) s->repartir_attente = true;
        s->c.rien++;
        return GC_OK;
    }
    if (!ref_demandee) return GC_ERR_NULL;
    if (cap < VP_SORTIE_MAX_OCTETS) {
        *out_len = VP_SORTIE_MAX_OCTETS;
        return GC_ERR_BUF;
    }
    /* Nouveau départ : l'autre numéro de station, gardé jusqu'au prochain nouveau départ. La demande reste due
     * tant qu'une époque n'est pas émise ; répétée entre-temps, elle ne compte qu'une fois. */
    if (repartir) s->repartir_attente = true;
    const bool depart = s->repartir_attente;
    const bool alterne = depart && s->r.id_alterne ? !s->alterne : s->alterne;
    vp_reference effective = *ref_demandee;
    if (alterne && (unsigned)effective.station_id + s->r.id_alterne <= 4095u)
        effective.station_id = (uint16_t)(effective.station_id + s->r.id_alterne);
    const vp_reference *ref = &effective;

    /* 1. Horodatage : sur la grille, et après la dernière époque émise. */
    double ms_frac = obs->t.frac * 1e3;
    double ms_rond = round(ms_frac);
    int64_t t_ms = obs->t.sec * 1000 + (int64_t)ms_rond;
    bilan->ecart_grille_s = (ms_frac - ms_rond) / 1e3;
    int64_t reste = t_ms % s->cadence_ms;
    if (reste != 0) {
        if (reste < 0) reste += s->cadence_ms;
        int64_t pres = 2 * reste > s->cadence_ms ? reste - s->cadence_ms : reste;
        bilan->ecart_grille_s += (double)pres / 1e3;
    }
    noter_sauts(s, obs, t_ms);
    if (reste != 0 || fabs(bilan->ecart_grille_s) > s->r.tolerance_s) {
        bilan->verdict = VP_SORTIE_HORS_GRILLE;
        s->c.hors_grille++;
        return GC_OK;
    }
    if (s->has_dernier && t_ms <= s->dernier_ms) {
        bilan->verdict = VP_SORTIE_RETOUR;
        s->c.retours++;
        return GC_OK;
    }

    /* 2. Ce que le MSM7 sait porter. */
    ge_epoch_obs e;
    int rc = filtrer(obs, &e, &bilan->n_non_emis);
    if (rc != GC_OK) return rc;
    s->c.non_emis += bilan->n_non_emis;
    if (e.n_sats == 0) {
        ge_epoch_obs_free(&e);
        bilan->verdict = VP_SORTIE_VIDE;
        s->c.vides++;
        return GC_OK;
    }

    /* 3. Référence : une nouvelle référence est une nouvelle station pour le rover. */
    bool changee = !s->has_ref || !meme_reference(&s->ref, ref);
    if (changee) {
        s->n_arcs = 0;
        ge_msm7_encoder_free(&s->enc);
        ge_msm7_encoder_init(&s->enc);
        s->gps = s->glonass = s->galileo = false;
    }
    bool vus[3] = {s->gps, s->glonass, s->galileo};
    for (size_t i = 0; i < e.n_sats; i++) {
        if (e.sats[i].sat.sys == GC_GPS) vus[0] = true;
        if (e.sats[i].sat.sys == GC_GLONASS) vus[1] = true;
        if (e.sats[i].sat.sys == GC_GALILEO) vus[2] = true;
    }
    bool indicateurs_changes = vus[0] != s->gps || vus[1] != s->glonass || vus[2] != s->galileo;
    bool station = changee || indicateurs_changes || !s->has_station ||
                   (double)(t_ms - s->station_ms) >= s->r.station_s * 1e3 - 0.5;
    size_t n = 0, trames = 0;
    if (station) {
        size_t w = 0;
        rc = vp_sortie_trames_station(ref, vus[0], vus[1], vus[2], out, cap, &w);
        if (rc != GC_OK) {
            ge_epoch_obs_free(&e);
            return rc;
        }
        n = w;
        trames = 4;
    }

    /* 4. Temps de verrouillage du flux. */
    double absence_ms = s->r.absence_s * 1e3;
    for (size_t i = 0; i < e.n_sats; i++) {
        for (size_t q = 0; q < e.sats[i].n_signals; q++) {
            ge_obs_signal *g = &e.sats[i].signals[q];
            bilan->n_signaux++;
            if (!g->has_phase) {
                g->has_lock = true;
                g->lock_ms = 0;
                continue;
            }
            bool nouveau;
            arc *a = arc_de(s, e.sats[i].sat, g->sig, &nouveau);
            if (!a) {
                ge_epoch_obs_free(&e);
                return GC_ERR_NOMEM;
            }
            bool rompu = nouveau || depart || g->slip || a->rompu_attente;
            if (!nouveau) {
                double dt_ms = (double)(t_ms - a->vu_ms);
                if (dt_ms > absence_ms) rompu = true;
                /* Les règles du rover, appliquées au temps de verrouillage d'entrée. */
                if (g->has_lock && a->has_verrou && g->lock_ms < a->verrou_ms) rompu = true;
                if (g->has_lock && (double)g->lock_ms < dt_ms * 0.9) rompu = true;
            }
            if (rompu) {
                a->debut_ms = t_ms;
                if (nouveau)
                    bilan->n_nouveaux++;
                else
                    bilan->n_sauts++;
            }
            a->rompu_attente = false;
            a->vu_ms = t_ms;
            a->has_verrou = g->has_lock;
            a->verrou_ms = g->lock_ms;
            g->has_lock = true;
            g->lock_ms = (uint64_t)(t_ms - a->debut_ms);
            g->slip = rompu;
        }
    }
    bilan->n_sat = e.n_sats;

    /* 5. MSM7 ; le dernier message ferme l'époque. */
    ge_payloads charges = {0};
    rc = ge_msm7_encode(&s->enc, &e, ref->station_id, &charges);
    ge_epoch_obs_free(&e);
    if (rc != GC_OK) {
        ge_payloads_free(&charges);
        return rc;
    }
    size_t dernier = SIZE_MAX;
    for (size_t k = 0; k < charges.n; k++)
        if (charges.items[k].len > OCTET_SUITE) dernier = k;
    for (size_t k = 0; k < charges.n; k++) {
        ge_payload *p = &charges.items[k];
        if (p->len <= OCTET_SUITE) continue;
        if (k == dernier)
            p->data[OCTET_SUITE] &= (uint8_t)~MASQUE_SUITE;
        else
            p->data[OCTET_SUITE] |= MASQUE_SUITE;
        ajouter_trame(p->data, p->len, out, cap, &n, &trames);
    }
    ge_payloads_free(&charges);
    if (n > cap) {
        *out_len = n;
        return GC_ERR_BUF;
    }
    if (dernier == SIZE_MAX) {
        /* L'encodeur n'a rien su écrire : rien n'est envoyé, pas même les messages de station. */
        bilan->verdict = VP_SORTIE_VIDE;
        s->c.vides++;
        return GC_OK;
    }

    /* 6. L'époque est émise. */
    s->alterne = alterne;
    s->repartir_attente = false;
    if (s->has_dernier) {
        int64_t manquantes = (t_ms - s->dernier_ms) / s->cadence_ms - 1;
        if (manquantes > 0) {
            bilan->epoques_manquantes = (size_t)manquantes;
            s->c.trous++;
            s->c.epoques_manquantes += (uint64_t)manquantes;
            s->c.plus_long_trou_s = fmax(s->c.plus_long_trou_s, (double)manquantes * (double)s->cadence_ms / 1e3);
        }
    }
    if (station) {
        if (s->has_station) s->c.station_max_s = fmax(s->c.station_max_s, (double)(t_ms - s->station_ms) / 1e3);
        s->has_station = true;
        s->station_ms = t_ms;
        s->c.messages_station++;
    }
    if (changee) {
        s->c.changements_reference++;
        s->ref = *ref;
        s->has_ref = true;
    }
    s->gps = vus[0];
    s->glonass = vus[1];
    s->galileo = vus[2];
    s->has_dernier = true;
    s->dernier_ms = t_ms;
    if (!s->c.has_premiere) {
        s->c.has_premiere = true;
        s->c.premiere = obs->t;
    }
    s->c.has_derniere = true;
    s->c.derniere = obs->t;
    s->c.emises++;
    s->c.trames += trames;
    s->c.octets += n;
    s->c.signaux += bilan->n_signaux;
    s->c.sauts += bilan->n_sauts;
    s->c.ecart_grille_max_s = fmax(s->c.ecart_grille_max_s, fabs(bilan->ecart_grille_s));
    bilan->verdict = VP_SORTIE_EMISE;
    bilan->station = station;
    bilan->reference_changee = changee;
    bilan->station_id = ref->station_id;
    bilan->n_trames = trames;
    bilan->n_octets = n;
    *out_len = n;
    return GC_OK;
}
