/* Cibles libFuzzer des entrées extérieures du port de gnss-vrs (lot 3) : historique CSV du biais
 * connu du site (lu, réécrit, rejoué dans un calage), trames RTCM reçues par le témoin (station
 * virtuelle telle qu'un rover la reçoit, 1005/1006/1033/MSM), et texte des signaux d'une liaison
 * (lecture du code L2) ; lot 3b : SINEX du catalogue (lire_sinex, placer), requête du caster ; répétition :
 * coordonnees.csv d'un réseau simulé, fichier de génération et journal d'une reprise, en-tête des
 * réponses du caster, truth.json (tuiles parcours). FZ_CIBLE choisit la cible (Makefile, cible `fuzz`). */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_vrs/gv_biais_site.h"
#include "gnss_vrs/gv_temoin.h"
#include "gnss_vrs/gv_tropo.h"
#include "../src/gv_preuve.h"
#include "gnss_vrs/gv_service.h"
#include "gnss_engine/ge_simnet.h"
#include "../src/gv_repetition.h"
#include <stdio.h>
#include <unistd.h>

#ifndef FZ_CIBLE
#define FZ_CIBLE 0
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const char *t = (const char *)data;
    switch (FZ_CIBLE) {
    case 0: {
        gv_jour_site *h;
        size_t n;
        if (gv_lire_historique(t, size, &h, &n) != GC_OK) break;
        ge_string s;
        if (gv_ecrire_historique(h, n, &s) == GC_OK) ge_string_free(&s);
        gv_reglages_site r;
        gv_reglages_site_default(&r);
        r.min_jours = 1;
        r.min_case = 0;
        gv_biais_site *b;
        if (gv_biais_site_new(&r, h, n, &b) == GC_OK) {
            gv_etat_site e = gv_biais_site_etat(b);
            if (gv_etat_site_texte(&e, &s) == GC_OK) ge_string_free(&s);
            gv_mesure_site m = {'G', 12.0, 40.0, 0.01};
            volatile double x = gv_biais_site_corriger(b, &m);
            (void)x;
            gv_biais_site_free(b);
        }
        gv_jours_free(h, n);
        int64_t j;
        (void)gv_lire_jour(t, size, &j);
        break;
    }
    case 1: {
        gv_temoin *tm;
        if (gv_temoin_new("FZ", 2, &tm) != GC_OK) break;
        const double arp[3] = {4.6e6, 3.6e5, 4.4e6};
        gv_temoin_set_arp(tm, arp);
        ge_epoch at = ge_epoch_new(1400000000, 0.0);
        (void)gv_temoin_virtuelle(tm, at, data, size, true, 0);
        (void)gv_temoin_virtuelle(tm, ge_epoch_add_secs(at, 1.0), data, size / 2, false, 0);
        gv_temoin_free(tm);
        break;
    }
    case 2: {
        volatile gv_lecture_l2 l = gv_lire_l2(t, size);
        (void)l;
        break;
    }
    case 3: {
        /* Lot 3b : SINEX du catalogue (`lire_sinex`), puis placement de chaque point publié. */
        gv_publies p;
        ge_ds err = {0};
        if (gv_lire_sinex(t, size, &p, &err) == GC_OK) {
            for (size_t i = 0; i < p.n; i++) {
                const double hen[3] = {0.5, 0.01, -0.02};
                double dec = 0;
                bool has = gv_decalage_inscrit(p.v[i].code.s, p.v[i].code.len, p.v[i].has_exc, p.v[i].exc_haut_m,
                                               hen[0], &dec);
                gv_points pts;
                ge_ds e2 = {0};
                if (gv_placer(&p.v[i], hen, has, dec, &pts, &e2) == GC_OK) ge_string_free(&pts.note);
                ge_ds_free(&e2);
            }
            gv_publies_free(&p);
        }
        ge_ds_free(&err);
        break;
    }
    case 5: {
        /* Répétition : coordonnees.csv d'un réseau simulé. */
        ge_string *noms;
        size_t n;
        gv_publies p;
        ge_ds err = {0};
        if (gv_rep_lire_coordonnees(t, size, &noms, &n, &p, &err) == GC_OK) {
            for (size_t i = 0; i < n; i++) ge_string_free(&noms[i]);
            free(noms);
            gv_publies_free(&p);
        }
        ge_ds_free(&err);
        break;
    }
    case 6: {
        /* Répétition : fichier de la génération en cours (clés), puis journal gardé à la reprise,
         * lignes comparées colonne par colonne. */
        char dossier[64], chemin[96];
        snprintf(dossier, sizeof dossier, "/tmp/fz-reprise-%d", (int)getpid());
        (void)mkdir(dossier, 0777);
        snprintf(chemin, sizeof chemin, "%s/generation-1", dossier);
        FILE *f = fopen(chemin, "wb");
        if (!f) break;
        (void)fwrite(data, 1, size, f);
        fclose(f);
        char *args[] = {"--reprise", dossier, "--role", "fz"};
        gv_rep_options o;
        ge_ds err = {0};
        if (gv_rep_options_lire(&o, 4, args, &err) == GC_OK) {
            gv_horloge h;
            gv_reprise r;
            if (gv_reprise_rejoindre(&o, &h, &r, &err) == GC_OK) {
                snprintf(chemin, sizeof chemin, "%s/journal.csv", dossier);
                f = fopen(chemin, "wb");
                if (f) {
                    (void)fwrite(data, 1, size, f);
                    fclose(f);
                }
                FILE *j;
                ge_string *anc;
                size_t na;
                if (gv_reprise_journal(&r, chemin, "sod,etat", &j, &anc, &na, &err) == GC_OK) {
                    static const size_t IGN[] = {1};
                    for (size_t i = 0; i + 1 < na; i++)
                        (void)gv_memes_colonnes(ge_sv_of(anc[i].s, anc[i].len), ge_sv_of(anc[i + 1].s, anc[i + 1].len),
                                                IGN, 1);
                    for (size_t i = 0; i < na; i++) ge_string_free(&anc[i]);
                    free(anc);
                    fclose(j);
                }
                unlink(chemin);
                gv_reprise_free(&r);
            }
            gv_rep_options_free(&o);
        }
        snprintf(chemin, sizeof chemin, "%s/generation-1", dossier);
        unlink(chemin);
        snprintf(chemin, sizeof chemin, "%s/generation-1.fz", dossier);
        unlink(chemin);
        ge_ds_free(&err);
        break;
    }
    case 7: {
        /* Répétition : en-tête d'une réponse du caster (`lire_entete`). */
        ge_ds l = {0};
        size_t debut;
        (void)gv_rep_entete(data, size, &l, &debut);
        ge_ds_free(&l);
        break;
    }
    case 8: {
        /* Tuiles parcours : truth.json d'un réseau simulé, trajectoire d'un récepteur. */
        ge_network_truth v;
        ge_string err = {0};
        if (ge_network_truth_from_json(data, size, &v, &err) == GC_OK) {
            const ge_receiver_truth *r = ge_network_truth_receiver(&v, "R1", 2);
            volatile size_t n = r ? r->n_epochs : 0;
            (void)n;
            ge_network_truth_free(&v);
        }
        ge_string_free(&err);
        break;
    }
    default: {
        /* Lot 3b : requête du caster (service au contrat de vbsd), réponse sans réseau. */
        gv_lecture l = gv_lire_requete(t, size);
        gv_reponse rep;
        int rc = l.kind == GV_LECTURE_POINT ? GC_OK : gv_reponse_chemin(l.ntrip1, &rep);
        if (l.kind == GV_LECTURE_POINT) {
            ge_msm7_encoder enc;
            ge_msm7_encoder_init(&enc);
            rc = gv_repondre(nullptr, &l.pos, &enc, &rep);
            ge_msm7_encoder_free(&enc);
        }
        if (rc == GC_OK) {
            ge_string o;
            if (gv_reponse_octets(&rep, &o) == GC_OK) ge_string_free(&o);
            gv_reponse_free(&rep);
        }
        break;
    }
    }
    return 0;
}
