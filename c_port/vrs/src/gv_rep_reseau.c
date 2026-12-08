/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cœur réseau et station virtuelle en continu, branchés sur un caster comme l'est vbsd : port
 * de crates/gnss-vrs/src/repetition/reseau.rs (`lancer` et tout ce qu'il partage avec le
 * jumeau, gv_rep_jumeau.c).
 *
 * Le Rust a un fil par base écoutée, un fil par écoute et par rover qui arrive, et un fil
 * principal qui reçoit leurs messages par un canal. Ici tout est dans une boucle libevent :
 * abonnements aux bases (gv_rep_abo.c), écoutes, lecture des requêtes des rovers, et une
 * minuterie de 50 ms. Les messages sont traités dans l'ordre d'arrivée des octets, puis
 * `avancer` et l'état du moteur, comme après chaque lot de messages du Rust. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_stream.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_humide.h"
#include "gnss_vrs/gv_tuiles.h"
#include "gv_rep_abo.h"
#include "gv_rep_reseau.h"

#define REFUS_AVANT_RENVOI_S 3.0
#define DEPLACEMENT_MIN_M 1.0
#define ENTETE "sod,bases,attente_ms,calcul_ms,delai_s,liaisons,sats_fermes,echecs,abonnes,servis,refuses,sonde,sonde_n_sat,sonde_fermes_min"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

void rs_dire(ge_ds *d)
{
    if (!d->oom) gv_sortie_erreur(d);
    d->len = 0;
    if (d->s) d->s[0] = 0;
}

static void ds_vider(ge_ds *d)
{
    d->len = 0;
    if (d->s) d->s[0] = 0;
}

/* `writeln!` sur un fichier sans tampon : écrit tout de suite. */
static void ecrire_ligne(FILE *f, const ge_ds *d)
{
    if (!f || d->oom) return;
    (void)fwrite(d->s ? d->s : "", 1, d->len, f);
    (void)fflush(f);
}

int64_t rs_cle(ge_epoch t) { return gc_wrap_add(t.sec, gc_f64_as_i64(round(t.frac))); }

const char *rs_regle(gv_motif m)
{
    switch (m) {
    case GV_HORS_DU_RESEAU: return "HORS";
    case GV_TRIANGLE_OUVERT: return "OUVERT";
    case GV_TROP_PEU_DE_SATELLITES: return "PEU";
    }
    return "HORS";
}

/* ---- État ------------------------------------------------------------------------------------ */
void rs_lot_free(rs_lot *l, size_t n)
{
    if (!l) return;
    for (size_t b = 0; l->obs && b < n; b++)
        if (l->has[b]) ge_epoch_obs_free(&l->obs[b]);
    free(l->obs);
    free(l->has);
    *l = (rs_lot){0};
}

int rs_etat_nouveau(rs_etat *e, const ge_sv *noms, size_t n)
{
    *e = (rs_etat){0};
    e->noms = calloc(n + 1, sizeof *e->noms);
    e->noms_c = calloc(n + 1, sizeof *e->noms_c);
    e->has_position = calloc(n + 1, sizeof *e->has_position);
    e->positions = calloc(n + 1, sizeof *e->positions);
    e->has_materiel = calloc(n + 1, sizeof *e->has_materiel);
    e->materiels = calloc(n + 1, sizeof *e->materiels);
    e->has_recu = calloc(n + 1, sizeof *e->has_recu);
    e->dernier_recu = calloc(n + 1, sizeof *e->dernier_recu);
    if (!e->noms || !e->noms_c || !e->has_position || !e->positions || !e->has_materiel || !e->materiels ||
        !e->has_recu || !e->dernier_recu)
        return GC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) {
        ge_ds d = {0};
        ge_ds_sv(&d, noms[i]);
        ge_ds_cat(&d, "");
        if (gv_ds_give(&d, &e->noms[i]) != GC_OK) return GC_ERR_NOMEM;
        e->n_noms++;
        e->noms_c[i] = (ge_name){e->noms[i].s, e->noms[i].len};
    }
    ge_nav_store_default(&e->nav);
    e->nav.gal_prefer_inav = false;
    e->intervalle_s = 30;
    e->bases_surveillees = true;
    ge_reglages_bases_default(&e->reglages_bases);
    e->refus_avant_renvoi_s = REFUS_AVANT_RENVOI_S;
    return GC_OK;
}

static void abonne_free(rs_abonne *a)
{
    if (!a) return;
    if (a->fd >= 0) close(a->fd);
    ge_msm7_encoder_free(&a->enc);
    ge_ds_free(&a->tampon);
    free(a);
}

static void reseau_free(rs_reseau *r)
{
    if (!r) return;
    ge_net_core_free(&r->core);
    free(r->coords);
    ge_surveillance_bases_free(r->bases);
    free(r);
}

void rs_surveillance_free(rs_surveillance *s)
{
    if (!s) return;
    free(s->nom);
    gv_temoin_free(s->temoin);
    gv_garde_free(s->garde);
    ge_msm7_encoder_free(&s->enc);
    if (s->journal) fclose(s->journal);
    if (s->alertes) fclose(s->alertes);
    if (s->site) {
        gv_biais_site_free(s->site->biais);
        free(s->site->chemin);
        if (s->site->has_verite) ge_net_core_free(&s->site->verite);
        free(s->site->verite_stations);
        free(s->site->mesures);
        free(s->site);
    }
    free(s);
}

void rs_etat_free(rs_etat *e)
{
    if (!e) return;
    for (size_t i = 0; i < e->n_lots; i++) rs_lot_free(&e->lots[i], e->n_noms);
    free(e->lots);
    if (e->has_dernier) {
        ge_net_epoch_free(&e->dernier_ep);
        rs_lot_free(&e->dernier_lot, e->n_noms);
    }
    reseau_free(e->reseau);
    for (size_t i = 0; i < e->n_abonnes; i++) abonne_free(e->abonnes[i]);
    free(e->abonnes);
    rs_surveillance_free(e->surveillance);
    free(e->declares);
    if (e->publication) {
        free(e->publication->chemin);
        ge_ds_free(&e->publication->ecrit);
        free(e->publication);
    }
    for (size_t i = 0; i < e->n_liaisons_surveillance; i++) {
        free((char *)e->liaisons_surveillance[i].a.s);
        free((char *)e->liaisons_surveillance[i].b.s);
    }
    free(e->liaisons_surveillance);
    for (size_t i = 0; i < e->n_stations_surveillance; i++) free((char *)e->stations_surveillance[i].s);
    free(e->stations_surveillance);
    if (e->etat_service) {
        gv_suivi_free(e->etat_service->suivi);
        gv_ecrivain_free(e->etat_service->ecrivain);
        free(e->etat_service);
    }
    for (size_t i = 0; i < e->n_noms; i++) ge_string_free(&e->noms[i]);
    free(e->noms);
    free(e->noms_c);
    free(e->has_position);
    free(e->positions);
    free(e->has_materiel);
    free(e->materiels);
    free(e->has_recu);
    free(e->dernier_recu);
    ge_nav_store_free(&e->nav);
    *e = (rs_etat){0};
}

/* ---- Messages ------------------------------------------------------------------------------- */
int rs_recevoir_position(rs_etat *e, size_t base, const double xyz[3])
{
    rs_surveillance *s = e->surveillance;
    if (s && base == e->n_noms) {
        if (!s->has_arp) {
            ge_ds d = {0};
            ge_ds_cat(&d, "reseau : témoin ");
            ge_ds_cat(&d, s->nom);
            ge_ds_cat(&d, " : position reçue\n");
            rs_dire(&d);
            ge_ds_free(&d);
        }
        s->has_arp = true;
        memcpy(s->arp, xyz, sizeof s->arp);
        gv_temoin_set_arp(s->temoin, xyz);
        return GC_OK;
    }
    if (base >= e->n_noms) return GC_OK;
    if (!e->has_position[base]) {
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : ");
        ge_ds_sv(&d, sv_s(&e->noms[base]));
        ge_ds_cat(&d, " : position reçue\n");
        rs_dire(&d);
        ge_ds_free(&d);
    }
    e->has_position[base] = true;
    memcpy(e->positions[base], xyz, sizeof e->positions[base]);
    return GC_OK;
}

int rs_recevoir_materiel(rs_etat *e, size_t base, const gc_receiver_info *info)
{
    rs_surveillance *s = e->surveillance;
    if (s && base == e->n_noms) {
        s->has_materiel = true;
        s->materiel = *info;
        gv_temoin_set_materiel(s->temoin, info);
        return GC_OK;
    }
    if (base >= e->n_noms) return GC_OK;
    if (!e->has_materiel[base]) {
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : ");
        ge_ds_sv(&d, sv_s(&e->noms[base]));
        ge_ds_cat(&d, " : antenne « ");
        ge_ds_catn(&d, info->antenna.s, info->antenna.len);
        ge_ds_cat(&d, " », récepteur « ");
        ge_ds_catn(&d, info->receiver.s, info->receiver.len);
        ge_ds_cat(&d, " »\n");
        rs_dire(&d);
        ge_ds_free(&d);
    }
    e->has_materiel[base] = true;
    e->materiels[base] = *info;
    return GC_OK;
}

int rs_recevoir_ephemeride(rs_etat *e, const ge_ephemeris *eph)
{
    bool a;
    return ge_nav_store_insert(&e->nav, eph, &a);
}

static size_t rang_lot(const rs_etat *e, int64_t k, bool *t)
{
    size_t lo = 0, hi = e->n_lots;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (e->lots[m].k == k) {
            *t = true;
            return m;
        }
        if (e->lots[m].k < k) lo = m + 1;
        else hi = m;
    }
    *t = false;
    return lo;
}

int rs_recevoir_epoque(rs_etat *e, size_t base, ge_epoch_obs *obs)
{
    rs_surveillance *s = e->surveillance;
    if (s && base == e->n_noms) {
        int rc = gv_temoin_mesure(s->temoin, obs);
        ge_epoch_obs_free(obs);
        return rc;
    }
    if (base >= e->n_noms) {
        ge_epoch_obs_free(obs);
        return GC_OK;
    }
    int64_t k = rs_cle(obs->t);
    if (e->has_recu[base]) {
        int64_t pas = gc_wrap_sub(k, e->dernier_recu[base]);
        if (pas > 0 && pas < e->intervalle_s) e->intervalle_s = pas;
    }
    e->has_recu[base] = true;
    e->dernier_recu[base] = k;
    if (e->has_traite && k <= e->dernier_traite) {
        e->tardives++;
        ge_epoch_obs_free(obs);
        return GC_OK;
    }
    bool t;
    size_t i = rang_lot(e, k, &t);
    if (!t) {
        if (e->n_lots == e->cap_lots) {
            size_t nc = e->cap_lots ? 2 * e->cap_lots : 16;
            rs_lot *g = realloc(e->lots, nc * sizeof *g);
            if (!g) {
                ge_epoch_obs_free(obs);
                return GC_ERR_NOMEM;
            }
            e->lots = g;
            e->cap_lots = nc;
        }
        rs_lot l = {.k = k, .obs = calloc(e->n_noms + 1, sizeof *l.obs), .has = calloc(e->n_noms + 1, sizeof *l.has),
                    .premier = gv_monotone()};
        if (!l.obs || !l.has) {
            free(l.obs);
            free(l.has);
            ge_epoch_obs_free(obs);
            return GC_ERR_NOMEM;
        }
        memmove(e->lots + i + 1, e->lots + i, (e->n_lots - i) * sizeof *e->lots);
        e->lots[i] = l;
        e->n_lots++;
    }
    rs_lot *l = &e->lots[i];
    if (l->has[base]) ge_epoch_obs_free(&l->obs[base]);
    l->obs[base] = *obs;
    l->has[base] = true;
    *obs = (ge_epoch_obs){0};
    return GC_OK;
}

/* `attendue`. */
static bool attendue(const rs_etat *e, size_t b, int64_t k)
{
    return e->has_recu[b] && gc_wrap_mul(gc_wrap_sub(k, e->dernier_recu[b]), 2) <= gc_wrap_mul(e->intervalle_s, 5);
}

/* `mur`. */
static bool mur(const rs_etat *e, const rs_reglages *r, const rs_lot *l, bool attente_nulle)
{
    double a = attente_nulle ? 0.0 : r->attente_s;
    if (gv_monotone() - l->premier >= gv_horloge_duree_mur(&r->horloge, a)) return true;
    for (size_t b = 0; b < e->n_noms; b++)
        if (!l->has[b] && attendue(e, b, l->k)) return false;
    return true;
}

bool rs_premier_lot(rs_etat *e, rs_lot *lot)
{
    if (e->n_lots == 0) return false;
    *lot = e->lots[0];
    memmove(e->lots, e->lots + 1, (e->n_lots - 1) * sizeof *e->lots);
    e->n_lots--;
    return true;
}

/* ---- Naissance du cœur ----------------------------------------------------------------------- */
static void noter_signaux(ge_net_station *st, const ge_epoch_obs *obs)
{
    for (size_t s = 0; s < obs->n_sats; s++) {
        const ge_sat_obs *so = &obs->sats[s];
        int sys = (int)so->sat.sys;
        for (size_t x = 0; x < so->n_signals; x++) {
            const ge_obs_signal *sg = &so->signals[x];
            if (!sg->has_phase || sys < 0 || sys >= GE_NET_MAX_SYS) continue;
            uint8_t b = sg->sig.band;
            if (b < 32) {
                st->has_bands[sys] = true;
                st->bands[sys] |= 1u << b;
            }
            ge_phase_codes *pc = nullptr;
            for (size_t k = 0; k < st->n_phase_codes; k++)
                if (st->phase_codes[k].sys == so->sat.sys && st->phase_codes[k].band == b) pc = &st->phase_codes[k];
            if (!pc) {
                if (st->n_phase_codes >= GE_NET_MAX_PHASE_CODES) continue;
                pc = &st->phase_codes[st->n_phase_codes++];
                *pc = (ge_phase_codes){.sys = so->sat.sys, .band = b};
            }
            uint32_t a = sg->sig.attr;
            if (a < 128) pc->chars[a / 64] |= UINT64_C(1) << (a % 64);
        }
    }
}

static const char *texte_l2_dbg(bool has, ge_l2_code c)
{
    if (!has) return "None";
    return c == GE_L2_PY ? "Some(Py)" : "Some(Civil)";
}

int rs_naitre(rs_etat *e, const rs_reglages *r, bool attente_nulle)
{
    for (size_t b = 0; b < e->n_noms; b++)
        if (!e->has_position[b] || !e->has_materiel[b]) return GC_OK;
    size_t mures = 0;
    for (size_t i = 0; i < e->n_lots; i++) mures += mur(e, r, &e->lots[i], attente_nulle);
    if (mures < r->amorce) return GC_OK;
    size_t n = e->n_noms;
    ge_net_station *st = calloc(n + 1, sizeof *st);
    double(*marq)[3] = calloc(n + 1, sizeof *marq);
    rs_reseau *res = calloc(1, sizeof *res);
    ge_ds msg = {0};
    int rc = GC_OK;
    if (!st || !marq || !res) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t b = 0; b < n; b++) {
        ge_net_station *s = &st[b];
        ge_net_station_new(s, e->noms[b].s, e->noms[b].len, e->positions[b]);
        const gc_receiver_info *info = &e->materiels[b];
        ge_antenna_match how;
        s->antenna = ge_antex_receiver_or_no_radome(r->atx, info->antenna.s, info->antenna.len, info->antenna_serial.s,
                                                    info->antenna_serial.len, &how);
        if (!s->antenna) {
            ge_ds_cat(&msg, "reseau : ");
            ge_ds_sv(&msg, sv_s(&e->noms[b]));
            ge_ds_cat(&msg, " : antenne « ");
            ge_ds_catn(&msg, info->antenna.s, info->antenna.len);
            ge_ds_cat(&msg, " » absente du fichier de calibration\n");
            rs_dire(&msg);
        }
        s->receiver = info->receiver.s;
        s->receiver_len = info->receiver.len;
        s->has_l2_tracked = true;
        for (size_t i = 0; i < e->n_lots; i++) {
            if (!e->lots[i].has[b]) continue;
            ge_l2_tracked_add(&s->l2_tracked, &e->lots[i].obs[b]);
            noter_signaux(s, &e->lots[i].obs[b]);
        }
        if (e->declares) {
            const ge_net_station *d = &e->declares[b].st;
            memcpy(s->has_bands, d->has_bands, sizeof s->has_bands);
            memcpy(s->bands, d->bands, sizeof s->bands);
            memcpy(s->phase_codes, d->phase_codes, sizeof s->phase_codes);
            s->n_phase_codes = d->n_phase_codes;
            s->l2_tracked = d->l2_tracked;
        }
        memcpy(marq[b], e->positions[b], sizeof marq[b]);
    }
    rc = gv_plan_du_reseau((const double (*)[3])marq, n, &res->plan);
    if (rc == GC_NONE) {
        ge_ds_cat(&msg, "reseau : géométrie du réseau illisible\n");
        rs_dire(&msg);
        rc = GC_OK;
        goto fin;
    }
    if (rc != GC_OK) goto fin;
    res->coords = malloc((2 * n + 1) * sizeof *res->coords);
    if (!res->coords) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    gv_coordonnees(&res->plan, (const double (*)[3])marq, n, res->coords);
    res->n = n;
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    if (r->has_trou_max) cfg.max_gap_s = r->trou_max_s;
    cfg.surveillance_links = e->liaisons_surveillance;
    cfg.n_surveillance_links = e->n_liaisons_surveillance;
    cfg.surveillance_only = e->stations_surveillance;
    cfg.n_surveillance_only = e->n_stations_surveillance;
    if ((rc = ge_net_core_new(&res->core, &cfg, st, n)) != GC_OK) goto fin;
    const ge_net_core *c = &res->core;
    for (size_t i = 0; i < c->n_links; i++) {
        const ge_net_link *l = &c->links[i];
        if (!l->surveillance_only) continue;
        ge_ds_cat(&msg, "reseau : liaison de surveillance ");
        ge_ds_catn(&msg, c->stations[l->a].name, c->stations[l->a].name_len);
        ge_ds_ch(&msg, '-');
        ge_ds_catn(&msg, c->stations[l->b].name, c->stations[l->b].name_len);
        ge_ds_cat(&msg, " (");
        gv_ds_f(&msg, l->len_m / 1000.0, 0);
        ge_ds_cat(&msg, " km), hors des triangles\n");
        rs_dire(&msg);
    }
    ge_ds_cat(&msg, "reseau : cœur créé, ");
    gv_ds_u(&msg, c->n_links);
    ge_ds_cat(&msg, " liaisons, ");
    gv_ds_u(&msg, c->n_triangles);
    ge_ds_cat(&msg, " triangles, code L2 du réseau ");
    ge_ds_cat(&msg, texte_l2_dbg(c->has_l2_plan, c->l2_plan));
    ge_ds_cat(&msg, " (");
    for (size_t b = 0; b < n && b < c->n_stations; b++) {
        if (b) ge_ds_ch(&msg, ' ');
        ge_ds_sv(&msg, sv_s(&e->noms[b]));
        ge_ds_ch(&msg, ':');
        ge_ds_cat(&msg, texte_l2_dbg(c->has_l2_station[b], c->l2_station[b]));
    }
    ge_ds_cat(&msg, ")\n");
    rs_dire(&msg);
    if (e->bases_surveillees && (rc = ge_surveillance_bases_new(&res->bases, c->n_stations, &e->reglages_bases)) != GC_OK)
        goto fin;
    e->reseau = res;
    res = nullptr;
fin:
    if (res) {
        if (res->core.stations) ge_net_core_free(&res->core);
        free(res->coords);
        free(res);
    }
    free(st);
    free(marq);
    ge_ds_free(&msg);
    return rc;
}

/* ---- Zones retirées --------------------------------------------------------------------------- */
bool rs_retiree(const rs_etat *e, bool has_zone, size_t zone)
{
    return e->surveillance && has_zone && gv_garde_retiree(e->surveillance->garde, zone);
}

bool rs_zone_ecartee(const rs_etat *e, bool has_zone, size_t zone)
{
    const rs_reseau *r = e->reseau;
    if (!r || !r->bases || !has_zone || zone >= r->core.n_triangles) return false;
    return ge_surveillance_bases_zone_ecartee(r->bases, r->core.triangles[zone].stations, 3);
}

/* ---- Demandes --------------------------------------------------------------------------------- */
static int demande_en(const rs_etat *e, const ge_net_epoch *ep, const rs_lot *lot, const ge_epoch_obs **refs, double lat,
                      double lon, double alt, uint16_t id, gv_demande *d)
{
    (void)ep;
    const rs_reseau *r = e->reseau;
    ge_geodetic g = {gc_to_radians(lat), gc_to_radians(lon), alt};
    double est, nord;
    gv_plan_projeter_geo(&r->plan, &g, &est, &nord);
    for (size_t b = 0; b < e->n_noms; b++) refs[b] = lot->has[b] ? &lot->obs[b] : nullptr;
    *d = (gv_demande){.nav = &e->nav,
                      .coords = r->coords,
                      .n_coords = r->n,
                      .est_m = est,
                      .nord_m = nord,
                      .bases = refs,
                      .n_bases = e->n_noms,
                      .station_id = id,
                      .methode = GV_LINEAIRE};
    ge_geodetic_to_ecef(g, d->position);
    return GC_OK;
}

int rs_juger_point(const rs_etat *e, const ge_net_epoch *ep, const rs_lot *lot, double lat, double lon, double alt,
                   uint16_t id, gv_decision *d)
{
    const ge_epoch_obs **refs = calloc(e->n_noms + 1, sizeof *refs);
    if (!refs) return GC_ERR_NOMEM;
    gv_demande dm;
    (void)demande_en(e, ep, lot, refs, lat, lon, alt, id, &dm);
    int rc = gv_juger(&e->reseau->core, ep, &dm, d);
    free(refs);
    return rc;
}

/* `ajouter_materiel` : la 1033 de la base d'ancrage (réglage `materiel-ancre`).
 *
 * Écart voulu avec le Rust et vbsd (décision du propriétaire, 16/12/2026) : `composer` retire des
 * observations la correction d'antenne de l'ancre (elles sont ramenées à une antenne neutre à
 * l'ARP). Annoncer l'antenne réelle de l'ancre ferait réappliquer cette correction par le rover (double
 * correction). Quand les observations ont été neutralisées (`antenne_neutralisee`), la 1033 annonce donc
 * GV_ANTENNE_NULLE, comme la voie tuile et le VBS+ (numéro de série et réglage d'antenne remis à zéro ;
 * récepteur et micrologiciel de l'ancre conservés). Si l'antenne de l'ancre n'est pas dans l'ANTEX,
 * rien n'a été retiré : la 1033 reste celle de l'ancre. Le Rust envoie toujours celle de l'ancre. */
int rs_ajouter_materiel(const rs_etat *e, const rs_reglages *r, gv_synthese *faite, uint16_t id)
{
    if (!r->materiel_ancre || faite->ancrage >= e->n_noms || !e->has_materiel[faite->ancrage]) return GC_OK;
    gc_receiver_info info = e->materiels[faite->ancrage];
    info.station_id = id;
    if (faite->antenne_neutralisee) {
        gc_rtcm_str_set(&info.antenna, GV_ANTENNE_NULLE, strlen(GV_ANTENNE_NULLE));
        info.antenna_setup_id = 0;
        gc_rtcm_str_set(&info.antenna_serial, "", 0);
    }
    uint8_t b[GC_1033_MAX_LEN];
    size_t k = 0;
    if (gc_encode_1033(&info, b, sizeof b, &k) != GC_OK) return GC_OK;
    uint8_t f[GC_MAX_FRAME];
    size_t kf = 0;
    if (gc_encode_frame(b, k, f, sizeof f, &kf) != GC_OK) return GC_OK;
    uint8_t *g = realloc(faite->rtcm, faite->rtcm_len + kf + 1);
    if (!g) return GC_ERR_NOMEM;
    memcpy(g + faite->rtcm_len, f, kf);
    faite->rtcm = g;
    faite->rtcm_len += kf;
    return GC_OK;
}

/* `decider` : GC_OK (*d), GC_NONE (pas de décision). */
static int decider(const rs_etat *e, const rs_reglages *r, const ge_net_epoch *ep, const rs_lot *lot, rs_abonne *a,
                   gv_decision *d)
{
    uint16_t id = gv_identifiant_tuile(a->lat_deg, a->lon_deg);
    double lat = a->lat_deg, lon = a->lon_deg;
    if (!a->exact) {
        int rc = rs_juger_point(e, ep, lot, lat, lon, a->alt_m, id, d);
        if (rc != GC_OK) return rc;
        if (!d->sert) return GC_OK;
        gv_decision_free(d);
        gv_tuile_deg(a->lat_deg, a->lon_deg, &lat, &lon);
    }
    const ge_epoch_obs **refs = calloc(e->n_noms + 1, sizeof *refs);
    if (!refs) return GC_ERR_NOMEM;
    gv_demande dm;
    (void)demande_en(e, ep, lot, refs, lat, lon, a->alt_m, id, &dm);
    int rc = gv_servir(&e->reseau->core, ep, &dm, &a->enc, d);
    free(refs);
    if (rc == GC_OK && d->sert && (rc = rs_ajouter_materiel(e, r, &d->synthese, id)) != GC_OK) gv_decision_free(d);
    return rc;
}

/* ---- Témoin ------------------------------------------------------------------------------------ */
static void nom_zone(const rs_etat *e, size_t z, ge_ds *d)
{
    const rs_reseau *r = e->reseau;
    if (!r || z >= r->core.n_triangles) {
        ge_ds_cat(d, "triangle ");
        gv_ds_u(d, z);
        return;
    }
    for (int i = 0; i < 3; i++) {
        if (i) ge_ds_ch(d, '-');
        size_t s = r->core.triangles[z].stations[i];
        if (s < e->n_noms) ge_ds_sv(d, sv_s(&e->noms[s]));
        else ge_ds_ch(d, '?');
    }
}

static void alerte_texte(ge_ds *d, ge_sv texte)
{
    for (size_t i = 0; i < texte.n; i++) ge_ds_ch(d, texte.p[i] == '"' ? '\'' : texte.p[i]);
}

/* `annoncer(f)`. */
static int annoncer(rs_surveillance *s, gv_fermeture *f)
{
    rs_site *site = s->site;
    if (!site) return GC_OK;
    size_t nh;
    const gv_jour_site *h = gv_biais_site_historique(site->biais, &nh);
    ge_string t = {0};
    int rc = gv_ecrire_historique(h, nh, &t);
    if (rc != GC_OK) return rc;
    ge_ds err = {0};
    if (gv_ecrire_fichier(site->chemin, t.s ? t.s : "", t.len, &err) == GC_ERR_DOMAIN) {
        /* `{chemin} : {e}` (déjà écrit par gv_ecrire_fichier). */
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : ");
        ge_ds_catn(&d, err.s ? err.s : "", err.len);
        ge_ds_ch(&d, '\n');
        rs_dire(&d);
        ge_ds_free(&d);
    }
    ge_ds_free(&err);
    ge_string_free(&t);
    ge_string jour = {0}, etat = {0};
    if ((rc = gv_aaaa_jjj(f->jour.jour, &jour)) != GC_OK) return rc;
    if ((rc = gv_etat_site_texte(&f->etat, &etat)) != GC_OK) {
        ge_string_free(&jour);
        return rc;
    }
    ge_ds d = {0};
    ge_ds_cat(&d, "reseau : station témoin ");
    ge_ds_cat(&d, s->nom);
    ge_ds_cat(&d, " : jour ");
    ge_ds_sv(&d, sv_s(&jour));
    ge_ds_cat(&d, " fermé (");
    gv_ds_u(&d, f->jour.epoques);
    ge_ds_cat(&d, " époques) : mesure sans filtre ");
    gv_ds_plus(&d, f->jour.enu_m[2] * 1000.0, 0);
    ge_ds_cat(&d, " mm en hauteur");
    if (f->has_reste) {
        ge_ds_cat(&d, ", reste ");
        gv_ds_plus(&d, f->reste_m[2] * 1000.0, 0);
        ge_ds_cat(&d, " mm une fois le biais connu retiré");
    }
    ge_ds_cat(&d, " ; ");
    ge_ds_sv(&d, sv_s(&etat));
    ge_ds_ch(&d, '\n');
    rs_dire(&d);
    if (f->has_changement) {
        ge_ds_cat(&d, "reseau : ALERTE station témoin ");
        ge_ds_cat(&d, s->nom);
        ge_ds_cat(&d, " : ");
        ge_ds_sv(&d, sv_s(&f->changement));
        ge_ds_ch(&d, '\n');
        rs_dire(&d);
        if (s->alertes) {
            ge_ds_sv(&d, sv_s(&jour));
            ge_ds_cat(&d, ",changement,");
            ge_ds_cat(&d, s->nom);
            ge_ds_cat(&d, ",,\"");
            alerte_texte(&d, sv_s(&f->changement));
            ge_ds_cat(&d, "\"\n");
            ecrire_ligne(s->alertes, &d);
            ds_vider(&d);
        }
    }
    ge_ds_free(&d);
    ge_string_free(&jour);
    ge_string_free(&etat);
    return GC_OK;
}

void rs_surveillance_terminer(rs_surveillance *s)
{
    if (!s || !s->site) return;
    bool has;
    gv_fermeture f;
    if (gv_biais_site_fermer(s->site->biais, &has, &f) == GC_OK && has) {
        (void)annoncer(s, &f);
        gv_fermeture_free(&f);
    }
}

static const rs_mesure_site *site_mesure(const rs_site *s, int64_t k)
{
    for (size_t i = 0; s && i < s->n_mesures; i++)
        if (s->mesures[i].k == k) return &s->mesures[i];
    return nullptr;
}

/* `mesurer_site` : mesure sans filtre du témoin à l'époque `t`. */
static int mesurer_site(rs_etat *e, const rs_reglages *r, const ge_net_epoch *ep, const rs_lot *lot, ge_epoch t)
{
    rs_surveillance *s = e->surveillance;
    rs_site *site = s->site;
    if (!site || !s->has_arp || !s->has_materiel) return GC_OK;
    const rs_reseau *res = e->reseau;
    const ge_net_core *core = &res->core;
    int rc = GC_OK;
    if (!site->has_verite) {
        size_t na = gv_temoin_mesures_en_attente(s->temoin);
        if (na < (r->amorce > 1 ? r->amorce : 1)) return GC_OK;
        ge_net_station st;
        ge_net_station_new(&st, s->nom, strlen(s->nom), s->arp);
        ge_antenna_match how;
        st.antenna = ge_antex_receiver_or_no_radome(r->atx, s->materiel.antenna.s, s->materiel.antenna.len,
                                                    s->materiel.antenna_serial.s, s->materiel.antenna_serial.len, &how);
        st.receiver = s->materiel.receiver.s;
        st.receiver_len = s->materiel.receiver.len;
        st.has_l2_tracked = true;
        for (size_t i = 0; i < na; i++) {
            const ge_epoch_obs *o = gv_temoin_mesure_en_attente(s->temoin, i);
            ge_l2_tracked_add(&st.l2_tracked, o);
            noter_signaux(&st, o);
        }
        site->verite_stations = malloc((core->n_stations + 1) * sizeof *site->verite_stations);
        if (!site->verite_stations) return GC_ERR_NOMEM;
        memcpy(site->verite_stations, core->stations, core->n_stations * sizeof *core->stations);
        site->verite_stations[core->n_stations] = st;
        if ((rc = ge_net_core_new(&site->verite, &core->cfg, site->verite_stations, core->n_stations + 1)) != GC_OK)
            return rc;
        site->has_verite = true;
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : station témoin ");
        ge_ds_cat(&d, s->nom);
        ge_ds_cat(&d, " : cœur de vérité créé pour la mesure sans filtre\n");
        rs_dire(&d);
        ge_ds_free(&d);
    }
    size_t n = e->n_noms;
    const ge_epoch_obs **bases = calloc(n + 2, sizeof *bases);
    if (!bases) return GC_ERR_NOMEM;
    for (size_t b = 0; b < n; b++) bases[b] = lot->has[b] ? &lot->obs[b] : nullptr;
    bases[n] = gv_temoin_mesure_a(s->temoin, t);
    ge_net_epoch ep_v = {0};
    rc = ge_net_core_process(&site->verite, t, bases, n + 1, &e->nav, &ep_v);
    free(bases);
    if (rc != GC_OK) return rc;
    double est, nord;
    gv_plan_projeter(&res->plan, s->arp, &est, &nord);
    gv_resultat champ = {0};
    gv_vue_humide *vues = nullptr;
    size_t nv = 0;
    gv_mesure_site *mes = nullptr;
    gv_visee_humide *corr = nullptr;
    if ((rc = gv_interpoler(core, ep, est, nord, res->coords, res->n, GV_LINEAIRE, &champ)) != GC_OK) goto fin;
    if (!champ.interieur) goto fin;
    bool has_brut;
    double brut4[4];
    size_t npos;
    rc = gv_erreur_position(core, &site->verite, &ep_v, &e->nav, &champ, s->arp, core->n_stations, t, &vues, &nv,
                            &has_brut, brut4, &npos);
    if (rc != GC_OK || !has_brut) goto fin;
    mes = malloc((nv + 1) * sizeof *mes);
    corr = malloc((nv + 1) * sizeof *corr);
    if (!mes || !corr) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t i = 0; i < nv; i++) {
        char lettre[8];
        (void)gc_sat_format(vues[i].sat, lettre, sizeof lettre);
        mes[i] = (gv_mesure_site){(unsigned char)lettre[0], vues[i].az_deg, vues[i].el_deg, vues[i].e_m};
        corr[i] = vues[i].visee;
        corr[i].e = gv_biais_site_corriger(site->biais, &mes[i]);
    }
    double reste4[4];
    if (gv_decalage(corr, nv, reste4, &npos) != GC_OK) goto fin;
    int64_t k = rs_cle(t);
    rs_mesure_site m = {k, {brut4[0], brut4[1], brut4[2]}, {reste4[0], reste4[1], reste4[2]}};
    size_t w = 0;
    bool remplace = false;
    for (size_t i = 0; i < site->n_mesures; i++)
        if (site->mesures[i].k == k) site->mesures[i] = m, remplace = true;
    if (!remplace) {
        if (site->n_mesures == site->cap_mesures) {
            size_t nc = site->cap_mesures ? 2 * site->cap_mesures : 64;
            rs_mesure_site *g = realloc(site->mesures, nc * sizeof *g);
            if (!g) {
                rc = GC_ERR_NOMEM;
                goto fin;
            }
            site->mesures = g;
            site->cap_mesures = nc;
        }
        site->mesures[site->n_mesures++] = m;
    }
    for (size_t i = 0; i < site->n_mesures; i++)
        if (site->mesures[i].k > k - 600) site->mesures[w++] = site->mesures[i];
    site->n_mesures = w;
    bool has_f;
    gv_fermeture f;
    if ((rc = gv_biais_site_noter(site->biais, t, mes, nv, m.brut, m.reste, &has_f, &f)) != GC_OK) goto fin;
    if (has_f) {
        rc = annoncer(s, &f);
        gv_fermeture_free(&f);
    }
fin:
    free(mes);
    free(corr);
    free(vues);
    gv_resultat_free(&champ);
    ge_net_epoch_free(&ep_v);
    return rc;
}

int rs_surveillance_epoque(rs_etat *e, const rs_reglages *r, const ge_net_epoch *ep, const rs_lot *lot, ge_epoch t)
{
    rs_surveillance *s = e->surveillance;
    if (!s) return GC_OK;
    int rc = GC_OK;
    if (s->has_arp) {
        ge_geodetic g = ge_geodetic_from_ecef(s->arp);
        double lat = gc_to_degrees(g.lat), lon = gc_to_degrees(g.lon);
        uint16_t id = gv_identifiant_tuile(lat, lon);
        const ge_epoch_obs **refs = calloc(e->n_noms + 1, sizeof *refs);
        if (!refs) return GC_ERR_NOMEM;
        gv_demande dm;
        (void)demande_en(e, ep, lot, refs, lat, lon, g.h, id, &dm);
        gv_decision d;
        rc = gv_servir(&e->reseau->core, ep, &dm, &s->enc, &d);
        free(refs);
        if (rc == GC_OK) {
            if (d.sert) {
                rc = rs_ajouter_materiel(e, r, &d.synthese, id);
                if (rc == GC_OK)
                    rc = gv_temoin_virtuelle(s->temoin, t, d.synthese.rtcm, d.synthese.rtcm_len, d.synthese.has_triangle,
                                             d.synthese.triangle);
                if (rc != GC_ERR_NOMEM) gv_decision_free(&d);
            } else {
                gv_decision_free(&d);
            }
        } else if (rc == GC_NONE) {
            rc = GC_OK;
        }
        if (rc != GC_OK) return rc;
    }
    if ((rc = mesurer_site(e, r, ep, lot, t)) != GC_OK) return rc;
    gv_constat *cs = nullptr;
    size_t *zones = nullptr, nc = 0;
    if ((rc = gv_temoin_calculer(s->temoin, &e->nav, r->atx, &cs, &zones, &nc)) != GC_OK) return rc;
    ge_ds d = {0};
    for (size_t i = 0; i < nc && rc == GC_OK; i++) {
        const gv_constat *c = &cs[i];
        bool has_zone = zones[i] != SIZE_MAX;
        size_t z = zones[i];
        if (c->fixe) {
            s->has_ecart_fixe = true;
            s->ecart_fixe_m = hypot(gv_constat_plan_m(c), c->haut_m);
        }
        const rs_mesure_site *sf = s->site ? site_mesure(s->site, rs_cle(c->t)) : nullptr;
        bool calage = false;
        if (s->site) {
            gv_etat_site es = gv_biais_site_etat(s->site->biais);
            calage = gv_etat_site_connu(&es);
        }
        bool has_ev = false;
        gv_evenement_temoin ev = {0};
        if (has_zone) {
            if (calage) rc = gv_garde_noter_sans_filtre(s->garde, z, c, sf ? sf->reste : nullptr, &has_ev, &ev);
            else rc = gv_garde_noter(s->garde, z, c, &has_ev, &ev);
            if (rc != GC_OK) break;
        }
        if (has_zone && gv_garde_prendre_relance(s->garde, z)) {
            gv_temoin_relancer(s->temoin);
            s->relances++;
            ge_ds_cat(&d, "reseau : station témoin ");
            ge_ds_cat(&d, s->nom);
            ge_ds_cat(&d, " : filtre remis à zéro à ");
            gv_ds_i(&d, gv_rep_sod(c->t));
            ge_ds_cat(&d, " s du jour\n");
            rs_dire(&d);
        }
        if (s->journal) {
            gv_ds_i(&d, gv_rep_sod(c->t));
            ge_ds_ch(&d, ',');
            if (has_zone) nom_zone(e, z, &d);
            ge_ds_ch(&d, ',');
            ge_ds_ch(&d, c->fixe ? '1' : '0');
            ge_ds_ch(&d, ',');
            gv_ds_f(&d, c->est_m * 1000.0, 1);
            ge_ds_ch(&d, ',');
            gv_ds_f(&d, c->nord_m * 1000.0, 1);
            ge_ds_ch(&d, ',');
            gv_ds_f(&d, c->haut_m * 1000.0, 1);
            ge_ds_ch(&d, ',');
            ge_ds_ch(&d, gv_constat_fausse(c, gv_garde_reglages(s->garde)) ? '1' : '0');
            ge_ds_ch(&d, ',');
            ge_ds_ch(&d, has_zone && gv_garde_retiree(s->garde, z) ? '1' : '0');
            ge_ds_ch(&d, ',');
            if (sf) gv_ds_f(&d, sf->brut[2] * 1000.0, 1);
            ge_ds_ch(&d, ',');
            if (sf) gv_ds_f(&d, sf->reste[2] * 1000.0, 1);
            ge_ds_ch(&d, '\n');
            ecrire_ligne(s->journal, &d);
            ds_vider(&d);
        }
        if (!has_ev) continue;
        const char *quoi;
        ge_ds raison = {0};
        if (ev.kind == GV_RETRAIT) {
            s->retraits++;
            ge_ds_sv(&raison, sv_s(&ev.raison));
            if (s->site) {
                gv_etat_site es = gv_biais_site_etat(s->site->biais);
                ge_string t2 = {0};
                if ((rc = gv_etat_site_texte(&es, &t2)) == GC_OK) {
                    ge_ds_cat(&raison, " ; ");
                    ge_ds_sv(&raison, sv_s(&t2));
                }
                ge_string_free(&t2);
            }
            quoi = "retrait";
        } else {
            s->retours++;
            ge_ds_cat(&raison, "le témoin fixe de nouveau juste");
            quoi = "retour";
        }
        ge_ds zn = {0};
        nom_zone(e, ev.zone, &zn);
        ge_ds_cat(&d, "reseau : ALERTE station témoin ");
        ge_ds_cat(&d, s->nom);
        ge_ds_cat(&d, " : ");
        ge_ds_cat(&d, quoi);
        ge_ds_cat(&d, " de la zone ");
        ge_ds_catn(&d, zn.s ? zn.s : "", zn.len);
        ge_ds_cat(&d, " à ");
        gv_ds_i(&d, gv_rep_sod(ev.t));
        ge_ds_cat(&d, " s du jour : ");
        ge_ds_catn(&d, raison.s ? raison.s : "", raison.len);
        ge_ds_ch(&d, '\n');
        rs_dire(&d);
        if (s->alertes) {
            gv_ds_i(&d, gv_rep_sod(ev.t));
            ge_ds_ch(&d, ',');
            ge_ds_cat(&d, quoi);
            ge_ds_ch(&d, ',');
            ge_ds_cat(&d, s->nom);
            ge_ds_ch(&d, ',');
            ge_ds_catn(&d, zn.s ? zn.s : "", zn.len);
            ge_ds_cat(&d, ",\"");
            alerte_texte(&d, ge_sv_of(raison.s ? raison.s : "", raison.len));
            ge_ds_cat(&d, "\"\n");
            ecrire_ligne(s->alertes, &d);
            ds_vider(&d);
        }
        ge_ds_free(&zn);
        ge_ds_free(&raison);
        gv_evenement_temoin_free(&ev);
    }
    if (rc == GC_OK && d.oom) rc = GC_ERR_NOMEM;
    ge_ds_free(&d);
    free(cs);
    free(zones);
    return rc;
}

/* ---- Surveillance des bases ----------------------------------------------------------------- */
static void nom_base(const rs_etat *e, size_t i, ge_ds *d)
{
    if (i < e->n_noms) ge_ds_sv(d, sv_s(&e->noms[i]));
    else ge_ds_ch(d, '?');
}

static void saut_mm(ge_ds *d, const double s[3])
{
    gv_ds_plus(d, s[0] * 1000.0, 0);
    ge_ds_cat(d, " mm est, ");
    gv_ds_plus(d, s[1] * 1000.0, 0);
    ge_ds_cat(d, " mm nord, ");
    gv_ds_plus(d, s[2] * 1000.0, 0);
    ge_ds_cat(d, " mm en hauteur");
}

int rs_surveiller_bases(rs_etat *e, const ge_net_epoch *ep, ge_epoch t)
{
    rs_reseau *r = e->reseau;
    if (!r || !r->bases) return GC_OK;
    ge_evenement_base *ev = nullptr;
    size_t n = 0;
    int rc = ge_surveillance_bases_noter(r->bases, &r->core, ep, &e->nav, t, &ev, &n);
    if (rc != GC_OK) return rc;
    ge_ds texte = {0}, d = {0};
    int64_t sod = gv_rep_sod(t);
    for (size_t i = 0; i < n && rc == GC_OK; i++) {
        const ge_evenement_base *x = &ev[i];
        const char *quoi = "";
        ds_vider(&texte);
        ge_ds_cat(&texte, "base ");
        nom_base(e, x->base, &texte);
        switch (x->kind) {
        case GE_EV_ECARTEE:
            e->bases_ecartees++;
            quoi = "base_ecartee";
            ge_ds_cat(&texte, " : antenne déplacée de ");
            saut_mm(&texte, x->saut_m);
            ge_ds_cat(&texte, " (vu par ses voisines) ; mise de côté, ses zones sont retirées");
            break;
        case GE_EV_REVENUE:
            quoi = "base_revenue";
            ge_ds_cat(&texte, " : revenue à sa position déclarée ; réintégrée après 30 minutes de calme");
            break;
        case GE_EV_REINTEGREE:
            quoi = "base_reintegree";
            ge_ds_cat(&texte, " : réintégrée dans le service");
            break;
        case GE_EV_SUIVI_PERDU:
            quoi = "base_suivi_perdu";
            ge_ds_cat(&texte, " : mise de côté et plus suivie (liaisons défixées ou muettes) ; on ne sait plus où elle "
                              "est : elle reste de côté jusqu'à la décision de l'administrateur");
            break;
        case GE_EV_NOUVELLE_POSITION: {
            quoi = "base_position";
            const char *suite = "proposée à l'administrateur ; la base reste de côté jusqu'à son accord";
            if (e->position_auto) {
                rc = ge_net_core_move_station(&r->core, x->base, x->repere);
                if (rc == GC_NONE) rc = GC_OK;
                if (rc != GC_OK) break;
                ge_surveillance_bases_position_appliquee(r->bases, x->base, t);
                rs_surveillance *s = e->surveillance;
                if (s && s->site && s->site->has_verite) {
                    rc = ge_net_core_move_station(&s->site->verite, x->base, x->repere);
                    if (rc == GC_NONE) rc = GC_OK;
                    if (rc != GC_OK) break;
                }
                suite = "appliquée (jumeau) ; réintégrée après 30 minutes de calme";
            }
            ge_ds_cat(&texte, " : nouvelle position stable depuis une heure (");
            saut_mm(&texte, x->saut_m);
            ge_ds_cat(&texte, " ; X ");
            gv_ds_f(&texte, x->repere[0], 3);
            ge_ds_cat(&texte, " Y ");
            gv_ds_f(&texte, x->repere[1], 3);
            ge_ds_cat(&texte, " Z ");
            gv_ds_f(&texte, x->repere[2], 3);
            ge_ds_cat(&texte, "), ");
            ge_ds_cat(&texte, suite);
            break;
        }
        }
        if (rc != GC_OK) break;
        ge_ds_cat(&d, "reseau : ALERTE ");
        ge_ds_catn(&d, texte.s, texte.len);
        ge_ds_cat(&d, " (");
        gv_ds_i(&d, sod);
        ge_ds_cat(&d, " s du jour)\n");
        rs_dire(&d);
        rs_surveillance *s = e->surveillance;
        if (s && s->alertes) {
            gv_ds_i(&d, sod);
            ge_ds_ch(&d, ',');
            ge_ds_cat(&d, quoi);
            ge_ds_cat(&d, ",,,\"");
            alerte_texte(&d, ge_sv_of(texte.s, texte.len));
            ge_ds_cat(&d, "\"\n");
            ecrire_ligne(s->alertes, &d);
            ds_vider(&d);
        }
    }
    /* `noter_bases` : l'état du moteur, s'il est demandé. */
    for (size_t i = 0; rc == GC_OK && e->etat_service && i < n; i++)
        rc = gv_suivi_noter_base(e->etat_service->suivi, &ev[i], e->noms_c, e->n_noms, e->position_auto);
    if (rc == GC_OK && (texte.oom || d.oom)) rc = GC_ERR_NOMEM;
    ge_ds_free(&texte);
    ge_ds_free(&d);
    free(ev);
    return rc;
}

/* ---- Publication des bases mises de côté ---------------------------------------------------- */
static void bases_de_cote(const rs_etat *e, ge_ds *liste)
{
    const ge_surveillance_bases *b = e->reseau ? e->reseau->bases : nullptr;
    for (size_t i = 0; b && i < e->n_noms; i++)
        if (ge_surveillance_bases_ecartee(b, i)) {
            ge_ds_sv(liste, sv_s(&e->noms[i]));
            ge_ds_ch(liste, '\n');
        }
}

static int publier(rs_etat *e, bool sans_bases)
{
    rs_publication *p = e->publication;
    if (!p) return GC_OK;
    ge_ds liste = {0};
    if (!sans_bases) bases_de_cote(e, &liste);
    if (liste.oom) {
        ge_ds_free(&liste);
        return GC_ERR_NOMEM;
    }
    if (p->has_ecrit && p->ecrit.len == liste.len && (liste.len == 0 || memcmp(p->ecrit.s, liste.s, liste.len) == 0)) {
        ge_ds_free(&liste);
        return GC_OK;
    }
    ge_ds texte = {0}, prov = {0};
    ge_ds_cat(&texte, "# Bases mises de côté par le service VRS (une par ligne)\n");
    ge_ds_catn(&texte, liste.s ? liste.s : "", liste.len);
    ge_ds_cat(&prov, p->chemin);
    ge_ds_cat(&prov, ".tmp");
    if (texte.oom || prov.oom) {
        ge_ds_free(&texte);
        ge_ds_free(&prov);
        ge_ds_free(&liste);
        return GC_ERR_NOMEM;
    }
    ge_ds err = {0};
    int rc = gv_ecrire_fichier(prov.s, texte.s, texte.len, &err);
    int e2 = 0;
    if (rc == GC_OK && rename(prov.s, p->chemin) != 0) e2 = errno;
    if (rc == GC_OK && e2 == 0) {
        p->has_ecrit = true;
        gv_ds_move(&p->ecrit, &liste);
    } else if (rc == GC_OK || rc == GC_ERR_DOMAIN) {
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : liste des bases mises de côté, ");
        ge_ds_cat(&d, p->chemin);
        ge_ds_cat(&d, " : ");
        if (e2) {
            gv_ds_io(&d, e2);
        } else {
            /* gv_ecrire_fichier a écrit « chemin.tmp : erreur » : on garde l'erreur. */
            const char *sep = strstr(err.s ? err.s : "", " : ");
            ge_ds_cat(&d, sep ? sep + 3 : "");
        }
        ge_ds_ch(&d, '\n');
        rs_dire(&d);
        ge_ds_free(&d);
        rc = GC_OK;
    }
    ge_ds_free(&err);
    ge_ds_free(&texte);
    ge_ds_free(&prov);
    ge_ds_free(&liste);
    return rc;
}

/* ---- État du moteur (contrat 22) ----------------------------------------------------------- */
static void signature_importante(const rs_etat *e, ge_ds *s)
{
    if (!e->reseau) return;
    const ge_surveillance_bases *b = e->reseau->bases;
    bool premier = true;
    for (size_t i = 0; b && i < e->n_noms; i++)
        if (ge_surveillance_bases_ecartee(b, i)) {
            if (!premier) ge_ds_ch(s, ',');
            premier = false;
            ge_ds_sv(s, sv_s(&e->noms[i]));
        }
    if (e->surveillance) {
        ge_ds_ch(s, '|');
        premier = true;
        for (size_t z = 0; z < e->reseau->core.n_triangles; z++)
            if (gv_garde_retiree(e->surveillance->garde, z)) {
                if (!premier) ge_ds_ch(s, ',');
                premier = false;
                gv_ds_u(s, z);
            }
    }
    ge_ds_cat(s, "");
}

static int maillage_et_temoins(rs_etat *e, gv_suivi *suivi, gv_maillage *m, bool *has_temoin, gv_temoin_etat *te)
{
    *m = (gv_maillage){0};
    *has_temoin = false;
    int64_t t = e->has_traite ? gv_unix_de(ge_epoch_new(e->dernier_traite, 0.0)) : gv_maintenant_unix();
    int rc = GC_OK;
    if (e->reseau) {
        bool *muettes = calloc(e->n_noms + 1, sizeof *muettes);
        if (!muettes) return GC_ERR_NOMEM;
        for (size_t b = 0; b < e->n_noms; b++) muettes[b] = e->has_traite && !attendue(e, b, e->dernier_traite);
        gv_entree_reseau en = {&e->reseau->core, e->has_dernier ? &e->dernier_ep : nullptr, e->reseau->bases, muettes,
                               e->n_noms, t};
        rc = gv_suivi_maillage(suivi, &en, m);
        free(muettes);
        if (rc != GC_OK) return rc;
    }
    rs_surveillance *s = e->surveillance;
    if (s) {
        size_t n = e->reseau ? e->reseau->core.n_triangles : 0;
        bool retiree = false;
        for (size_t z = 0; z < n; z++) retiree = retiree || gv_garde_retiree(s->garde, z);
        rc = gv_suivi_temoin(suivi, s->nom, strlen(s->nom), s->has_arp ? s->arp : nullptr, retiree, s->has_ecart_fixe,
                             s->ecart_fixe_m, t, te);
        if (rc == GC_OK) *has_temoin = true;
        else gv_maillage_free(m);
    }
    return rc;
}

static void rover_vu(const rs_abonne *a, gv_rover_vu *v)
{
    double tlat, tlon;
    gv_tuile_deg(a->lat_deg, a->lon_deg, &tlat, &tlon);
    *v = (gv_rover_vu){.mode = a->exact ? GV_ROVER_VRS : GV_ROVER_VBS,
                       .has_tuile = true,
                       .tuile_id = gv_identifiant_tuile(a->lat_deg, a->lon_deg),
                       .tuile_lat = tlat,
                       .tuile_lon = tlon,
                       .regle = a->suivi.regle,
                       .servi_par = a->exact ? GV_SERVI_PERSONNELLE : GV_SERVI_TUILE,
                       .servi = a->suivi.servi,
                       .depuis = a->suivi.depuis,
                       .has_fixe_annonce = a->suivi.has_fixe_annonce,
                       .fixe_annonce = a->suivi.fixe_annonce,
                       .has_triangle = a->suivi.has_triangle,
                       .triangle = a->suivi.triangle};
    memcpy(v->session, a->suivi.session, sizeof v->session);
}

static int etat_du_service(rs_etat *e, rs_etat_service *svc, gv_etat_reseau *out)
{
    gv_maillage m;
    bool has_t;
    gv_temoin_etat te;
    int rc = maillage_et_temoins(e, svc->suivi, &m, &has_t, &te);
    if (rc != GC_OK) return rc;
    gv_reglages_etat rg = {.mode = svc->mode,
                           .has_refus_avant_renvoi_s = true,
                           .refus_avant_renvoi_s = e->refus_avant_renvoi_s,
                           .has_tuiles = true};
    gv_geometrie_grille_degres(&rg.tuiles);
    int64_t ep = e->has_traite ? gv_unix_de(ge_epoch_new(e->dernier_traite, 0.0)) : 0;
    gv_suivi_etat(svc->suivi, e->has_traite, ep, &rg, &m, out);
    gv_maillage_free(&m);
    if (e->has_traite) {
        out->has_cadence_s = true;
        out->cadence_s = (uint64_t)(e->intervalle_s > 1 ? e->intervalle_s : 1);
    }
    if (has_t && (rc = gv_etat_ajouter_temoin(out, &te)) != GC_OK) {
        gv_temoin_etat_free(&te);
        gv_etat_free(out);
        return rc;
    }
    gv_rover_vu *rv = calloc(e->n_abonnes + 1, sizeof *rv);
    if (!rv) {
        gv_etat_free(out);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < e->n_abonnes; i++) rover_vu(e->abonnes[i], &rv[i]);
    rc = gv_tuiles_des_rovers(rv, e->n_abonnes, e->reseau ? &e->reseau->core : nullptr, &out->tuiles, &out->n_tuiles);
    if (rc == GC_OK) {
        size_t ft = 0, fp = 0;
        for (size_t i = 0; i < out->n_tuiles; i++) ft += out->tuiles[i].servie;
        for (size_t i = 0; i < e->n_abonnes; i++) fp += rv[i].mode == GV_ROVER_VRS && rv[i].servi;
        gv_suivi_charge(svc->suivi, e->n_abonnes, ft, fp, &out->charge);
        rc = gv_rovers_etat(rv, e->n_abonnes, &out->rovers);
        if (rc == GC_OK) out->n_rovers = e->n_abonnes;
    }
    free(rv);
    if (rc != GC_OK) gv_etat_free(out);
    return rc;
}

int rs_publier_etat(rs_etat *e, bool forcer)
{
    rs_etat_service *svc = e->etat_service;
    if (!svc) return GC_OK;
    ge_ds sig = {0};
    signature_importante(e, &sig);
    if (sig.oom) {
        ge_ds_free(&sig);
        return GC_ERR_NOMEM;
    }
    const char *s = sig.s ? sig.s : "";
    int rc = GC_OK;
    if (forcer || gv_ecrivain_du(svc->ecrivain, s)) {
        gv_etat_reseau et;
        rc = etat_du_service(e, svc, &et);
        if (rc == GC_OK) (void)gv_ecrivain_ecrire(svc->ecrivain, &et, s);
    } else if (svc->has_vue != e->has_traite || (e->has_traite && svc->vue != e->dernier_traite)) {
        gv_maillage m;
        bool has_t;
        gv_temoin_etat te;
        rc = maillage_et_temoins(e, svc->suivi, &m, &has_t, &te);
        if (rc == GC_OK) {
            gv_maillage_free(&m);
            if (has_t) gv_temoin_etat_free(&te);
        }
    }
    svc->has_vue = e->has_traite;
    svc->vue = e->dernier_traite;
    ge_ds_free(&sig);
    return rc;
}

int rs_etat_service_lire(const gv_rep_options *o, rs_etat_service **out, ge_ds *err)
{
    *out = nullptr;
    const ge_sv *ch = gv_rep_texte(o, "etat-service"), *ca = gv_rep_texte(o, "etat-cadence-s");
    char *c1 = ch ? gv_rep_cstr(*ch) : nullptr, *c2 = ca ? gv_rep_cstr(*ca) : nullptr;
    if ((ch && !c1) || (ca && !c2)) {
        free(c1);
        free(c2);
        return GC_ERR_NOMEM;
    }
    gv_ecrivain *w = nullptr;
    ge_string e2 = {0};
    int rc = gv_ecrivain_lire(c1, c2, &w, &e2);
    free(c1);
    free(c2);
    if (rc == GC_NONE) return GC_OK;
    if (rc == GC_ERR_DOMAIN) ge_ds_sv(err, sv_s(&e2));
    ge_string_free(&e2);
    if (rc != GC_OK) return rc;
    rs_etat_service *s = calloc(1, sizeof *s);
    if (!s || gv_suivi_nouveau(&s->suivi) != GC_OK) {
        free(s);
        gv_ecrivain_free(w);
        return GC_ERR_NOMEM;
    }
    s->ecrivain = w;
    bool v = gv_rep_texte(o, "ecoute") != nullptr, t = gv_rep_texte(o, "ecoute-tuile") != nullptr;
    s->mode = v && t ? GV_MODE_VRS_TUILES : (!v && t ? GV_MODE_TUILES : GV_MODE_VRS);
    ge_ds d = {0};
    ge_ds_cat(&d, "reseau : état du moteur dans ");
    ge_ds_cat(&d, gv_ecrivain_chemin(w));
    ge_ds_cat(&d, ", toutes les ");
    gv_ds_u(&d, gv_ecrivain_cadence_s(w));
    ge_ds_cat(&d, " s et à chaque changement important\n");
    rs_dire(&d);
    ge_ds_free(&d);
    *out = s;
    return GC_OK;
}

void rs_garder_dernier(rs_etat *e, ge_net_epoch *ep, rs_lot *lot)
{
    if (e->has_dernier) {
        ge_net_epoch_free(&e->dernier_ep);
        rs_lot_free(&e->dernier_lot, e->n_noms);
    }
    e->dernier_ep = *ep;
    e->dernier_lot = *lot;
    e->has_dernier = true;
    *ep = (ge_net_epoch){0};
    *lot = (rs_lot){0};
}

/* ---- Options ------------------------------------------------------------------------------ */
int rs_reglages_bases(const gv_rep_options *o, ge_reglages_bases *r, ge_ds *err)
{
    ge_reglages_bases_default(r);
    double x;
    int rc = gv_rep_nombre(o, "bases-stable-s", r->stable_s, &x, err);
    if (rc != GC_OK) return rc;
    r->stable_s = fmax(x, 0.0);
    if ((rc = gv_rep_nombre(o, "bases-calme-s", r->calme_s, &x, err)) != GC_OK) return rc;
    r->calme_s = fmax(x, 0.0);
    return GC_OK;
}

int rs_surveillance_seule(const gv_rep_options *o, rs_etat *e, ge_ds *err)
{
    gv_rep_liste l = {0}, s = {0};
    int rc = gv_rep_liste_lire(o, "liaisons-surveillance", &l);
    if (rc == GC_OK) {
        e->liaisons_surveillance = calloc(l.n + 1, sizeof *e->liaisons_surveillance);
        if (!e->liaisons_surveillance) rc = GC_ERR_NOMEM;
    }
    for (size_t i = 0; rc == GC_OK && i < l.n; i++) {
        ge_sv p = l.v[i];
        const char *t = memchr(p.p, '-', p.n);
        ge_sv a = t ? ge_sv_of(p.p, (size_t)(t - p.p)) : p, b = t ? ge_sv_of(t + 1, p.n - a.n - 1) : ge_sv_of("", 0);
        if (!t || a.n == 0 || b.n == 0 || ge_sv_eq_sv(a, b)) {
            ge_ds_cat(err, "--liaisons-surveillance : BASE-BASE attendu, lu « ");
            ge_ds_sv(err, p);
            ge_ds_cat(err, " »");
            rc = GC_ERR_DOMAIN;
            break;
        }
        char *ca = gv_rep_cstr(a), *cb = gv_rep_cstr(b);
        if (!ca || !cb) {
            free(ca);
            free(cb);
            rc = GC_ERR_NOMEM;
            break;
        }
        e->liaisons_surveillance[e->n_liaisons_surveillance++] = (ge_name_pair){{ca, a.n}, {cb, b.n}};
    }
    if (rc == GC_OK) rc = gv_rep_liste_lire(o, "stations-surveillance", &s);
    if (rc == GC_OK) {
        e->stations_surveillance = calloc(s.n + 1, sizeof *e->stations_surveillance);
        if (!e->stations_surveillance) rc = GC_ERR_NOMEM;
    }
    for (size_t i = 0; rc == GC_OK && i < s.n; i++) {
        char *c = gv_rep_cstr(s.v[i]);
        if (!c) {
            rc = GC_ERR_NOMEM;
            break;
        }
        e->stations_surveillance[e->n_stations_surveillance++] = (ge_name){c, s.v[i].n};
    }
    gv_rep_liste_free(&l);
    gv_rep_liste_free(&s);
    return rc;
}

/* `journal_en_ajout(chemin, entete)`. */
static int journal_en_ajout(ge_sv chemin, const char *entete, FILE **f, ge_ds *err)
{
    char *c = gv_rep_cstr(chemin);
    if (!c) return GC_ERR_NOMEM;
    bool neuf = !gv_est_fichier(c);
    *f = fopen(c, "ae");
    int rc = GC_OK;
    if (!*f || (neuf && (fprintf(*f, "%s\n", entete) < 0 || fflush(*f) != 0))) {
        ge_ds_sv(err, chemin);
        ge_ds_cat(err, " : ");
        gv_ds_io(err, errno);
        rc = GC_ERR_DOMAIN;
    }
    free(c);
    return rc;
}

int rs_surveillance_nouvelle(const gv_rep_options *o, ge_sv nom, rs_surveillance **out, ge_ds *err)
{
    *out = nullptr;
    rs_surveillance *s = calloc(1, sizeof *s);
    if (!s) return GC_ERR_NOMEM;
    ge_msm7_encoder_init(&s->enc);
    gv_reglages_temoin rt;
    gv_reglages_temoin_default(&rt);
    static const char *const CLES[] = {"temoin-retour-s", "temoin-biais-plan-m", "temoin-biais-haut-m",
                                       "temoin-relance-s"};
    double *vals[] = {&rt.retour_s, &rt.biais_plan_m, &rt.biais_haut_m, &rt.relance_s};
    int rc = GC_OK;
    for (int i = 0; i < 4 && rc == GC_OK; i++) {
        if (!gv_rep_texte(o, CLES[i])) continue;
        double x;
        rc = gv_rep_nombre(o, CLES[i], *vals[i], &x, err);
        if (rc == GC_OK) *vals[i] = fmax(x, 0.0);
    }
    const ge_sv *jt = gv_rep_texte(o, "journal-temoin"), *al = gv_rep_texte(o, "alertes"),
                *bs = gv_rep_texte(o, "temoin-biais-site");
    if (rc == GC_OK && jt)
        rc = journal_en_ajout(*jt, "sod,zone,fixe,est_mm,nord_mm,haut_mm,fausse,retiree,sf_haut_mm,sf_corrige_haut_mm",
                              &s->journal, err);
    if (rc == GC_OK && al) rc = journal_en_ajout(*al, "sod,evenement,temoin,zone,raison", &s->alertes, err);
    if (rc == GC_OK && bs) {
        s->site = calloc(1, sizeof *s->site);
        if (!s->site) rc = GC_ERR_NOMEM;
        char *c = rc == GC_OK ? gv_rep_cstr(*bs) : nullptr;
        if (rc == GC_OK && !c) rc = GC_ERR_NOMEM;
        gv_jour_site *hist = nullptr;
        size_t nh = 0;
        if (rc == GC_OK) {
            s->site->chemin = c;
            int fd = open(c, O_RDONLY | O_CLOEXEC);
            if (fd < 0 && errno != ENOENT) {
                ge_ds_sv(err, *bs);
                ge_ds_cat(err, " : ");
                gv_ds_io(err, errno);
                rc = GC_ERR_DOMAIN;
            } else if (fd >= 0) {
                ge_ds t = {0};
                char b[4096];
                ssize_t k;
                int er = 0;
                while ((k = read(fd, b, sizeof b)) != 0) {
                    if (k < 0 && errno == EINTR) continue;
                    if (k < 0) {
                        er = errno;
                        break;
                    }
                    ge_ds_catn(&t, b, (size_t)k);
                }
                close(fd);
                if (er) {
                    ge_ds_sv(err, *bs);
                    ge_ds_cat(err, " : ");
                    gv_ds_io(err, er);
                    rc = GC_ERR_DOMAIN;
                } else if (t.oom) {
                    rc = GC_ERR_NOMEM;
                } else if (!ge_utf8_valid(t.s ? t.s : "", t.len)) {
                    ge_ds_sv(err, *bs);
                    ge_ds_cat(err, " : stream did not contain valid UTF-8");
                    rc = GC_ERR_DOMAIN;
                } else {
                    rc = gv_lire_historique(t.s ? t.s : "", t.len, &hist, &nh);
                }
                ge_ds_free(&t);
            }
        }
        gv_reglages_site rs;
        gv_reglages_site_default(&rs);
        if (rc == GC_OK) rc = gv_biais_site_new(&rs, hist, nh, &s->site->biais);
        gv_jours_free(hist, nh);
        if (rc == GC_OK) {
            gv_etat_site es = gv_biais_site_etat(s->site->biais);
            ge_string tx = {0};
            size_t n2;
            (void)gv_biais_site_historique(s->site->biais, &n2);
            rc = gv_etat_site_texte(&es, &tx);
            if (rc == GC_OK) {
                ge_ds d = {0};
                ge_ds_cat(&d, "reseau : station témoin ");
                ge_ds_sv(&d, nom);
                ge_ds_cat(&d, " : ");
                ge_ds_sv(&d, sv_s(&tx));
                ge_ds_cat(&d, " (");
                gv_ds_u(&d, n2);
                ge_ds_cat(&d, " jour(s) dans ");
                ge_ds_sv(&d, *bs);
                ge_ds_cat(&d, ")\n");
                rs_dire(&d);
                ge_ds_free(&d);
            }
            ge_string_free(&tx);
        }
    }
    if (rc == GC_OK) {
        s->nom = gv_rep_cstr(nom);
        if (!s->nom) rc = GC_ERR_NOMEM;
    }
    if (rc == GC_OK) rc = gv_temoin_new(nom.p, nom.n, &s->temoin);
    if (rc == GC_OK) rc = gv_garde_new(&rt, &s->garde);
    if (rc != GC_OK) {
        rs_surveillance_free(s);
        return rc;
    }
    *out = s;
    return GC_OK;
}

/* ---- Rovers --------------------------------------------------------------------------------- */
typedef enum { SUITE_SERVIR, SUITE_RETIREE, SUITE_REFUSEE, SUITE_ATTENDRE } suite_t;

static bool deplace(double la, double lo, double aa, double lb, double lob, double ab)
{
    const double m_par_degre = 111320.0;
    double nord = (lb - la) * m_par_degre;
    double est = (lob - lo) * m_par_degre * cos(gc_to_radians(la));
    double haut = ab - aa;
    return sqrt(nord * nord + est * est + haut * haut) > DEPLACEMENT_MIN_M;
}

/* `lire_gga` : faux si la connexion est fermée. */
static bool lire_gga(rs_abonne *a)
{
    char tmp[1024];
    for (;;) {
        ssize_t k = recv(a->fd, tmp, sizeof tmp, MSG_DONTWAIT);
        if (k == 0) return false;
        if (k < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return false;
        }
        ge_ds_catn(&a->tampon, tmp, (size_t)k);
    }
    for (;;) {
        const char *nl = a->tampon.len ? memchr(a->tampon.s, '\n', a->tampon.len) : nullptr;
        if (!nl) break;
        size_t l = (size_t)(nl - a->tampon.s) + 1;
        char *lossy = malloc(3 * l + 1);
        size_t ln = 0;
        if (lossy && gc_utf8_lossy((const uint8_t *)a->tampon.s, l, lossy, 3 * l + 1, &ln) == GC_OK) {
            ge_sv t = ge_sv_trim(ge_sv_of(lossy, ln));
            gc_gga g;
            if (gc_parse_gga(t.p, t.n, &g) == GC_OK) {
                a->suivi.has_fixe_annonce = true;
                a->suivi.fixe_annonce = g.quality == 4;
                double alt = g.has_alt ? g.alt_m : a->alt_m;
                if (!a->exact || deplace(a->lat_deg, a->lon_deg, a->alt_m, g.lat, g.lon, alt)) {
                    a->lat_deg = g.lat;
                    a->lon_deg = g.lon;
                    a->alt_m = alt;
                }
            }
        }
        free(lossy);
        memmove(a->tampon.s, a->tampon.s + l, a->tampon.len - l);
        a->tampon.len -= l;
        a->tampon.s[a->tampon.len] = 0;
    }
    if (a->tampon.len > 4096) ds_vider(&a->tampon);
    return true;
}

/* `refus_simple(ntrip1, regle, raison)`. */
static int refus_simple(bool ntrip1, const char *regle, const char *raison, gv_reponse *r)
{
    *r = (gv_reponse){.statut = 404, .ntrip1 = ntrip1, .regle = regle};
    ge_ds d = {0};
    ge_ds_cat(&d, raison);
    return gv_ds_give(&d, &r->raison);
}

static int ecrire_reponse(int fd, const gv_reponse *r, bool *ok)
{
    ge_string o = {0};
    int rc = gv_reponse_octets(r, &o);
    if (rc != GC_OK) return rc;
    *ok = gv_rep_ecrire_tout(fd, (const uint8_t *)o.s, o.len) == 0;
    ge_string_free(&o);
    return GC_OK;
}

static void dire2(const char *a, const char *b)
{
    ge_ds d = {0};
    ge_ds_cat(&d, a);
    ge_ds_cat(&d, b);
    ge_ds_ch(&d, '\n');
    rs_dire(&d);
    ge_ds_free(&d);
}

/* `accueillir_abonne` : prend `a` (le garde ou le libère). */
static int accueillir_abonne(rs_etat *e, const rs_reglages *r, rs_abonne *a)
{
    bool ok;
    int rc = GC_OK;
    gv_reponse rep;
    if (!e->reseau || !e->has_dernier) {
        if ((rc = refus_simple(a->ntrip1, "VIDE", "pas de reseau", &rep)) == GC_OK) rc = ecrire_reponse(a->fd, &rep, &ok);
        gv_reponse_free(&rep);
        dire2("reseau : rover refusé, règle VIDE", "");
        abonne_free(a);
        return rc;
    }
    gv_decision d;
    int rd = decider(e, r, &e->dernier_ep, &e->dernier_lot, a, &d);
    if (rd != GC_OK && rd != GC_NONE) {
        abonne_free(a);
        return rd;
    }
    double tlat, tlon;
    gv_tuile_deg(a->lat_deg, a->lon_deg, &tlat, &tlon);
    if ((rc = refus_simple(a->ntrip1, "VIDE", "demande illisible", &rep)) != GC_OK) {
        if (rd == GC_OK) gv_decision_free(&d);
        abonne_free(a);
        return rc;
    }
    rep.station_id = gv_identifiant_tuile(a->lat_deg, a->lon_deg);
    rep.tuile_lat_deg = tlat;
    rep.tuile_lon_deg = tlon;
    const char *raison = nullptr, *regle = nullptr;
    bool garde = false;
    if (rd == GC_OK && d.sert && rs_retiree(e, d.synthese.has_triangle, d.synthese.triangle)) {
        regle = "TEMOIN";
        raison = "zone retiree par la station temoin";
    } else if (rd == GC_OK && d.sert && rs_zone_ecartee(e, d.synthese.has_triangle, d.synthese.triangle)) {
        regle = "BASE";
        raison = "zone retiree : une de ses bases est mise de cote";
    }
    if (rd == GC_OK && d.sert && regle) {
        rep.regle = regle;
        ge_string_free(&rep.raison);
        ge_ds x = {0};
        ge_ds_cat(&x, raison);
        rc = gv_ds_give(&x, &rep.raison);
        if (rc == GC_OK) rc = gv_decision_qualite(&d, &rep.qualite);
        rep.has_qualite = rc == GC_OK;
        if (rc == GC_OK) rc = ecrire_reponse(a->fd, &rep, &ok);
        dire2("reseau : rover refusé, règle ", regle);
    } else if (rd == GC_OK && d.sert) {
        rep.statut = 200;
        rep.regle = "VRS";
        ge_string_free(&rep.raison);
        ge_ds x = {0};
        ge_ds_cat(&x, "station virtuelle");
        rc = gv_ds_give(&x, &rep.raison);
        if (rc == GC_OK) rc = gv_decision_qualite(&d, &rep.qualite);
        rep.has_qualite = rc == GC_OK;
        bool has_tri = d.synthese.has_triangle;
        size_t tri = d.synthese.triangle;
        rep.rtcm = d.synthese.rtcm;
        rep.rtcm_len = d.synthese.rtcm_len;
        d.synthese.rtcm = nullptr;
        d.synthese.rtcm_len = 0;
        if (rc == GC_OK) rc = ecrire_reponse(a->fd, &rep, &ok);
        if (rc == GC_OK && ok && evutil_make_socket_nonblocking(a->fd) == 0) {
            a->servies = 1;
            a->has_derniere_valide = e->has_traite;
            a->derniere_valide = e->dernier_traite;
            const char **prises = calloc(e->n_abonnes + 1, sizeof *prises);
            if (!prises) {
                rc = GC_ERR_NOMEM;
            } else {
                for (size_t i = 0; i < e->n_abonnes; i++) prises[i] = e->abonnes[i]->suivi.session;
                a->suivi = (rs_suivi_rover){.depuis = e->has_traite ? gv_unix_de(ge_epoch_new(e->dernier_traite, 0.0))
                                                                    : gv_maintenant_unix(),
                                            .regle = GV_REGLE_OK,
                                            .servi = true,
                                            .has_triangle = has_tri,
                                            .triangle = tri};
                gv_session_nouvelle(prises, e->n_abonnes, a->suivi.session);
                free(prises);
                ge_ds m = {0};
                ge_ds_cat(&m, "reseau : rover servi à ");
                gv_ds_f(&m, a->lat_deg, 5);
                ge_ds_ch(&m, ' ');
                gv_ds_f(&m, a->lon_deg, 5);
                ge_ds_cat(&m, a->exact ? " (position)\n" : " (tuile)\n");
                rs_dire(&m);
                ge_ds_free(&m);
                if (e->n_abonnes == e->cap_abonnes) {
                    size_t nc = e->cap_abonnes ? 2 * e->cap_abonnes : 8;
                    rs_abonne **g = realloc(e->abonnes, nc * sizeof *g);
                    if (!g) rc = GC_ERR_NOMEM;
                    else e->abonnes = g, e->cap_abonnes = nc;
                }
                if (rc == GC_OK) {
                    e->abonnes[e->n_abonnes++] = a;
                    garde = true;
                }
            }
        }
    } else if (rd == GC_OK) {
        rep.regle = rs_regle(d.motif);
        ge_string_free(&rep.raison);
        ge_ds x = {0};
        if (d.qualite.raison.len) ge_ds_sv(&x, sv_s(&d.qualite.raison));
        else ge_ds_cat(&x, rep.regle);
        rc = gv_ds_give(&x, &rep.raison);
        if (rc == GC_OK) rc = gv_decision_qualite(&d, &rep.qualite);
        rep.has_qualite = rc == GC_OK;
        if (rc == GC_OK) rc = ecrire_reponse(a->fd, &rep, &ok);
        dire2("reseau : rover refusé, règle ", rep.regle);
    } else {
        rc = ecrire_reponse(a->fd, &rep, &ok);
    }
    if (rd == GC_OK) gv_decision_free(&d);
    gv_reponse_free(&rep);
    if (!garde) abonne_free(a);
    return rc;
}

/* ---- Une époque -------------------------------------------------------------------------- */
static int traiter(rs_etat *e, const rs_reglages *r, rs_lot *lot, rs_carnet *journal)
{
    rs_reseau *res = e->reseau;
    double attente_ms = (gv_monotone() - lot->premier) * 1000.0;
    double depart = gv_monotone();
    ge_epoch t = ge_epoch_new(lot->k, 0.0);
    size_t presentes = 0;
    const ge_epoch_obs **refs = calloc(e->n_noms + 1, sizeof *refs);
    if (!refs) return GC_ERR_NOMEM;
    for (size_t b = 0; b < e->n_noms; b++) {
        refs[b] = lot->has[b] ? &lot->obs[b] : nullptr;
        presentes += lot->has[b];
    }
    ge_net_epoch ep = {0};
    int rc = ge_net_core_process(&res->core, t, refs, e->n_noms, &e->nav, &ep);
    free(refs);
    if (rc != GC_OK) return rc;
    if ((rc = rs_surveiller_bases(e, &ep, t)) != GC_OK) goto fin;
    if ((rc = publier(e, false)) != GC_OK) goto fin;
    double calcul_ms = (gv_monotone() - depart) * 1000.0;
    e->has_traite = true;
    e->dernier_traite = lot->k;
    size_t fermes = 0;
    for (size_t i = 0; i < ep.n_links; i++)
        for (size_t s = 0; s < ep.links[i].n_corr; s++) fermes += ep.links[i].sats[s].closed;
    if ((rc = rs_surveillance_epoque(e, r, &ep, lot, t)) != GC_OK) goto fin;
    uint64_t servis = 0, refuses = 0;
    size_t w = 0;
    ge_ds msg = {0};
    for (size_t i = 0; i < e->n_abonnes; i++) {
        rs_abonne *a = e->abonnes[i];
        if (!lire_gga(a)) {
            ge_ds_cat(&msg, "reseau : rover parti (");
            gv_ds_u(&msg, a->servies);
            ge_ds_cat(&msg, " époques servies, ");
            gv_ds_u(&msg, a->refusees);
            ge_ds_cat(&msg, " refusées)\n");
            rs_dire(&msg);
            abonne_free(a);
            continue;
        }
        gv_decision d;
        int rd = rc == GC_OK ? decider(e, r, &ep, lot, a, &d) : GC_NONE;
        if (rd != GC_OK && rd != GC_NONE) {
            rc = rd;
            rd = GC_NONE;
        }
        suite_t suite = SUITE_ATTENDRE;
        const char *regle = nullptr;
        bool has_tri = false;
        size_t tri = 0;
        if (rd == GC_OK && d.sert) {
            has_tri = d.synthese.has_triangle;
            tri = d.synthese.triangle;
            suite = rs_retiree(e, has_tri, tri) || rs_zone_ecartee(e, has_tri, tri) ? SUITE_RETIREE : SUITE_SERVIR;
        } else if (rd == GC_OK) {
            has_tri = d.qualite.has_triangle;
            tri = d.qualite.triangle;
            suite = SUITE_REFUSEE;
            regle = rs_regle(d.motif);
        }
        /* `SuiviRover::noter` */
        if (rd == GC_OK && has_tri) {
            a->suivi.has_triangle = true;
            a->suivi.triangle = tri;
        }
        if (suite == SUITE_SERVIR) {
            a->suivi.regle = GV_REGLE_OK;
            a->suivi.servi = true;
        } else if (suite == SUITE_REFUSEE) {
            gv_regle g;
            a->suivi.regle = gv_regle_de_texte(regle, strlen(regle), &g) ? g : GV_REGLE_HORS;
            a->suivi.servi = false;
        } else {
            a->suivi.servi = false;
        }
        /* `renvoyer` */
        bool renvoi = false;
        if (suite == SUITE_RETIREE) {
            renvoi = true;
            ge_ds_cat(&msg, "reseau : rover renvoyé après ");
            gv_ds_u(&msg, a->servies);
            ge_ds_cat(&msg, " époque(s) servie(s), zone retirée (station témoin ou base mise de côté)\n");
        } else if (suite == SUITE_REFUSEE) {
            if (a->has_derniere_valide &&
                (double)gc_wrap_sub(lot->k, a->derniere_valide) < e->refus_avant_renvoi_s) {
            } else {
                renvoi = true;
                ge_ds_cat(&msg, "reseau : rover renvoyé après ");
                gv_ds_u(&msg, a->servies);
                ge_ds_cat(&msg, " époque(s) servie(s), ");
                if (a->has_derniere_valide) {
                    gv_ds_i(&msg, gc_wrap_sub(lot->k, a->derniere_valide));
                    ge_ds_cat(&msg, " s sans époque valide, règle ");
                } else {
                    ge_ds_cat(&msg, "aucune époque valide, règle ");
                }
                ge_ds_cat(&msg, regle);
                ge_ds_ch(&msg, '\n');
            }
        } else if (suite == SUITE_SERVIR) {
            a->has_derniere_valide = true;
            a->derniere_valide = lot->k;
        }
        if (renvoi) {
            rs_dire(&msg);
            refuses++;
            if (rd == GC_OK) gv_decision_free(&d);
            abonne_free(a);
            continue;
        }
        if (suite == SUITE_REFUSEE || suite == SUITE_ATTENDRE) {
            a->refusees++;
            refuses++;
        } else if (suite == SUITE_SERVIR) {
            if (gv_rep_ecrire_tout(a->fd, d.synthese.rtcm, d.synthese.rtcm_len) != 0) {
                ge_ds_cat(&msg, "reseau : rover parti (écriture)\n");
                rs_dire(&msg);
                gv_decision_free(&d);
                abonne_free(a);
                continue;
            }
            a->servies++;
            servis++;
        }
        if (rd == GC_OK) gv_decision_free(&d);
        e->abonnes[w++] = a;
    }
    e->n_abonnes = w;
    ge_ds_free(&msg);
    if (rc != GC_OK) goto fin;
    const char *sm = "-";
    size_t sn = 0, sf = 0;
    if (r->has_sonde) {
        gv_decision d;
        int rd = rs_juger_point(e, &ep, lot, r->sonde[0], r->sonde[1], r->sonde[2], 1, &d);
        if (rd == GC_OK) {
            gv_qualite q;
            if ((rc = gv_decision_qualite(&d, &q)) == GC_OK) {
                if (d.sert && rs_retiree(e, q.has_triangle, q.triangle)) sm = "TEMOIN";
                else if (d.sert && rs_zone_ecartee(e, q.has_triangle, q.triangle)) sm = "BASE";
                else if (d.sert) sm = "SERT";
                else sm = rs_regle(d.motif);
                sn = q.n_sat;
                sf = q.fermes_min;
                gv_qualite_free(&q);
            }
            gv_decision_free(&d);
        } else if (rd == GC_NONE) {
            sm = "VIDE";
        } else {
            rc = rd;
        }
        if (rc != GC_OK) goto fin;
    }
    double delai_s = ge_epoch_diff(gv_horloge_maintenant(&r->horloge), t);
    if (journal) {
        ge_ds l = {0};
        int64_t sod = gv_rep_sod(t);
        gv_ds_i(&l, sod);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, presentes);
        ge_ds_ch(&l, ',');
        gv_ds_f(&l, attente_ms, 0);
        ge_ds_ch(&l, ',');
        gv_ds_f(&l, calcul_ms, 1);
        ge_ds_ch(&l, ',');
        gv_ds_f(&l, delai_s, 3);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, ep.n_links);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, fermes);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, ep.n_failures);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, e->n_abonnes);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, servis);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, refuses);
        ge_ds_ch(&l, ',');
        ge_ds_cat(&l, sm);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, sn);
        ge_ds_ch(&l, ',');
        gv_ds_u(&l, sf);
        if (l.oom) {
            ge_ds_free(&l);
            rc = GC_ERR_NOMEM;
            goto fin;
        }
        /* `Carnet::noter` */
        rs_deja *orig = nullptr;
        if (journal->has_derniere && sod <= journal->derniere_ancienne) {
            for (size_t i = 0; i < journal->n_deja && !orig; i++)
                if (journal->deja[i].s == sod && !journal->deja[i].pris) orig = &journal->deja[i];
            if (orig) {
                orig->pris = true;
                journal->rejouees++;
                static const size_t LIBRES[] = {2, 3, 4, 8, 9, 10};
                if (gv_memes_colonnes(sv_s(&orig->ligne), ge_sv_of(l.s, l.len), LIBRES, 6)) {
                    journal->identiques++;
                } else {
                    journal->differentes++;
                    if (journal->differentes <= 20) {
                        ge_ds m = {0};
                        ge_ds_cat(&m, "reseau : rattrapage : ");
                        gv_ds_i(&m, sod);
                        ge_ds_cat(&m, " s : ligne différente de l'origine\n");
                        rs_dire(&m);
                        ge_ds_free(&m);
                    }
                }
            }
            if (journal->derniere_ancienne == sod)
                gv_reprise_rattrape(journal->reprise, journal->rejouees, journal->identiques, journal->differentes);
        } else {
            ge_ds_ch(&l, '\n');
            ecrire_ligne(journal->f, &l);
            gv_reprise_point(journal->reprise, t, journal->f);
        }
        ge_ds_free(&l);
    }
    rs_garder_dernier(e, &ep, lot);
    rc = rs_publier_etat(e, false);
fin:
    ge_net_epoch_free(&ep);
    return rc;
}

static int avancer(rs_etat *e, const rs_reglages *r, rs_carnet *journal)
{
    int rc;
    if (!e->reseau && (rc = rs_naitre(e, r, false)) != GC_OK) return rc;
    if (!e->reseau) return GC_OK;
    while (e->n_lots > 0) {
        if (!mur(e, r, &e->lots[0], false)) return GC_OK;
        rs_lot lot;
        (void)rs_premier_lot(e, &lot);
        rc = traiter(e, r, &lot, journal);
        rs_lot_free(&lot, e->n_noms);
        if (rc != GC_OK) return rc;
    }
    return GC_OK;
}

/* ---- Service en continu ----------------------------------------------------------------------- */
typedef struct prog prog;

typedef struct {
    prog *p;
    size_t base;
    ge_feeder dec;
    gc_framer trames;
    gv_abo *abo;
} ecoute_base;

typedef struct entrant {
    prog *p;
    int fd;
    bool exact;
    struct event *ev;
    ge_ds buf;
    struct entrant *suiv;
} entrant;

typedef struct {
    prog *p;
    bool exact;
} ecoute_ctx;

struct prog {
    struct event_base *base;
    ecoute_ctx ctx_ecoute[2];
    rs_etat etat;
    rs_reglages reglages;
    rs_carnet *journal;
    ecoute_base *bases;
    size_t n_bases;
    struct evconnlistener *ecoutes[2];
    entrant *entrants;
    struct event *tic;
    gv_reprise *reprise;
    int rc;
};

static void apres_messages(prog *p)
{
    if (p->rc != GC_OK) return;
    int rc = avancer(&p->etat, &p->reglages, p->journal);
    if (rc == GC_OK) rc = rs_publier_etat(&p->etat, false);
    if (rc != GC_OK) {
        p->rc = rc;
        event_base_loopbreak(p->base);
    }
}

static void sur_base_connectee(void *ctx)
{
    ecoute_base *b = ctx;
    ge_feeder_reset_framing(&b->dec);
    gc_framer_free(&b->trames);
    gc_framer_init(&b->trames);
}

static void sur_base_donnees(void *ctx, const uint8_t *octets, size_t n)
{
    ecoute_base *b = ctx;
    prog *p = b->p;
    if (p->rc != GC_OK) return;
    int rc = gc_framer_push(&b->trames, octets, n);
    gc_frame f;
    while (rc == GC_OK && gc_framer_next_frame(&b->trames, &f) == GC_OK) {
        size_t off, len;
        gc_frame_payload(f.raw, f.len, &off, &len);
        uint16_t t = gc_frame_msg_type(f.raw, f.len);
        if (t == 1005 || t == 1006) {
            gc_station_position sp;
            if (gc_decode_1005(f.raw + off, len, &sp) == GC_OK) {
                double xyz[3] = {sp.x, sp.y, sp.z};
                rc = rs_recevoir_position(&p->etat, b->base, xyz);
            }
        } else if (t == 1033) {
            gc_receiver_info info;
            if (gc_decode_1033(f.raw + off, len, &info) == GC_OK) rc = rs_recevoir_materiel(&p->etat, b->base, &info);
        }
    }
    ge_epoch_obs *eps = nullptr;
    size_t ne = 0;
    if (rc == GC_OK) rc = ge_feeder_push(&b->dec, octets, n, gv_horloge_maintenant(&p->reglages.horloge), &eps, &ne);
    ge_ephemeris *ephs = nullptr;
    size_t nph = 0;
    ge_feeder_take_new_ephemerides(&b->dec, &ephs, &nph);
    for (size_t i = 0; rc == GC_OK && i < nph; i++) rc = rs_recevoir_ephemeride(&p->etat, &ephs[i]);
    free(ephs);
    for (size_t i = 0; i < ne; i++) {
        if (rc == GC_OK) rc = rs_recevoir_epoque(&p->etat, b->base, &eps[i]);
        else ge_epoch_obs_free(&eps[i]);
    }
    free(eps);
    if (rc != GC_OK) {
        p->rc = rc;
        event_base_loopbreak(p->base);
        return;
    }
    apres_messages(p);
}

static void entrant_free(entrant *x)
{
    prog *p = x->p;
    for (entrant **q = &p->entrants; *q; q = &(*q)->suiv)
        if (*q == x) {
            *q = x->suiv;
            break;
        }
    if (x->ev) event_free(x->ev);
    ge_ds_free(&x->buf);
    free(x);
}

/* Fin de la lecture d'une requête : la table, un refus, ou un abonné. */
static void requete_lue(entrant *x)
{
    prog *p = x->p;
    int fd = x->fd;
    bool exact = x->exact;
    char *lossy = malloc(3 * x->buf.len + 1);
    size_t ln = 0;
    if (!lossy || gc_utf8_lossy((const uint8_t *)(x->buf.s ? x->buf.s : ""), x->buf.len, lossy, 3 * x->buf.len + 1,
                                &ln) != GC_OK) {
        free(lossy);
        close(fd);
        entrant_free(x);
        p->rc = GC_ERR_NOMEM;
        event_base_loopbreak(p->base);
        return;
    }
    gv_lecture l = gv_lire_requete(lossy, ln);
    free(lossy);
    entrant_free(x);
    /* Réponse et première époque en mode bloquant, comme le `TcpStream` du Rust. */
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    if (l.kind == GV_LECTURE_TABLE) {
        (void)gv_rep_ecrire_tout(fd, (const uint8_t *)GV_SOURCETABLE, GV_SOURCETABLE_LEN);
        close(fd);
        return;
    }
    if (l.kind == GV_LECTURE_CHEMIN) {
        gv_reponse r;
        bool ok;
        if (refus_simple(l.ntrip1, "CHEMIN", "le chemin doit etre /LAT/LON/ALT", &r) == GC_OK)
            (void)ecrire_reponse(fd, &r, &ok);
        gv_reponse_free(&r);
        close(fd);
        return;
    }
    rs_abonne *a = calloc(1, sizeof *a);
    if (!a) {
        close(fd);
        p->rc = GC_ERR_NOMEM;
        event_base_loopbreak(p->base);
        return;
    }
    *a = (rs_abonne){.fd = fd,
                     .lat_deg = l.pos.lat_deg,
                     .lon_deg = l.pos.lon_deg,
                     .alt_m = l.pos.alt_m,
                     .ntrip1 = l.pos.ntrip1,
                     .exact = exact};
    ge_msm7_encoder_init(&a->enc);
    int rc = accueillir_abonne(&p->etat, &p->reglages, a);
    if (rc != GC_OK) {
        p->rc = rc;
        event_base_loopbreak(p->base);
        return;
    }
    apres_messages(p);
}

static bool fin_entete(const ge_ds *b)
{
    for (size_t i = 0; i + 4 <= b->len; i++)
        if (memcmp(b->s + i, "\r\n\r\n", 4) == 0) return true;
    return false;
}

static void sur_entrant(evutil_socket_t fd, short quoi, void *arg)
{
    entrant *x = arg;
    if (quoi & EV_TIMEOUT) {
        requete_lue(x);
        return;
    }
    char tmp[1024];
    ssize_t k = recv(fd, tmp, sizeof tmp, 0);
    if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (k <= 0) {
        requete_lue(x);
        return;
    }
    ge_ds_catn(&x->buf, tmp, (size_t)k);
    if (fin_entete(&x->buf) || x->buf.len >= 8192) requete_lue(x);
}

static void sur_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *a, int alen, void *arg)
{
    (void)l;
    (void)a;
    (void)alen;
    entrant *x = calloc(1, sizeof *x);
    const ecoute_ctx *c = arg;
    prog *p = c->p;
    if (!x) {
        close(fd);
        return;
    }
    x->p = p;
    x->fd = fd;
    x->exact = c->exact;
    int un = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &un, sizeof un);
    evutil_make_socket_nonblocking(fd);
    x->ev = event_new(p->base, fd, EV_READ | EV_PERSIST, sur_entrant, x);
    if (!x->ev) {
        close(fd);
        free(x);
        return;
    }
    x->suiv = p->entrants;
    p->entrants = x;
    struct timeval tv = {.tv_sec = 2};
    event_add(x->ev, &tv);
}

static void sur_tic(evutil_socket_t fd, short quoi, void *arg)
{
    (void)fd;
    (void)quoi;
    prog *p = arg;
    gv_reprise_veiller(p->reprise);
    apres_messages(p);
}

/* `TcpListener::bind(adresse)`. */
static int lier(const char *adresse, int *out, ge_ds *err)
{
    const char *dp = strrchr(adresse, ':');
    int e = 0;
    if (!dp) {
        ge_ds_cat(err, adresse);
        ge_ds_cat(err, " : invalid socket address");
        return GC_ERR_DOMAIN;
    }
    char hote[256];
    size_t hn = (size_t)(dp - adresse);
    if (hn >= sizeof hote) hn = sizeof hote - 1;
    memcpy(hote, adresse, hn);
    hote[hn] = 0;
    char *h = hote;
    if (hn >= 2 && hote[0] == '[' && hote[hn - 1] == ']') {
        hote[hn - 1] = 0;
        h = hote + 1;
    }
    const char *q = dp + 1 + (dp[1] == '+');
    unsigned long pv = 0;
    bool ok = *q != 0;
    for (; *q && ok; q++) {
        ok = *q >= '0' && *q <= '9';
        pv = pv * 10 + (unsigned long)(*q - '0');
        if (pv > 65535) ok = false;
    }
    if (!ok) {
        ge_ds_cat(err, adresse);
        ge_ds_cat(err, " : invalid port value");
        return GC_ERR_DOMAIN;
    }
    char ps[8];
    snprintf(ps, sizeof ps, "%lu", pv);
    struct addrinfo ind = {.ai_socktype = SOCK_STREAM, .ai_flags = AI_PASSIVE}, *res = nullptr;
    int g = getaddrinfo(h, ps, &ind, &res);
    if (g != 0) {
        ge_ds_cat(err, adresse);
        ge_ds_cat(err, " : failed to lookup address information: ");
        ge_ds_cat(err, gai_strerror(g));
        return GC_ERR_DOMAIN;
    }
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        int s = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, a->ai_protocol);
        if (s < 0) {
            e = errno;
            continue;
        }
        int un = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &un, sizeof un);
        if (bind(s, a->ai_addr, a->ai_addrlen) == 0 && listen(s, 128) == 0) {
            freeaddrinfo(res);
            *out = s;
            return GC_OK;
        }
        e = errno;
        close(s);
    }
    freeaddrinfo(res);
    ge_ds_cat(err, adresse);
    ge_ds_cat(err, " : ");
    gv_ds_io(err, e);
    return GC_ERR_DOMAIN;
}

static void carnet_free(rs_carnet *c)
{
    if (!c) return;
    if (c->f) fclose(c->f);
    for (size_t i = 0; i < c->n_deja; i++) ge_string_free(&c->deja[i].ligne);
    free(c->deja);
    free(c);
}

static int carnet_ouvrir(const char *chemin, gv_reprise *r, rs_carnet **out, ge_ds *err)
{
    rs_carnet *c = calloc(1, sizeof *c);
    if (!c) return GC_ERR_NOMEM;
    c->reprise = r;
    ge_string *anc = nullptr;
    size_t n = 0;
    int rc = gv_reprise_journal(r, chemin, ENTETE, &c->f, &anc, &n, err);
    if (rc != GC_OK) {
        free(c);
        return rc;
    }
    c->deja = calloc(n + 1, sizeof *c->deja);
    if (!c->deja) rc = GC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) {
        ge_sv l = sv_s(&anc[i]);
        const char *v = memchr(l.p, ',', l.n);
        int64_t s;
        if (rc == GC_OK && ge_parse_int(ge_sv_of(l.p, v ? (size_t)(v - l.p) : l.n), INT64_MIN, INT64_MAX, &s)) {
            bool remplace = false;
            for (size_t k = 0; k < c->n_deja && !remplace; k++)
                if (c->deja[k].s == s) {
                    ge_string_free(&c->deja[k].ligne);
                    c->deja[k].ligne = anc[i];
                    anc[i] = (ge_string){0};
                    remplace = true;
                }
            if (!remplace) {
                c->deja[c->n_deja++] = (rs_deja){s, anc[i], false};
                anc[i] = (ge_string){0};
            }
            if (!c->has_derniere || s > c->derniere_ancienne) c->derniere_ancienne = s;
            c->has_derniere = true;
        }
        ge_string_free(&anc[i]);
    }
    free(anc);
    if (rc != GC_OK) {
        carnet_free(c);
        return rc;
    }
    *out = c;
    return GC_OK;
}

int gv_rep_reseau(const gv_rep_options *o, ge_ds *err)
{
    prog p = {0};
    gv_reprise reprise = {0};
    gv_rep_liste noms = {0}, sonde = {0};
    ge_antex atx = {0};
    bool has_atx = false;
    char *caster = nullptr;
    rs_etat_service *svc = nullptr;
    int rc = gv_reprise_rejoindre(o, &p.reglages.horloge, &reprise, err);
    if (rc != GC_OK) return rc;
    p.reprise = &reprise;
    p.base = event_base_new();
    if (!p.base) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    if ((rc = gv_rep_requis_c(o, "caster", &caster, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_liste_lire(o, "bases", &noms)) != GC_OK) goto sortie;
    if (noms.n < 3) {
        ge_ds_cat(err, "--bases : au moins trois bases");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    if ((rc = gv_rep_liste_lire(o, "sonde", &sonde)) != GC_OK) goto sortie;
    if (sonde.n) {
        bool ok = sonde.n == 3;
        for (size_t i = 0; ok && i < 3; i++) ok = ge_parse_f64(sonde.v[i], &p.reglages.sonde[i]);
        if (!ok) {
            ge_ds_cat(err, "--sonde : lat,lon,alt attendus");
            rc = GC_ERR_DOMAIN;
            goto sortie;
        }
        p.reglages.has_sonde = true;
    }
    double x;
    if ((rc = gv_rep_nombre(o, "attente-s", 2.0, &x, err)) != GC_OK) goto sortie;
    p.reglages.attente_s = fmax(x, 0.0);
    if ((rc = gv_rep_nombre(o, "amorce", 4.0, &x, err)) != GC_OK) goto sortie;
    p.reglages.amorce = (size_t)gc_f64_as_u64(fmax(x, 1.0));
    p.reglages.materiel_ancre = !gv_rep_texte_est(o, "materiel-ancre", "non");
    if (gv_rep_texte(o, "trou-max-s")) {
        if ((rc = gv_rep_nombre(o, "trou-max-s", 120.0, &x, err)) != GC_OK) goto sortie;
        p.reglages.has_trou_max = true;
        p.reglages.trou_max_s = fmax(x, 1.0);
    }
    char *ca = nullptr;
    if ((rc = gv_rep_requis_c(o, "atx", &ca, err)) != GC_OK) goto sortie;
    rc = gv_charger_atx(ca, &atx, err);
    free(ca);
    if (rc != GC_OK) goto sortie;
    has_atx = true;
    p.reglages.atx = &atx;
    const ge_sv *jv = gv_rep_texte(o, "journal");
    if (jv) {
        char *c = gv_rep_cstr(*jv);
        if (!c) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        rc = carnet_ouvrir(c, &reprise, &p.journal, err);
        free(c);
        if (rc != GC_OK) goto sortie;
    }
    const ge_sv *tv = gv_rep_texte(o, "temoin");
    bool has_temoin = tv && tv->n > 0;
    for (size_t i = 0; has_temoin && i < noms.n; i++)
        if (ge_sv_eq_sv(noms.v[i], *tv)) {
            ge_ds_cat(err, "--temoin : la base témoin ne doit pas être dans --bases");
            rc = GC_ERR_DOMAIN;
            goto sortie;
        }
    if ((rc = rs_etat_service_lire(o, &svc, err)) != GC_OK) goto sortie;
    if ((rc = rs_etat_nouveau(&p.etat, noms.v, noms.n)) != GC_OK) goto sortie;
    size_t ne = noms.n + has_temoin;
    p.bases = calloc(ne, sizeof *p.bases);
    if (!p.bases) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < ne; i++) {
        ecoute_base *b = &p.bases[i];
        b->p = &p;
        b->base = i;
        ge_feeder_new(&b->dec);
        b->dec.keep_fresh = true;
        gc_framer_init(&b->trames);
        p.n_bases++;
        gv_abo_reglages ar = {.base = p.base,
                              .mode = GV_ABO_BASE,
                              .caster = caster,
                              .horloge = &p.reglages.horloge,
                              .donnees = sur_base_donnees,
                              .connecte = sur_base_connectee,
                              .ctx = b};
        ge_sv nom = i < noms.n ? noms.v[i] : *tv;
        if ((rc = gv_abo_nouveau(&ar, nom.p, nom.n, &b->abo)) != GC_OK) goto sortie;
    }
    static const char *const CLES[2] = {"ecoute", "ecoute-tuile"};
    for (int k = 0; k < 2; k++) {
        const ge_sv *av = gv_rep_texte(o, CLES[k]);
        if (!av) continue;
        char *adr = gv_rep_cstr(*av);
        if (!adr) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        int fd;
        rc = lier(adr, &fd, err);
        if (rc == GC_OK) {
            ge_ds d = {0};
            ge_ds_cat(&d, "reseau : écoute ");
            ge_ds_cat(&d, adr);
            ge_ds_cat(&d, k == 0 ? " (position du rover)\n" : " (tuile)\n");
            rs_dire(&d);
            ge_ds_free(&d);
            p.ctx_ecoute[k] = (ecoute_ctx){&p, k == 0};
            p.ecoutes[k] = evconnlistener_new(p.base, sur_accept, &p.ctx_ecoute[k],
                                              LEV_OPT_CLOSE_ON_FREE | LEV_OPT_CLOSE_ON_EXEC, 128, fd);
            if (!p.ecoutes[k]) {
                close(fd);
                rc = GC_ERR_NOMEM;
            }
        }
        free(adr);
        if (rc != GC_OK) goto sortie;
    }
    rs_etat *e = &p.etat;
    e->bases_surveillees = !gv_rep_texte_est(o, "surveillance-bases", "non");
    if ((rc = rs_reglages_bases(o, &e->reglages_bases, err)) != GC_OK) goto sortie;
    e->position_auto = gv_rep_texte_est(o, "bases-position-auto", "oui");
    if ((rc = gv_rep_nombre(o, "refus-avant-renvoi-s", REFUS_AVANT_RENVOI_S, &x, err)) != GC_OK) goto sortie;
    if (x < 0.0) {
        ge_ds_cat(err, "--refus-avant-renvoi-s : secondes positives attendues");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    e->refus_avant_renvoi_s = x;
    if ((rc = rs_surveillance_seule(o, e, err)) != GC_OK) goto sortie;
    const ge_sv *be = gv_rep_texte(o, "bases-ecartees");
    if (be) {
        e->publication = calloc(1, sizeof *e->publication);
        if (!e->publication || !(e->publication->chemin = gv_rep_cstr(*be))) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        if ((rc = publier(e, true)) != GC_OK) goto sortie;
    }
    if (has_temoin) {
        if ((rc = rs_surveillance_nouvelle(o, *tv, &e->surveillance, err)) != GC_OK) goto sortie;
        ge_ds d = {0};
        ge_ds_cat(&d, "reseau : station témoin ");
        ge_ds_sv(&d, *tv);
        ge_ds_ch(&d, '\n');
        rs_dire(&d);
        ge_ds_free(&d);
    }
    e->etat_service = svc;
    svc = nullptr;
    p.tic = event_new(p.base, -1, EV_PERSIST, sur_tic, &p);
    if (!p.tic) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    struct timeval cinquante = {.tv_usec = 50000};
    event_add(p.tic, &cinquante);
    event_base_dispatch(p.base);
    rc = p.rc;
sortie:
    if (p.tic) event_free(p.tic);
    for (int k = 0; k < 2; k++)
        if (p.ecoutes[k]) evconnlistener_free(p.ecoutes[k]);
    while (p.entrants) {
        close(p.entrants->fd);
        entrant_free(p.entrants);
    }
    for (size_t i = 0; i < p.n_bases; i++) {
        gv_abo_free(p.bases[i].abo);
        ge_feeder_free(&p.bases[i].dec);
        gc_framer_free(&p.bases[i].trames);
    }
    free(p.bases);
    rs_etat_free(&p.etat);
    carnet_free(p.journal);
    if (svc) {
        gv_suivi_free(svc->suivi);
        gv_ecrivain_free(svc->ecrivain);
        free(svc);
    }
    if (has_atx) ge_antex_free(&atx);
    if (p.base) event_base_free(p.base);
    free(caster);
    gv_rep_liste_free(&noms);
    gv_rep_liste_free(&sonde);
    gv_reprise_free(&reprise);
    return rc;
}
