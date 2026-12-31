/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * NEAR base par base, PROPRE AU HUB C (docs/hub-c/near-bases.md, migration 0192).
 *
 * NEAR donne au rover la base la plus proche. Toutes les bases y sont d'origine ; en sortent celles
 * qu'un opérateur retire, celles dont l'antenne a bougé d'après la surveillance, et celles dont la
 * position attend un contrôle : donnée par leur propriétaire, ou base mise en service automatiquement. Le retrait est la
 * marque « no-near » de la sourcetable, que le caster connaît déjà : la base reste ouverte à qui la
 * demande par son nom.
 *
 * near.c : partie pure (motif, garde-fou, aperçu). near_db.c : marques de la sourcetable.
 * near_poller.c : tâches de mh-poller. routes_near.c : back-office.
 */
#ifndef MH_NEAR_H
#define MH_NEAR_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "db.h"

enum {
	MH_NEAR_MOTIF_MAX = 80,	     /* caractères du motif */
	MH_NEAR_APERCUS_MIN = 20,    /* aperçus par minute et par compte */
	MH_NEAR_RELEVE_S = 30,	     /* relevé du caster plus vieux : effet inconnu */
	MH_NEAR_STABLE_S = 3600,     /* verdict « ok » tenu avant de remettre une base déplacée */
	MH_NEAR_SOLUTIONS_MIN = 3,   /* positions contrôlées : le « ppp_n >= 3 » de la surveillance */
	MH_NEAR_ENSEMBLE_S = 600,    /* retraits d'office plus rapprochés que cela : « à la fois » */
	MH_NEAR_COUPURE_ATTENTE_S = 30, /* laissé au caster pour changer lui-même les rovers de base */
	MH_NEAR_COUPURES_MAX = 200,  /* sessions coupées au plus par passage */
};
#define MH_NEAR_AVANCE_M 500.0 /* avance d'origine du caster (hysteresis_m absent ou 0) */

/* ---- partie pure ---- */

/* Motif débarrassé des blancs de bord, ajouté à `out` : 0 ; -1 s'il dépasse 80 caractères ; -2 s'il
 * contient un caractère de contrôle ou n'est pas de l'UTF-8. Vide : 0, rien d'ajouté. */
NODISCARD int mh_near_motif(const char *s, size_t n, mh_buf *out);

/* Trop de bases « déplacées » à la fois pour y croire (défaut du calcul de position, pas des
 * antennes) : deux au moins, et plus d'un quart des bases dont la position est contrôlée.
 * `ensemble` : celles qui viennent de l'être, et celles déjà revenues à « ok » qui attendent leur
 * heure. Un déplacement plus ancien et toujours confirmé n'en est pas : il ne protège pas la base
 * suivante d'un retrait justifié. */
NODISCARD bool mh_near_part_anormale(size_t ensemble, size_t controlees);

/* Retraits d'office cumulés : `sorties` sur `candidates` bases connectées que NEAR pourrait donner.
 * Le hub lui en laisse toujours la moitié ; aller plus loin est une décision d'opérateur. */
NODISCARD bool mh_near_viderait(size_t sorties, size_t candidates);

/* Avance (hysteresis_m, premier niveau) lue dans caster.yaml, en mètres ; absente, nulle ou
 * illisible : 500 m, comme le caster. */
NODISCARD double mh_near_avance(const char *yaml, size_t n);

/* NEAR suit-il les droits des comptes ? Clé near_respect_rights (premier niveau) de caster.yaml ;
 * absente ou autre que « true » : non, comme le caster. */
NODISCARD bool mh_near_droits(const char *yaml, size_t n);

typedef struct {
	double lat, lon;	/* degrés, ceux de la sourcetable */
	bool avant, apres;	/* choisie par NEAR avant, après le changement */
} mh_near_base;

typedef struct {
	bool position;
	double lat, lon;
	int base;		/* rang de la base servie, -1 : aucune */
	bool limite;		/* compte limité : NEAR ne choisit que parmi `permises` */
	const int *permises;	/* rangs, croissants ; empruntés */
	size_t np;
} mh_near_rover;

typedef struct {
	size_t total;		/* rovers sur NEAR */
	size_t change;		/* recevront une autre base (ou une base, s'ils n'en avaient pas) */
	size_t sans_base;	/* plus aucune base après le changement */
	size_t inconnus;	/* effet inconnu : sans position, ou situation actuelle non retrouvée */
	size_t non_retrouves;	/* dont : le calcul ne redonne pas la base servie en ce moment */
	size_t au_dela;		/* parmi ceux qui changent, nouvelle base au-delà de l'alerte */
	double plus_loin_km;	/* plus longue distance à la nouvelle base, 0 si personne ne change */
	double supplement_km;	/* plus grand allongement par rapport à la base servie */
} mh_near_bilan;

/* Refait le choix du caster, « la plus proche ; on ne quitte la base servie que pour une base plus
 * proche de plus de `avance_m` », avant et après. Un rover servi dont la base est retirée sans qu'il
 * lui en reste une autre est compté sans base : le caster cesse l'envoi, connexion ouverte.
 * 0, ou -1 (mémoire). */
NODISCARD int mh_near_simuler(const mh_near_base *b, size_t nb, const mh_near_rover *r, size_t nr, double avance_m, double suite_m,
			      double alerte_km, mh_near_bilan *out);

#define MH_NEAR_DEBUT "# début : bloc NEAR géré par le hub"
#define MH_NEAR_FIN "# fin : bloc NEAR géré par le hub"
#define MH_NEAR_REG "near:reglages"
typedef struct {
	bool actif, km_enregistre;
	double avance; /* zéro si laissée au fichier */
	double km;
} mh_near_reglage;
NODISCARD int mh_near_bloc(const char *s, size_t n, double avance, mh_buf *out);
void mh_near_entete(const char *s, size_t n, bool actif, mh_buf *out);
bool mh_near_valide(double v, bool avance, double origine);
bool mh_near_actif(mh_db *db);
double mh_near_alerte_km(mh_db *db, const mh_config *cfg);
NODISCARD int mh_near_lire(mh_db *db, double origine, mh_near_reglage *r);

/* Mètres au sol entre deux positions (degrés), sur la sphère du caster : le 180e méridien et les pôles
 * ne sont pas des cas à part. */
NODISCARD double mh_near_ecart_m(double lat1, double lon1, double lat2, double lon2);

/* ---- base de données (near_db.c, near_poller.c) ---- */

/* Position donnée par le propriétaire de la base : jamais à plus de cette distance de la 1005 ou 1006
 * reçue. Sans 1005 connue, la base attend hors de NEAR : ligne de base_near retirée avec ce motif, que
 * seul le hub écrit (aucune colonne ajoutée ; un opérateur la rend comme une autre). */
#define MH_NEAR_PROPRIETAIRE_M 500.0
#define MH_NEAR_A_CONFIRMER "position donnée par le propriétaire, à confirmer"

/* Base mise en service automatiquement à sa première position (mh_attente_suivre) : elle attend de même,
 * jusqu'à une heure de verdict « ok » de la surveillance, appuyé par des positions, ou qu'un opérateur la
 * rende, lui donne sa position ou la remette lui-même en service. */
#define MH_NEAR_A_CONTROLER "mise en service automatique, position à contrôler"
#define MH_NEAR_SQL_ATTENTES "('" MH_NEAR_A_CONFIRMER "', '" MH_NEAR_A_CONTROLER "')"

/* Écart entre une position (degrés) et la dernière 1005 ou 1006 plausible reçue de la base, quel que
 * soit son âge. 1 et *m ; 0 : aucune reçue ; -1 : erreur. */
NODISCARD int mh_near_ecart_1005(mh_db *db, const char *mp, double lat, double lon, double *m);
/* De même avec la position de référence du hub, celle que la surveillance contrôle. */
NODISCARD int mh_near_ecart_reference(mh_db *db, const char *mp, double lat, double lon, double *m);

/* Mise en attente d'une base locale (sans effet si elle est déjà retirée ; le contrôle d'une mise en
 * service automatique remplace toutefois une simple confirmation) et levée de cette attente,
 * avec leur ligne au journal, dans la transaction de l'appelant. `acteur` : compte, ou nullptr pour le
 * hub. 1 : la base a changé ; 0 ; -1 : erreur. */
NODISCARD int mh_near_attendre(mh_db *db, const char *mp, const char *motif, const char *acteur);
NODISCARD int mh_near_confirmee(mh_db *db, const char *mp, const char *motif, const char *acteur);

/* mh-poller, chaque minute : rend à NEAR les bases en attente dont la 1005 est à moins de 500 m de la
 * position donnée. La sourcetable est refaite juste après par l'appelant. 0, ou -1. */
NODISCARD int mh_near_confirmer(mh_db *db, char *err, size_t el);

/* Bases retirées de NEAR : marque « no-near » dans la sourcetable `st`, que le réseau soit réservé
 * ou non. 0, ou -1 et la raison. */
NODISCARD int mh_near_marquer(mh_db *db, mh_buf *st, char *err, size_t el);

/* Verdict « ok » de base_watch (alias w) encore suivi et appuyé par des positions. */
#define MH_NEAR_SQL_RECENT "w.updated_at > now() - interval '10 minutes'"
#define MH_NEAR_SQL_APPUYE \
	"(w.verdict = 'ok' AND " MH_NEAR_SQL_RECENT "\n" \
	"  AND CASE WHEN jsonb_typeof(w.evidence->'ppp_n') = 'number' THEN (w.evidence->>'ppp_n')::numeric ELSE 0 END >= 3)"
static_assert(MH_NEAR_SOLUTIONS_MIN == 3);

/* Fin d'un passage de la surveillance. `sures` : bases locales dont l'antenne a sûrement bougé
 * (moved_sure de watch_db.c) ; `controlees` : bases locales dont la position est contrôlée. Retire
 * les premières de NEAR, sauf part anormale du réseau ou NEAR à moitié vidé (alerte, rien n'est
 * retiré) ; remet celles dont le verdict est « ok » depuis une heure, et fait entrer celles qui
 * attendaient ce contrôle depuis leur mise en service automatique, après une heure de positions, si
 * elles sont publiées à 500 m au plus de la référence. *change : la sourcetable est à refaire. 0, ou -1. */
NODISCARD int mh_near_antennes(mh_db *db, char *const *sures, size_t ns, size_t controlees, bool *change, char *err,
			       size_t el);

/* Rovers sur NEAR qui reçoivent encore une base devenue réservée sans y avoir droit : session coupée
 * (mh-poller, après le relevé du caster). Secours seulement : le caster du dépôt quitte lui-même cette
 * base, sans couper ; un caster pas encore mis à jour la garde. Nombre de sessions coupées, ou -1. */
int mh_near_couper_reservees(const mh_config *cfg, mh_db_pool *pool);

#endif
