/*
 * Sorties du contrôle croisé : texte lisible et JSON. Les positions absolues ne sont jamais
 * écrites : seulement des écarts (entre récepteurs, à la position annoncée), pour que le compte
 * rendu d'une mesure réelle puisse être publié sans livrer la position de l'antenne.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "controle_recepteurs/cr_controle.h"
#include "gnss_engine/ge_models.h"

typedef struct {
    char *b;
    size_t n, cap;
    bool oom;
} cr_ds;

[[gnu::format(printf, 2, 3)]] static void ds(cr_ds *d, const char *fmt, ...)
{
    if (d->oom) return;
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int k = vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (k < 0) {
        va_end(ap2);
        d->oom = true;
        return;
    }
    size_t need = d->n + (size_t)k + 1;
    if (need > d->cap) {
        size_t c = d->cap ? d->cap : 1024;
        while (c < need) c *= 2;
        char *b = realloc(d->b, c);
        if (!b) {
            va_end(ap2);
            d->oom = true;
            return;
        }
        d->b = b;
        d->cap = c;
    }
    vsnprintf(d->b + d->n, d->cap - d->n, fmt, ap2);
    va_end(ap2);
    d->n += (size_t)k;
}

static int fin(cr_ds *d, char **out)
{
    if (!d->oom && !d->b) ds(d, "%s", "");
    if (d->oom) {
        free(d->b);
        return GC_ERR_NOMEM;
    }
    *out = d->b;
    return GC_OK;
}

/* Nombre JSON (null si non fini). */
static void num(cr_ds *d, double v)
{
    if (isfinite(v))
        ds(d, "%.6g", v);
    else
        ds(d, "null");
}

/* Chaîne JSON : caractères de contrôle, guillemets et barres échappés ; octets non ASCII remplacés. */
static void chaine(cr_ds *d, const char *s)
{
    ds(d, "\"");
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        if (*p == '"' || *p == '\\')
            ds(d, "\\%c", *p);
        else if (*p < 0x20 || *p >= 0x7f)
            ds(d, "?");
        else
            ds(d, "%c", *p);
    }
    ds(d, "\"");
}

static void ecart_enu(const cr_resultat *r, const double a[3], const double b[3], double out[3])
{
    double d[3];
    ge_sub(b, a, d);
    ge_geodetic g = ge_geodetic_from_ecef(r->has_reference ? r->reference : a);
    ge_geodetic_to_enu(&g, d, out);
}

static const char SYS[] = "GRESJCI";

/* ---- Texte -------------------------------------------------------------------------------- */
static void texte_stats(cr_ds *d, const char *titre, const cr_stats *s, double echelle, const char *unite)
{
    if (!s->n) return;
    ds(d, "    %s :", titre);
    for (size_t i = 0; i < s->n; i++)
        ds(d, " %s moy %.2f rms %.2f %s (n %llu)%s", s->v[i].cle, cr_stat_moyenne(&s->v[i]) * echelle,
           cr_stat_rms1(&s->v[i]) * echelle, unite, (unsigned long long)s->v[i].n, i + 1 < s->n ? " ;" : "");
    ds(d, "\n");
}

int cr_texte(const cr_resultat *r, const cr_seuils *s, const cr_verdict *v, char **out)
{
    if (!r || !s || !v || !out) return GC_ERR_NULL;
    cr_ds d = {0};
    double duree = r->has_debut ? ge_epoch_diff(r->fin, r->debut) : 0.0;
    ds(&d, "Contrôle croisé de %zu récepteurs sur une même antenne\n", r->n);
    ds(&d, "Époques communes : %llu sur %.0f s ; instantanés du contrôle de la Station : %llu\n",
       (unsigned long long)r->epoques_communes, duree, (unsigned long long)r->instantanes);
    ds(&d, "Masque d'élévation %.1f° ; seuil de saut %.2f cycle\n\n", s->masque_deg, s->saut_cycles);
    for (size_t i = 0; i < r->n; i++) {
        const cr_recepteur *x = &r->r[i];
        double ec = r->epoques_communes ? (double)r->epoques_communes : 1.0;
        ds(&d, "Récepteur %zu « %s »", i + 1, x->nom);
        if (x->has_materiel) ds(&d, " : %s, micrologiciel %s, antenne %s", x->recepteur, x->firmware, x->antenne);
        ds(&d, "\n");
        ds(&d, "    octets %llu, trames %llu, CRC faux %llu, octets écartés %llu, MSM refusés %llu, éphémérides %llu\n",
           (unsigned long long)x->octets, (unsigned long long)x->trames, (unsigned long long)x->crc_faux,
           (unsigned long long)x->octets_ecartes, (unsigned long long)x->msm_rejetes, (unsigned long long)x->ephemerides);
        ds(&d, "    époques %llu, dont communes %llu, hors d'ordre %llu\n", (unsigned long long)x->epoques,
           (unsigned long long)x->epoques_communes, (unsigned long long)x->hors_ordre);
        ds(&d, "    satellites suivis (moyenne par époque commune) %.1f :", x->sats_somme / ec);
        for (size_t k = 0; k < 7; k++)
            if (x->sats_systeme[k]) ds(&d, " %c %.1f", SYS[k], (double)x->sats_systeme[k] / ec);
        ds(&d, "\n");
        if (x->vus_des_autres > 0.0)
            ds(&d, "    satellites vus par les autres qu'il voit aussi : %.1f %%\n", 100.0 * x->vus_aussi / x->vus_des_autres);
        ds(&d, "    sauts signalés par le récepteur %llu ; contrôle qualité du moteur : %llu sauts pour %llu phases",
           (unsigned long long)x->sauts_annonces, (unsigned long long)x->qc_sauts, (unsigned long long)x->qc_phases);
        if (x->qc_attendues) ds(&d, ", complétude %.1f %%", 100.0 * (double)x->qc_observees / (double)x->qc_attendues);
        ds(&d, "\n");
        if (x->multitrajet.n) {
            ds(&d, "    multitrajet de code (RMS) :");
            for (size_t k = 0; k < x->multitrajet.n; k++)
                ds(&d, " %s %.2f m", x->multitrajet.v[k].cle,
                   sqrt(x->multitrajet.v[k].s / (double)x->multitrajet.v[k].n));
            ds(&d, "\n");
        }
        if (x->has_annonce) {
            ds(&d, "    position annoncée (1005/1006, station %u) : %llu annonces, %llu changements", x->station_id,
               (unsigned long long)x->n_annonces, (unsigned long long)x->changements_annonce);
            if (x->has_hauteur) ds(&d, ", hauteur d'antenne %.4f m", x->hauteur_m);
            ds(&d, "\n");
        } else {
            ds(&d, "    aucune position annoncée (1005/1006)\n");
        }
        if (x->has_spp_mediane) {
            ds(&d, "    position autonome médiane (%zu solutions)", x->n_spp);
            if (x->has_annonce) {
                double e[3];
                ecart_enu(r, x->annonce, x->spp_mediane, e);
                ds(&d, " : écart à l'annonce E %.2f N %.2f H %.2f m", e[0], e[1], e[2]);
            }
            ds(&d, "\n");
        }
        ds(&d, "    constats de la Station : même récepteur %llu, bande affaiblie %llu, satellites manquants %llu\n\n",
           (unsigned long long)x->constat_meme, (unsigned long long)x->constat_bande,
           (unsigned long long)x->constat_manquants);
    }
    for (size_t k = 0; k < r->n_paires; k++) {
        const cr_paire *p = &r->p[k];
        const cr_recepteur *a = &r->r[p->a], *b = &r->r[p->b];
        ds(&d, "Paire « %s » / « %s » : %llu époques, %.1f satellites communs en moyenne\n", a->nom, b->nom,
           (unsigned long long)p->epoques, p->epoques ? p->communs_somme / (double)p->epoques : 0.0);
        texte_stats(&d, "C/N0 (2e − 1er)", &p->cn0, 1.0, "dB");
        texte_stats(&d, "doubles différences de code", &p->dd_code, 1.0, "m");
        texte_stats(&d, "doubles différences de phase (partie non entière)", &p->dd_phase, 1000.0, "mm");
        ds(&d, "    RMS : code %.3f m, phase %.2f mm ; DD de code écartées (> 50 m) %llu\n", cr_stat_rms(&p->dd_code),
           1000.0 * cr_stat_rms(&p->dd_phase), (unsigned long long)p->dd_code_ecartees);
        ds(&d, "    écart d'horloge max %.3g s ; sauts d'horloge %llu ; corrections de géométrie %llu (sans : %llu)\n",
           p->horloge_max_s, (unsigned long long)p->sauts_horloge, (unsigned long long)p->avec_correction,
           (unsigned long long)p->sans_correction);
        ds(&d, "    sauts de cycle entre récepteurs : %llu pour %llu différences testées\n", (unsigned long long)p->sauts,
           (unsigned long long)p->tests_saut);
        for (size_t e = 0; e < p->n_evenements; e++)
            ds(&d, "      à %.0f s : %s %s, %.2f cycle\n", p->evenements[e].t_s, p->evenements[e].sat,
               p->evenements[e].sig, p->evenements[e].cycles);
        double enu[3], sg[3];
        if (r->has_reference && cr_ligne_code(p, r->reference, enu, sg))
            ds(&d, "    ligne de base (code)  : E %.3f N %.3f H %.3f m (σ %.3f %.3f %.3f)\n", enu[0], enu[1], enu[2], sg[0],
               sg[1], sg[2]);
        else
            ds(&d, "    ligne de base (code)  : non calculée (éphémérides ou position approchée manquantes)\n");
        if (r->has_reference && cr_ligne_phase(p, r->reference, enu, sg))
            ds(&d, "    ligne de base (phase) : E %.4f N %.4f H %.4f m (σ %.4f %.4f %.4f ; valable sous le quart de longueur d'onde)\n",
               enu[0], enu[1], enu[2], sg[0], sg[1], sg[2]);
        if (a->has_annonce && b->has_annonce) {
            double e[3];
            ecart_enu(r, a->annonce, b->annonce, e);
            ds(&d, "    écart des positions annoncées : E %.4f N %.4f H %.4f m\n", e[0], e[1], e[2]);
        }
        if (a->has_spp_mediane && b->has_spp_mediane) {
            double e[3];
            ecart_enu(r, a->spp_mediane, b->spp_mediane, e);
            ds(&d, "    écart des positions autonomes médianes : E %.2f N %.2f H %.2f m\n", e[0], e[1], e[2]);
        }
        ds(&d, "\n");
    }
    ds(&d, "Verdict : %s\n",
       !v->conclu ? "NON CONCLUANT (trop peu d'époques communes)" : v->conforme ? "CONFORME" : "ANOMALIE");
    for (size_t i = 0; i < v->n; i++) {
        const cr_critere *c = &v->c[i];
        const char *etat = !c->evalue ? (c->requis ? "MANQUE" : "non évalué") : c->ok ? "ok" : "HORS SEUIL";
        ds(&d, "  %-30s %-28s %12.5g %s %-10.5g %s\n", c->quoi, c->qui, c->valeur, c->superieur ? "<=" : ">=", c->seuil,
           etat);
    }
    ds(&d, "Source des flux réels éventuels : Centipede-RTK (lecture seule, données non redistribuées).\n");
    return fin(&d, out);
}

/* ---- JSON --------------------------------------------------------------------------------- */
static void json_stats(cr_ds *d, const cr_stats *s, double echelle)
{
    ds(d, "{");
    for (size_t i = 0; i < s->n; i++) {
        ds(d, "%s", i ? "," : "");
        chaine(d, s->v[i].cle);
        ds(d, ":{\"n\":%llu,\"moyenne\":", (unsigned long long)s->v[i].n);
        num(d, cr_stat_moyenne(&s->v[i]) * echelle);
        ds(d, ",\"rms\":");
        num(d, cr_stat_rms1(&s->v[i]) * echelle);
        ds(d, ",\"max_abs\":");
        num(d, s->v[i].max_abs * echelle);
        ds(d, "}");
    }
    ds(d, "}");
}

static void json_vec(cr_ds *d, const double v[3])
{
    ds(d, "[");
    num(d, v[0]);
    ds(d, ",");
    num(d, v[1]);
    ds(d, ",");
    num(d, v[2]);
    ds(d, "]");
}

int cr_json(const cr_resultat *r, const cr_seuils *s, const cr_verdict *v, char **out)
{
    if (!r || !s || !v || !out) return GC_ERR_NULL;
    cr_ds d = {0};
    ds(&d, "{\"outil\":\"controle-recepteurs\",\"recepteurs\":%zu,\"epoques_communes\":%llu,\"duree_s\":", r->n,
       (unsigned long long)r->epoques_communes);
    num(&d, r->has_debut ? ge_epoch_diff(r->fin, r->debut) : 0.0);
    ds(&d, ",\"instantanes\":%llu,\"masque_deg\":", (unsigned long long)r->instantanes);
    num(&d, s->masque_deg);
    ds(&d, ",\"par_recepteur\":[");
    for (size_t i = 0; i < r->n; i++) {
        const cr_recepteur *x = &r->r[i];
        double ec = r->epoques_communes ? (double)r->epoques_communes : 1.0;
        ds(&d, "%s{\"nom\":", i ? "," : "");
        chaine(&d, x->nom);
        ds(&d, ",\"recepteur\":");
        chaine(&d, x->has_materiel ? x->recepteur : "");
        ds(&d, ",\"micrologiciel\":");
        chaine(&d, x->has_materiel ? x->firmware : "");
        ds(&d, ",\"antenne\":");
        chaine(&d, x->has_materiel ? x->antenne : "");
        ds(&d,
           ",\"octets\":%llu,\"trames\":%llu,\"crc_faux\":%llu,\"octets_ecartes\":%llu,\"msm_refuses\":%llu,"
           "\"ephemerides\":%llu,\"epoques\":%llu,\"epoques_communes\":%llu,\"hors_ordre\":%llu,\"satellites_moyens\":",
           (unsigned long long)x->octets, (unsigned long long)x->trames, (unsigned long long)x->crc_faux,
           (unsigned long long)x->octets_ecartes, (unsigned long long)x->msm_rejetes, (unsigned long long)x->ephemerides,
           (unsigned long long)x->epoques, (unsigned long long)x->epoques_communes, (unsigned long long)x->hors_ordre);
        num(&d, x->sats_somme / ec);
        ds(&d, ",\"satellites_par_systeme\":{");
        bool prem = true;
        for (size_t k = 0; k < 7; k++)
            if (x->sats_systeme[k]) {
                ds(&d, "%s\"%c\":", prem ? "" : ",", SYS[k]);
                num(&d, (double)x->sats_systeme[k] / ec);
                prem = false;
            }
        ds(&d, "},\"part_satellites\":");
        num(&d, x->vus_des_autres > 0.0 ? x->vus_aussi / x->vus_des_autres : NAN);
        ds(&d, ",\"sauts_signales\":%llu,\"qc_sauts\":%llu,\"qc_phases\":%llu,\"qc_completude\":",
           (unsigned long long)x->sauts_annonces, (unsigned long long)x->qc_sauts, (unsigned long long)x->qc_phases);
        num(&d, x->qc_attendues ? (double)x->qc_observees / (double)x->qc_attendues : NAN);
        ds(&d, ",\"multitrajet_rms_m\":{");
        for (size_t k = 0; k < x->multitrajet.n; k++) {
            ds(&d, "%s", k ? "," : "");
            chaine(&d, x->multitrajet.v[k].cle);
            ds(&d, ":");
            num(&d, sqrt(x->multitrajet.v[k].s / (double)x->multitrajet.v[k].n));
        }
        ds(&d, "},\"annonce\":{\"presente\":%s,\"station\":%u,\"annonces\":%llu,\"changements\":%llu,\"hauteur_m\":",
           x->has_annonce ? "true" : "false", x->station_id, (unsigned long long)x->n_annonces,
           (unsigned long long)x->changements_annonce);
        num(&d, x->has_hauteur ? x->hauteur_m : NAN);
        ds(&d, "},\"spp\":{\"solutions\":%zu,\"ecart_annonce_enu_m\":", x->n_spp);
        if (x->has_spp_mediane && x->has_annonce) {
            double e[3];
            ecart_enu(r, x->annonce, x->spp_mediane, e);
            json_vec(&d, e);
        } else {
            ds(&d, "null");
        }
        ds(&d, "},\"constats_station\":{\"meme_recepteur\":%llu,\"bande_affaiblie\":%llu,\"satellites_manquants\":%llu}}",
           (unsigned long long)x->constat_meme, (unsigned long long)x->constat_bande,
           (unsigned long long)x->constat_manquants);
    }
    ds(&d, "],\"paires\":[");
    for (size_t k = 0; k < r->n_paires; k++) {
        const cr_paire *p = &r->p[k];
        const cr_recepteur *a = &r->r[p->a], *b = &r->r[p->b];
        ds(&d, "%s{\"a\":", k ? "," : "");
        chaine(&d, a->nom);
        ds(&d, ",\"b\":");
        chaine(&d, b->nom);
        ds(&d, ",\"epoques\":%llu,\"communs_moyens\":", (unsigned long long)p->epoques);
        num(&d, p->epoques ? p->communs_somme / (double)p->epoques : NAN);
        ds(&d, ",\"cn0_db\":");
        json_stats(&d, &p->cn0, 1.0);
        ds(&d, ",\"dd_code_m\":");
        json_stats(&d, &p->dd_code, 1.0);
        ds(&d, ",\"dd_phase_m\":");
        json_stats(&d, &p->dd_phase, 1.0);
        ds(&d, ",\"dd_code_rms_m\":");
        num(&d, cr_stat_rms(&p->dd_code));
        ds(&d, ",\"dd_phase_rms_m\":");
        num(&d, cr_stat_rms(&p->dd_phase));
        ds(&d, ",\"dd_code_ecartees\":%llu,\"sauts\":%llu,\"tests_saut\":%llu,\"sauts_horloge\":%llu,\"horloge_max_s\":",
           (unsigned long long)p->dd_code_ecartees, (unsigned long long)p->sauts, (unsigned long long)p->tests_saut,
           (unsigned long long)p->sauts_horloge);
        num(&d, p->horloge_max_s);
        ds(&d, ",\"corrections\":%llu,\"sans_correction\":%llu,\"evenements\":[", (unsigned long long)p->avec_correction,
           (unsigned long long)p->sans_correction);
        for (size_t e = 0; e < p->n_evenements; e++) {
            ds(&d, "%s{\"t_s\":", e ? "," : "");
            num(&d, p->evenements[e].t_s);
            ds(&d, ",\"sat\":");
            chaine(&d, p->evenements[e].sat);
            ds(&d, ",\"signal\":");
            chaine(&d, p->evenements[e].sig);
            ds(&d, ",\"cycles\":");
            num(&d, p->evenements[e].cycles);
            ds(&d, "}");
        }
        double enu[3], sg[3];
        ds(&d, "],\"ligne_code_enu_m\":");
        if (r->has_reference && cr_ligne_code(p, r->reference, enu, sg)) {
            json_vec(&d, enu);
            ds(&d, ",\"ligne_code_sigma_m\":");
            json_vec(&d, sg);
        } else {
            ds(&d, "null,\"ligne_code_sigma_m\":null");
        }
        ds(&d, ",\"ligne_phase_enu_m\":");
        if (r->has_reference && cr_ligne_phase(p, r->reference, enu, sg)) {
            json_vec(&d, enu);
            ds(&d, ",\"ligne_phase_sigma_m\":");
            json_vec(&d, sg);
        } else {
            ds(&d, "null,\"ligne_phase_sigma_m\":null");
        }
        ds(&d, ",\"annonces_enu_m\":");
        if (a->has_annonce && b->has_annonce) {
            ecart_enu(r, a->annonce, b->annonce, enu);
            json_vec(&d, enu);
        } else {
            ds(&d, "null");
        }
        ds(&d, ",\"spp_enu_m\":");
        if (a->has_spp_mediane && b->has_spp_mediane) {
            ecart_enu(r, a->spp_mediane, b->spp_mediane, enu);
            json_vec(&d, enu);
        } else {
            ds(&d, "null");
        }
        ds(&d, "}");
    }
    ds(&d, "],\"verdict\":{\"conclu\":%s,\"conforme\":%s,\"criteres\":[", v->conclu ? "true" : "false",
       v->conforme ? "true" : "false");
    for (size_t i = 0; i < v->n; i++) {
        const cr_critere *c = &v->c[i];
        ds(&d, "%s{\"critere\":", i ? "," : "");
        chaine(&d, c->quoi);
        ds(&d, ",\"qui\":");
        chaine(&d, c->qui);
        ds(&d, ",\"valeur\":");
        num(&d, c->valeur);
        ds(&d, ",\"seuil\":");
        num(&d, c->seuil);
        ds(&d, ",\"sens\":\"%s\",\"requis\":%s,\"evalue\":%s,\"ok\":%s}", c->superieur ? "<=" : ">=",
           c->requis ? "true" : "false", c->evalue ? "true" : "false", c->ok ? "true" : "false");
    }
    ds(&d, "]},\"source\":\"Centipede-RTK pour les flux réels ; données non redistribuées\"}\n");
    return fin(&d, out);
}
