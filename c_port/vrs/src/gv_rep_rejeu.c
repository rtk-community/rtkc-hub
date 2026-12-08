/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Rejeu : les fichiers RINEX d'un jour, publiés comme des bases NTRIP au rythme de l'horloge.
 * Port de crates/gnss-vrs/src/repetition/rejeu.rs.
 *
 * Le Rust a un fil par station, qui dort jusqu'à chacune de ses époques. Ici un seul fil sert
 * toutes les stations : leurs époques sont rangées par instant d'envoi (le même que celui du
 * fil Rust) et chaque station garde son propre état (encodeur, verrouillages, connexion). Les
 * octets publiés par station sont les mêmes ; seul l'entrelacement des lignes de la sortie
 * d'erreur entre stations peut différer (il n'est pas fixé non plus entre deux exécutions du
 * Rust). Comme en Rust, chaque station « part » (première époque cherchée) avant que le mot de
 * passe de la suivante soit lu ; si un mot de passe manque, rien n'a encore été envoyé (un fil
 * Rust déjà lancé pourrait, lui, avoir envoyé une première époque avant l'arrêt). */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "gnss_vrs/gv_temoin.h"
#include "gv_repetition.h"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

static void dire(ge_ds *d)
{
    if (!d->oom) gv_sortie_erreur(d);
    d->len = 0;
    if (d->s) d->s[0] = 0;
}

/* ---- Triplets, montée, périodes -------------------------------------------------------------- */
int gv_rep_triplets(const gv_rep_options *o, const char *cle, const char *forme, gv_triplet **out, size_t *n, ge_ds *err)
{
    *out = nullptr;
    *n = 0;
    gv_rep_liste l;
    int rc = gv_rep_liste_lire(o, cle, &l);
    if (rc != GC_OK) return rc;
    *out = malloc((l.n + 1) * sizeof **out);
    if (!*out) {
        gv_rep_liste_free(&l);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < l.n; i++) {
        ge_sv c = l.v[i], p[4];
        size_t np = 0, a = 0;
        for (size_t k = 0; k <= c.n; k++) {
            if (k < c.n && c.p[k] != ':') continue;
            if (np < 4) p[np] = ge_sv_of(c.p + a, k - a);
            np++;
            a = k + 1;
        }
        double x, y;
        if (np != 3 || !ge_parse_f64(p[1], &x) || !ge_parse_f64(p[2], &y)) {
            ge_ds_cat(err, "--");
            ge_ds_cat(err, cle);
            ge_ds_cat(err, " : ");
            ge_ds_cat(err, forme);
            ge_ds_cat(err, " attendu, lu « ");
            ge_ds_sv(err, c);
            ge_ds_cat(err, " »");
            free(*out);
            *out = nullptr;
            gv_rep_liste_free(&l);
            return GC_ERR_DOMAIN;
        }
        (*out)[(*n)++] = (gv_triplet){p[0], x, y};
    }
    gv_rep_liste_free(&l);
    return GC_OK;
}

double gv_rep_montee(const gv_triplet *d, size_t n, int64_t debut, ge_sv station, int64_t seconde)
{
    double depuis = (double)gc_wrap_sub(seconde, debut);
    double h = -0.0;
    for (size_t i = 0; i < n; i++)
        if (ge_sv_eq_sv(d[i].station, station) && depuis >= d[i].a) h += d[i].b;
    return h;
}

static bool dans(const gv_triplet *p, size_t n, int64_t debut, ge_sv station, int64_t seconde)
{
    double depuis = (double)gc_wrap_sub(seconde, debut);
    for (size_t i = 0; i < n; i++)
        if (ge_sv_eq_sv(p[i].station, station) && depuis >= p[i].a && depuis < p[i].a + p[i].b) return true;
    return false;
}

/* ---- Verrous --------------------------------------------------------------------------------- */
typedef struct {
    gc_sat sat;
    gc_signal sig;
    ge_epoch debut, dernier;
} arc;
struct gv_verrous {
    arc *v;
    size_t n, cap;
};

int gv_verrous_new(gv_verrous **out)
{
    *out = calloc(1, sizeof **out);
    return *out ? GC_OK : GC_ERR_NOMEM;
}

void gv_verrous_free(gv_verrous *v)
{
    if (!v) return;
    free(v->v);
    free(v);
}

static int cmp_arc(gc_sat s, gc_signal g, const arc *a)
{
    int c = gc_sat_cmp(s, a->sat);
    return c ? c : gc_signal_cmp(g, a->sig);
}

int gv_verrous_dater(gv_verrous *v, ge_epoch_obs *e, double pas_s)
{
    for (size_t s = 0; s < e->n_sats; s++) {
        ge_sat_obs *so = &e->sats[s];
        for (size_t x = 0; x < so->n_signals; x++) {
            ge_obs_signal *sg = &so->signals[x];
            if (!sg->has_phase) continue;
            size_t lo = 0, hi = v->n;
            bool t = false;
            while (lo < hi) {
                size_t m = lo + (hi - lo) / 2;
                int c = cmp_arc(so->sat, sg->sig, &v->v[m]);
                if (c == 0) {
                    t = true;
                    lo = m;
                    break;
                }
                if (c > 0) lo = m + 1;
                else hi = m;
            }
            ge_epoch debut = e->t;
            if (t && !sg->slip && ge_epoch_diff(e->t, v->v[lo].dernier) <= fmax(pas_s, 120.0)) debut = v->v[lo].debut;
            if (!t) {
                if (v->n == v->cap) {
                    size_t nc = v->cap ? 2 * v->cap : 64;
                    arc *g = realloc(v->v, nc * sizeof *g);
                    if (!g) return GC_ERR_NOMEM;
                    v->v = g;
                    v->cap = nc;
                }
                memmove(v->v + lo + 1, v->v + lo, (v->n - lo) * sizeof *v->v);
                v->n++;
            }
            v->v[lo] = (arc){so->sat, sg->sig, debut, e->t};
            sg->has_lock = true;
            sg->lock_ms = gc_f64_as_u64(round(fmax(ge_epoch_diff(e->t, debut), 0.0) * 1e3));
        }
    }
    return GC_OK;
}

/* ---- Éphémérides ------------------------------------------------------------------------------ */
int gv_rep_trames_ephemerides(const ge_nav_store *nav, ge_epoch t, ge_ds *out)
{
    ge_ephemeris *d = nullptr;
    size_t n = 0;
    int rc = gv_rep_diffusees(nav, t, &d, &n);
    if (rc != GC_OK) return rc;
    /* Dernière éphéméride par satellite, triées par satellite. */
    ge_ephemeris *g = malloc((n + 1) * sizeof *g);
    size_t m = 0;
    if (!g) {
        free(d);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; i++) {
        ge_eph_source s = ge_eph_source_of(&d[i]);
        if (s != GE_SRC_GPS_LNAV && s != GE_SRC_GAL_INAV) continue;
        gc_sat sat = ge_eph_sat(&d[i]);
        size_t lo = 0, hi = m;
        bool tr = false;
        while (lo < hi) {
            size_t k = lo + (hi - lo) / 2;
            int c = gc_sat_cmp(sat, ge_eph_sat(&g[k]));
            if (c == 0) {
                tr = true;
                lo = k;
                break;
            }
            if (c > 0) lo = k + 1;
            else hi = k;
        }
        if (tr) {
            if (ge_epoch_diff(ge_eph_toe(&d[i]), ge_eph_toe(&g[lo])) > 0.0) g[lo] = d[i];
            continue;
        }
        memmove(g + lo + 1, g + lo, (m - lo) * sizeof *g);
        g[lo] = d[i];
        m++;
    }
    for (size_t i = 0; i < m; i++) {
        if (g[i].glonass) continue;
        uint8_t charge[GE_EPH_RTCM_MAX_LEN];
        size_t k = 0;
        if (ge_eph_to_rtcm(&g[i].k, charge, sizeof charge, &k) == GC_OK) gv_rep_trame(out, charge, k);
    }
    free(g);
    free(d);
    return out->oom ? GC_ERR_NOMEM : GC_OK;
}

/* ---- Description de la station (1005, 1033) ----------------------------------------------------- */
static void description(ge_ds *out, const gv_rep_fichier *f, uint16_t id, double haut_m)
{
    double declaree[3];
    if (haut_m == 0.0) {
        memcpy(declaree, f->arp, sizeof declaree);
    } else {
        ge_geodetic lieu = ge_geodetic_from_ecef(f->arp);
        double d[3] = {0.0, 0.0, haut_m}, v[3];
        ge_geodetic_from_enu(&lieu, d, v);
        ge_add(f->arp, v, declaree);
    }
    gc_station_position p = {.msg_type = 1005,
                             .station_id = id,
                             .gps = true,
                             .galileo = true,
                             .single_oscillator = true,
                             .x = declaree[0],
                             .y = declaree[1],
                             .z = declaree[2]};
    uint8_t b[GC_1033_MAX_LEN + GC_1005_MAX_LEN];
    size_t k = 0;
    if (gc_encode_1005(&p, b, sizeof b, &k) == GC_OK) gv_rep_trame(out, b, k);
    const ge_rinex_obs_header *h = &f->obs.header;
    gc_receiver_info m = {.station_id = id};
    ge_sv a = ge_sv_trim_end(sv_s(&h->antenna_type));
    ge_sv s = ge_sv_trim(sv_s(&h->antenna_serial));
    ge_sv r = ge_sv_trim(sv_s(&h->receiver_type));
    gc_rtcm_str_set(&m.antenna, a.p, a.n);
    gc_rtcm_str_set(&m.antenna_serial, s.p, s.n);
    gc_rtcm_str_set(&m.receiver, r.p, r.n);
    if (gc_encode_1033(&m, b, sizeof b, &k) == GC_OK) gv_rep_trame(out, b, k);
}

/* ---- Publication ---------------------------------------------------------------------------- */
typedef struct {
    gv_rep_fichier f;
    ge_sv mdp;
    uint16_t id;
    ge_msm7_encoder enc;
    gv_verrous *verrous;
    double pas_s;
    int fd;
    int64_t derniere_description, dernieres_ephemerides;
    uint64_t envoyees;
    bool etait_coupee, deplacee, finie;
    size_t prochaine; /* indice de l'époque à envoyer ; obs.n_epochs : finie */
    double du;        /* instant d'envoi (heure simulée, Unix) */
} station;

typedef struct {
    char *caster;
    gv_horloge h;
    gv_reprise *reprise;
    const ge_nav_store *nav;
    int64_t debut, fin;
    double latence_s;
    gv_triplet *coupures, *silences, *deplacements, *declarations;
    size_t n_coupures, n_silences, n_deplacements, n_declarations;
} contexte;

static void veille(void *c) { gv_reprise_veiller(c); }

static void terminer(station *s, ge_ds *msg)
{
    s->finie = true;
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
    ge_ds_cat(msg, "rejeu : ");
    ge_ds_sv(msg, gv_rep_court(&s->f));
    ge_ds_cat(msg, " terminé, ");
    gv_ds_u(msg, s->envoyees);
    ge_ds_cat(msg, " époques envoyées\n");
    dire(msg);
}

/* Prochaine époque à attendre (dans la fenêtre, pas en retard de plus de 5 s), ou fin. */
static void suivante(const contexte *cx, station *s, ge_ds *msg)
{
    for (; s->prochaine < s->f.obs.n_epochs; s->prochaine++) {
        const ge_epoch_obs *e = &s->f.obs.epochs[s->prochaine];
        int64_t seconde = gv_rep_sod(e->t);
        if (seconde < cx->debut || seconde >= cx->fin) continue;
        if (gv_horloge_retard_s(&cx->h, e->t) > 5.0) continue;
        return;
    }
    terminer(s, msg);
}

static int publier(const contexte *cx, station *s, ge_ds *msg)
{
    const ge_epoch_obs *e = &s->f.obs.epochs[s->prochaine++];
    ge_sv nom = gv_rep_court(&s->f);
    int64_t seconde = gv_rep_sod(e->t);
    ge_epoch_obs datee;
    int rc = gv_rep_gps_galileo(e, &datee);
    if (rc != GC_OK) return rc;
    if ((rc = gv_verrous_dater(s->verrous, &datee, s->pas_s)) != GC_OK) goto fin;
    double h = gv_rep_montee(cx->deplacements, cx->n_deplacements, cx->debut, nom, seconde);
    if (h != 0.0) {
        if (!s->deplacee) {
            ge_ds_cat(msg, "rejeu : ");
            ge_ds_sv(msg, nom);
            ge_ds_cat(msg, " : antenne montée de ");
            gv_ds_f(msg, h, 3);
            ge_ds_cat(msg, " m à ");
            gv_ds_i(msg, seconde);
            ge_ds_cat(msg, " s du jour (essai)\n");
            dire(msg);
            s->deplacee = true;
        }
        gv_deplacer_antenne(&datee, s->f.arp, h, cx->nav);
    }
    ge_payloads mesures = {0};
    if ((rc = ge_msm7_encode(&s->enc, &datee, s->id, &mesures)) != GC_OK) goto fin;
    if (dans(cx->silences, cx->n_silences, cx->debut, nom, seconde)) {
        ge_ds_cat(msg, "rejeu : ");
        ge_ds_sv(msg, nom);
        ge_ds_cat(msg, " muette à ");
        gv_ds_i(msg, seconde);
        ge_ds_cat(msg, " s du jour\n");
        dire(msg);
        ge_payloads_free(&mesures);
        goto fin;
    }
    if (dans(cx->coupures, cx->n_coupures, cx->debut, nom, seconde)) {
        if (!s->etait_coupee) {
            ge_ds_cat(msg, "rejeu : ");
            ge_ds_sv(msg, nom);
            ge_ds_cat(msg, " coupée à ");
            gv_ds_i(msg, seconde);
            ge_ds_cat(msg, " s du jour\n");
            dire(msg);
        }
        s->etait_coupee = true;
        if (s->fd >= 0) close(s->fd);
        s->fd = -1;
        ge_payloads_free(&mesures);
        goto fin;
    }
    if (s->etait_coupee) {
        ge_ds_cat(msg, "rejeu : ");
        ge_ds_sv(msg, nom);
        ge_ds_cat(msg, " relancée à ");
        gv_ds_i(msg, seconde);
        ge_ds_cat(msg, " s du jour\n");
        dire(msg);
        s->etait_coupee = false;
    }
    bool neuve = false;
    if (s->fd < 0) {
        ge_ds e2 = {0};
        int r = gv_rep_ouvrir_source(cx->caster, nom, s->mdp, &s->fd, &e2);
        if (r == GC_ERR_DOMAIN) {
            ge_ds_cat(msg, "rejeu : ");
            ge_ds_sv(msg, nom);
            ge_ds_cat(msg, " : ");
            ge_ds_catn(msg, e2.s ? e2.s : "", e2.len);
            ge_ds_ch(msg, '\n');
            dire(msg);
        }
        ge_ds_free(&e2);
        if (r != GC_OK) {
            ge_payloads_free(&mesures);
            if (r != GC_ERR_DOMAIN) rc = r;
            goto fin;
        }
        neuve = true;
    }
    ge_ds octets = {0};
    if (neuve || gc_wrap_sub(seconde, s->derniere_description) >= 10) {
        double declare = gv_rep_montee(cx->declarations, cx->n_declarations, cx->debut, nom, seconde);
        description(&octets, &s->f, s->id, declare);
        s->derniere_description = seconde;
    }
    if (neuve || gc_wrap_sub(seconde, s->dernieres_ephemerides) >= 30) {
        if ((rc = gv_rep_trames_ephemerides(cx->nav, e->t, &octets)) != GC_OK) {
            ge_ds_free(&octets);
            ge_payloads_free(&mesures);
            goto fin;
        }
        s->dernieres_ephemerides = seconde;
    }
    gv_rep_trames(&octets, &mesures);
    ge_payloads_free(&mesures);
    if (octets.oom) {
        ge_ds_free(&octets);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    int er = gv_rep_ecrire_tout(s->fd, (const uint8_t *)(octets.s ? octets.s : ""), octets.len);
    ge_ds_free(&octets);
    if (er == 0) {
        s->envoyees++;
    } else {
        ge_ds_cat(msg, "rejeu : ");
        ge_ds_sv(msg, nom);
        ge_ds_cat(msg, " : écriture : ");
        gv_ds_io(msg, er);
        ge_ds_ch(msg, '\n');
        dire(msg);
        close(s->fd);
        s->fd = -1;
    }
fin:
    ge_epoch_obs_free(&datee);
    return rc;
}

static int dans_les_options(const gv_rep_options *o, contexte *cx, ge_ds *err)
{
    int rc = gv_rep_triplets(o, "coupures", "STATION:début:durée", &cx->coupures, &cx->n_coupures, err);
    if (rc == GC_OK) rc = gv_rep_triplets(o, "silences", "STATION:début:durée", &cx->silences, &cx->n_silences, err);
    if (rc == GC_OK)
        rc = gv_rep_triplets(o, "deplacer", "STATION:début:montée_m", &cx->deplacements, &cx->n_deplacements, err);
    if (rc == GC_OK)
        rc = gv_rep_triplets(o, "declarer", "STATION:début:montée_m", &cx->declarations, &cx->n_declarations, err);
    return rc;
}

int gv_rep_rejeu(const gv_rep_options *o, ge_ds *err)
{
    contexte cx = {0};
    gv_reprise reprise = {0};
    gv_rep_jeu jeu = {0};
    station *st = nullptr;
    size_t ns = 0;
    gv_rep_liste mdp = {0}, voulues = {0};
    ge_ds msg = {0};
    int rc = gv_reprise_rejoindre(o, &cx.h, &reprise, err);
    if (rc != GC_OK) return rc;
    cx.reprise = &reprise;
    if ((rc = gv_rep_jeu_ouvrir(o, &jeu, err)) != GC_OK) goto sortie;
    cx.nav = &jeu.nav;
    if ((rc = gv_rep_fenetre(o, &cx.debut, &cx.fin, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_liste_lire(o, "mdp", &mdp)) != GC_OK) goto sortie;
    for (size_t i = 0; i < mdp.n; i++)
        if (!memchr(mdp.v[i].p, '=', mdp.v[i].n)) {
            ge_ds_cat(err, "--mdp : STATION=secret attendu, lu « ");
            ge_ds_sv(err, mdp.v[i]);
            ge_ds_cat(err, " »");
            rc = GC_ERR_DOMAIN;
            goto sortie;
        }
    if ((rc = dans_les_options(o, &cx, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_liste_lire(o, "stations", &voulues)) != GC_OK) goto sortie;
    size_t nn = voulues.n ? voulues.n : jeu.n_stations;
    size_t *rangs = malloc((nn + 1) * sizeof *rangs);
    st = calloc(nn + 1, sizeof *st);
    if (!rangs || !st) {
        free(rangs);
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < nn && rc == GC_OK; i++) {
        if (voulues.n) rc = gv_rep_nom_complet(&jeu, voulues.v[i], &rangs[i], err);
        else rangs[i] = i;
    }
    for (size_t i = 0; i < nn && rc == GC_OK; i++) {
        station *s = &st[ns];
        rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[rangs[i]]), &s->f, err);
        if (rc != GC_OK) break;
        s->fd = -1;
        ns++;
        ge_ds_cat(&msg, "rejeu : ");
        ge_ds_sv(&msg, gv_rep_court(&s->f));
        ge_ds_cat(&msg, " chargée, ");
        gv_ds_u(&msg, s->f.obs.n_epochs);
        ge_ds_cat(&msg, " époques, antenne ");
        ge_ds_sv(&msg, ge_sv_trim(sv_s(&s->f.obs.header.antenna_type)));
        ge_ds_ch(&msg, '\n');
        dire(&msg);
    }
    free(rangs);
    if (rc != GC_OK) goto sortie;
    if ((rc = gv_rep_requis_c(o, "caster", &cx.caster, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_nombre(o, "latence-s", 0.1, &cx.latence_s, err)) != GC_OK) goto sortie;
    for (size_t i = 0; i < ns; i++) {
        station *s = &st[i];
        ge_sv c = gv_rep_court(&s->f);
        bool trouve = false;
        /* `BTreeMap::insert` : la dernière paire d'une station l'emporte. */
        for (size_t k = 0; k < mdp.n; k++) {
            const char *eq = memchr(mdp.v[k].p, '=', mdp.v[k].n);
            ge_sv a = ge_sv_of(mdp.v[k].p, (size_t)(eq - mdp.v[k].p));
            if (ge_sv_eq_sv(a, c)) {
                s->mdp = ge_sv_of(eq + 1, mdp.v[k].n - a.n - 1);
                trouve = true;
            }
        }
        if (!trouve) {
            ge_ds_cat(err, "--mdp : rien pour ");
            ge_ds_sv(err, c);
            rc = GC_ERR_DOMAIN;
            goto sortie;
        }
        s->id = i + 1 <= UINT16_MAX ? (uint16_t)(i + 1) : 1;
        ge_msm7_encoder_init(&s->enc);
        if ((rc = gv_verrous_new(&s->verrous)) != GC_OK) goto sortie;
        double pas = INFINITY;
        for (size_t k = 1; k < s->f.obs.n_epochs; k++) {
            double dt = ge_epoch_diff(s->f.obs.epochs[k].t, s->f.obs.epochs[k - 1].t);
            if (dt > 0.0) pas = fmin(pas, dt);
        }
        s->pas_s = isfinite(pas) ? pas : 30.0;
        s->derniere_description = s->dernieres_ephemerides = INT64_MIN / 2;
        /* Le fil Rust de la station part ici, avant que le mot de passe de la suivante soit lu. */
        suivante(&cx, s, &msg);
    }
    for (;;) {
        /* La station dont l'époque est due la première (à égalité, la première station). */
        station *p = nullptr;
        double du = 0;
        for (size_t i = 0; i < ns; i++) {
            station *s = &st[i];
            if (s->finie) continue;
            ge_epoch t = ge_epoch_add_secs(s->f.obs.epochs[s->prochaine].t, cx.latence_s);
            double u = ge_epoch_to_unix_utc(t, ge_leap_global());
            if (!p || u < du) p = s, du = u;
        }
        if (!p) break;
        ge_epoch t = ge_epoch_add_secs(p->f.obs.epochs[p->prochaine].t, cx.latence_s);
        gv_horloge_attendre(&cx.h, t, veille, &reprise);
        gv_reprise_veiller(&reprise);
        if ((rc = publier(&cx, p, &msg)) != GC_OK) goto sortie;
        suivante(&cx, p, &msg);
    }
    if (gv_rep_texte(o, "reprise")) {
        ge_ds_cat(&msg, "rejeu : fini (génération ");
        gv_ds_u(&msg, reprise.generation);
        ge_ds_cat(&msg, "), en attente\n");
        dire(&msg);
        for (;;) {
            gv_dormir(1.0);
            gv_reprise_veiller(&reprise);
        }
    }
sortie:
    for (size_t i = 0; i < ns; i++) {
        if (st[i].fd >= 0) close(st[i].fd);
        ge_msm7_encoder_free(&st[i].enc);
        gv_verrous_free(st[i].verrous);
        gv_rep_fichier_free(&st[i].f);
    }
    free(st);
    free(cx.caster);
    free(cx.coupures);
    free(cx.silences);
    free(cx.deplacements);
    free(cx.declarations);
    gv_rep_liste_free(&mdp);
    gv_rep_liste_free(&voulues);
    gv_rep_jeu_free(&jeu);
    gv_reprise_free(&reprise);
    ge_ds_free(&msg);
    return rc;
}
