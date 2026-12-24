/* VBS+ : lecteur et contrôleur d'un flux RTCM 3 de corrections (voir vp_flux.h). */
#include "vbs_plus/vp_flux.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"

#define FILE_MAX 256      /* époques en attente : au-delà, la plus ancienne est perdue */
#define PRES_ECART_S 43200.0 /* au-delà, l'heure donnée par l'appelant l'emporte sur la dernière époque */
#define SATELLITES_MAX 512 /* une époque qui ne se ferme jamais est fermée d'office */

struct vp_flux {
    int64_t cadence_ms;
    gc_framer tramage;
    vp_flux_compteurs c;
    /* Référence annoncée. */
    bool has_ref, ref_nouvelle;
    uint16_t ref_id, ref_type;
    double ref_pos[3], ref_hauteur;
    uint64_t epoques_depuis_ref;
    bool has_ant33, has_ant08;
    uint16_t id33, id08;
    char ant33[32], ant08[32];
    bool antenne_vue; /* annonce d'antenne reçue depuis la dernière époque : à comparer à la fermeture */
    bool station_vue, has_station_t;
    int64_t station_ms;
    /* Époque en cours d'assemblage. */
    bool ouverte;
    ge_epoch_obs courante;
    int64_t courante_ms;
    /* Dernière époque rendue. */
    bool has_derniere;
    int64_t derniere_ms;
    ge_epoch derniere;
    vp_flux_epoque *file;
    size_t tete, n, cap;
};

uint64_t vp_flux_defauts(const vp_flux_compteurs *c)
{
    if (!c) return 0;
    return c->mesures_sans_station + c->numeros_meles + c->positions_incoherentes + c->antennes_incoherentes +
           c->hors_grille + c->retours + c->epoques_ouvertes + c->illisibles + c->verrous_non_remis + c->crc_faux;
}

int vp_flux_creer(double cadence_s, vp_flux **out)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    double ms = cadence_s * 1e3;
    if (!(ms >= 1.0 && ms <= 3600e3) || fabs(ms - round(ms)) > 1e-6) return GC_ERR_DOMAIN;
    vp_flux *f = calloc(1, sizeof *f);
    if (!f) return GC_ERR_NOMEM;
    f->cadence_ms = (int64_t)round(ms);
    gc_framer_init(&f->tramage);
    *out = f;
    return GC_OK;
}

void vp_flux_liberer(vp_flux *f)
{
    if (!f) return;
    gc_framer_free(&f->tramage);
    ge_epoch_obs_free(&f->courante);
    for (size_t i = 0; i < f->n; i++) ge_epoch_obs_free(&f->file[(f->tete + i) % f->cap].obs);
    free(f->file);
    free(f);
}

const vp_flux_compteurs *vp_flux_cumuls(const vp_flux *f) { return f ? &f->c : nullptr; }

bool vp_flux_prendre(vp_flux *f, vp_flux_epoque *out)
{
    if (!f || !out || f->n == 0) return false;
    *out = f->file[f->tete];
    memset(&f->file[f->tete], 0, sizeof f->file[f->tete]);
    f->tete = (f->tete + 1) % f->cap;
    f->n--;
    return true;
}

static int64_t en_ms(ge_epoch t) { return t.sec * 1000 + (int64_t)round(t.frac * 1e3); }

/* Ferme l'époque en cours : contrôles, puis mise en file. */
[[nodiscard]] static int fermer(vp_flux *f)
{
    if (!f->ouverte) return GC_OK;
    f->ouverte = false;
    int64_t t_ms = f->courante_ms;
    if (f->courante.n_sats == 0) {
        ge_epoch_obs_free(&f->courante);
        return GC_OK;
    }
    if (f->has_derniere && t_ms <= f->derniere_ms) {
        /* Répétée ou en arrière : un récepteur ne sait rien en faire. */
        f->c.retours++;
        ge_epoch_obs_free(&f->courante);
        return GC_OK;
    }
    if (t_ms % f->cadence_ms != 0) f->c.hors_grille++;
    if (f->has_derniere) {
        int64_t dt = t_ms - f->derniere_ms;
        int64_t manquantes = dt / f->cadence_ms - 1;
        if (manquantes > 0) {
            f->c.trous++;
            f->c.epoques_manquantes += (uint64_t)manquantes;
            f->c.plus_long_trou_s = fmax(f->c.plus_long_trou_s, (double)manquantes * (double)f->cadence_ms / 1e3);
        }
        if (f->ref_nouvelle) {
            /* Nouvelle référence : chaque phase doit annoncer un verrouillage plus court que l'intervalle. */
            for (size_t i = 0; i < f->courante.n_sats; i++)
                for (size_t q = 0; q < f->courante.sats[i].n_signals; q++) {
                    const ge_obs_signal *g = &f->courante.sats[i].signals[q];
                    if (g->has_phase && g->has_lock && (double)g->lock_ms >= (double)dt * 0.9) f->c.verrous_non_remis++;
                }
        }
    }
    if (f->station_vue) {
        if (f->has_station_t) f->c.station_max_s = fmax(f->c.station_max_s, (double)(t_ms - f->station_ms) / 1e3);
        f->has_station_t = true;
        f->station_ms = t_ms;
        f->station_vue = false;
    }
    if (f->antenne_vue) {
        /* Comparées une fois le groupe d'annonces complet : un changement d'antenne passe par un 1033 nouveau
         * suivi d'un 1008 nouveau, et n'est pas un désaccord. */
        if (f->has_ant33 && f->has_ant08 && f->id33 == f->id08 && memcmp(f->ant33, f->ant08, 32) != 0) f->c.antennes_incoherentes++;
        f->antenne_vue = false;
    }
    if (f->n == f->cap) {
        if (f->cap >= FILE_MAX) {
            vp_flux_epoque perdue;
            if (vp_flux_prendre(f, &perdue)) {
                /* Le changement de référence qu'elle annonçait passe à la suivante. */
                if (perdue.reference_changee) f->file[f->tete].reference_changee = true;
                f->c.epoques_perdues++;
                ge_epoch_obs_free(&perdue.obs);
            }
        } else {
            size_t cap = f->cap ? 2 * f->cap : 8;
            vp_flux_epoque *p = calloc(cap, sizeof *p);
            if (!p) {
                ge_epoch_obs_free(&f->courante);
                return GC_ERR_NOMEM;
            }
            for (size_t i = 0; i < f->n; i++) p[i] = f->file[(f->tete + i) % f->cap];
            free(f->file);
            f->file = p;
            f->cap = cap;
            f->tete = 0;
        }
    }
    vp_flux_epoque *e = &f->file[(f->tete + f->n) % f->cap];
    memset(e, 0, sizeof *e);
    e->obs = f->courante;
    memset(&f->courante, 0, sizeof f->courante);
    e->station_id = e->obs.station_id;
    e->has_position = f->has_ref;
    if (f->has_ref) {
        memcpy(e->position, f->ref_pos, sizeof e->position);
        e->hauteur_antenne_m = f->ref_hauteur;
    }
    e->reference_changee = f->ref_nouvelle;
    if (f->has_ant33)
        memcpy(e->antenne, f->ant33, sizeof e->antenne);
    else if (f->has_ant08)
        memcpy(e->antenne, f->ant08, sizeof e->antenne);
    f->n++;
    f->ref_nouvelle = false;
    f->epoques_depuis_ref++;
    f->has_derniere = true;
    f->derniere_ms = t_ms;
    f->derniere = e->obs.t;
    f->c.epoques++;
    return GC_OK;
}

static void station(vp_flux *f, const gc_station_position *p)
{
    f->c.messages_station++;
    f->station_vue = true;
    double pos[3] = {p->x, p->y, p->z};
    bool nouvelle = !f->has_ref || p->station_id != f->ref_id;
    for (int z = 0; z < 3 && !nouvelle; z++)
        if (!(fabs(pos[z] - f->ref_pos[z]) < 2e-4)) nouvelle = true;
    if (nouvelle) {
        /* Deux annonces de suite qui ne disent pas la même chose, sans mesure entre elles. */
        if (f->has_ref && p->station_id == f->ref_id && f->epoques_depuis_ref == 0 && f->ref_type != p->msg_type)
            f->c.positions_incoherentes++;
        f->has_ref = true;
        f->ref_nouvelle = true;
        f->ref_id = p->station_id;
        f->ref_type = p->msg_type;
        memcpy(f->ref_pos, pos, sizeof pos);
        f->ref_hauteur = 0.0;
        f->epoques_depuis_ref = 0;
        f->has_ant33 = f->has_ant08 = false;
        f->c.references++;
    }
    if (p->has_antenna_height) f->ref_hauteur = p->antenna_height;
}

static void antenne(vp_flux *f, uint16_t id, const char *nom, size_t n, bool est_1033)
{
    f->c.messages_antenne++;
    if (f->has_ref && id != f->ref_id) f->c.numeros_meles++;
    char *dst = est_1033 ? f->ant33 : f->ant08;
    memset(dst, 0, 32);
    memcpy(dst, nom, n < 31 ? n : 31);
    if (est_1033) {
        f->has_ant33 = true;
        f->id33 = id;
    } else {
        f->has_ant08 = true;
        f->id08 = id;
    }
    f->antenne_vue = true;
}

/* L'heure approchée qui date un MSM : celle du flux lui-même dès qu'on la connaît (GLONASS ne donne que l'heure du
 * jour, l'ambiguïté est d'un jour et non d'une semaine), sauf si l'appelant est nettement plus loin. */
static ge_epoch heure_approchee(const vp_flux *f, ge_epoch pres)
{
    if (f->ouverte) return f->courante.t;
    if (f->has_derniere && ge_epoch_diff(pres, f->derniere) <= PRES_ECART_S) return f->derniere;
    return pres;
}

[[nodiscard]] static int mesures(vp_flux *f, const uint8_t *charge, size_t len, ge_epoch pres)
{
    f->c.messages_mesures++;
    ge_msm_block b;
    memset(&b, 0, sizeof b);
    int rc = ge_msm_from_rtcm(charge, len, heure_approchee(f, pres), nullptr, 0, &b);
    if (rc == GC_NONE) {
        f->c.illisibles++;
        return GC_OK;
    }
    if (rc != GC_OK) return rc;
    if (!f->has_ref)
        f->c.mesures_sans_station++;
    else if (b.e.station_id != f->ref_id)
        f->c.numeros_meles++;
    int64_t t_ms = en_ms(b.e.t);
    if (f->ouverte && (t_ms != f->courante_ms || f->courante.n_sats > SATELLITES_MAX)) {
        /* L'époque précédente n'a jamais été fermée par son dernier message. */
        f->c.epoques_ouvertes++;
        rc = fermer(f);
        if (rc != GC_OK) {
            ge_msm_block_free(&b);
            return rc;
        }
    }
    if (!f->ouverte) {
        ge_epoch_obs_free(&f->courante);
        f->courante = (ge_epoch_obs){.t = b.e.t, .station_id = b.e.station_id};
        f->courante_ms = t_ms;
        f->ouverte = true;
    }
    for (size_t i = 0; i < b.e.n_sats && rc == GC_OK; i++) {
        ge_sat_obs *so = &b.e.sats[i];
        ge_sat_obs *deja = nullptr;
        for (size_t q = 0; q < f->courante.n_sats; q++)
            if (gc_sat_cmp(f->courante.sats[q].sat, so->sat) == 0) deja = &f->courante.sats[q];
        if (deja) {
            for (size_t q = 0; q < so->n_signals && rc == GC_OK; q++) rc = ge_sat_obs_push(deja, &so->signals[q]);
        } else {
            rc = ge_epoch_obs_push(&f->courante, so);
        }
    }
    bool suite = b.more;
    ge_msm_block_free(&b);
    if (rc != GC_OK) return rc;
    return suite ? GC_OK : fermer(f);
}

int vp_flux_pousser(vp_flux *f, const uint8_t *octets, size_t n, ge_epoch pres)
{
    if (!f || (!octets && n)) return GC_ERR_NULL;
    if (n == 0) return GC_OK;
    int rc = gc_framer_push(&f->tramage, octets, n);
    if (rc != GC_OK) return rc;
    f->c.octets += n;
    gc_frame trame;
    while (gc_framer_next_frame(&f->tramage, &trame) == GC_OK) {
        f->c.trames++;
        size_t debut = 0, len = 0;
        gc_frame_payload(trame.raw, trame.len, &debut, &len);
        const uint8_t *charge = trame.raw + debut;
        uint16_t type = gc_msg_type(charge, len);
        gc_constellation sys;
        uint8_t niveau;
        if (type == 1005 || type == 1006) {
            gc_station_position p;
            if (gc_decode_1005(charge, len, &p) == GC_OK)
                station(f, &p);
            else
                f->c.illisibles++;
        } else if (type == 1033) {
            gc_receiver_info ri;
            if (gc_decode_1033(charge, len, &ri) == GC_OK)
                antenne(f, ri.station_id, ri.antenna.s, ri.antenna.len, true);
            else
                f->c.illisibles++;
        } else if (type == 1008) {
            /* 12 bits de type, 12 de numéro, 8 de longueur, puis le nom. */
            if (len >= 4 && (size_t)charge[3] + 4 <= len)
                antenne(f, (uint16_t)(((charge[1] & 0x0Fu) << 8) | charge[2]), (const char *)charge + 4, charge[3], false);
            else
                f->c.illisibles++;
        } else if (gc_msm_kind(type, &sys, &niveau) == GC_OK) {
            if (niveau < 4) {
                f->c.autres++;
                continue;
            }
            rc = mesures(f, charge, len, pres);
            if (rc != GC_OK) return rc;
        } else {
            f->c.autres++;
        }
    }
    f->c.crc_faux = f->tramage.crc_errors;
    f->c.octets_ecartes = f->tramage.discarded;
    return GC_OK;
}
