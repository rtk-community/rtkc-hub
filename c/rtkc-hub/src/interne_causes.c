/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* La cause d'une panne : voir interne_causes.h. */
#include <stdlib.h>
#include <string.h>

#include "interne_causes.h"

#include "mh_common.h"

/* ---- écrire une réponse ---- */

static void preuve(mh_interne_cause *c, mh_interne_preuve p, int64_t n, int64_t sur)
{
	for (size_t i = 0; i < c->n_preuves; i++)
		if (c->preuves[i].code == p)
			return;
	if (c->n_preuves < MH_ITN_PREUVES_MAX) {
		c->preuves[c->n_preuves].code = p;
		c->preuves[c->n_preuves].n = n;
		c->preuves[c->n_preuves++].sur = sur;
	}
}

static void manque(mh_interne_cause *c, mh_interne_manque m)
{
	for (size_t i = 0; i < c->n_manques; i++)
		if (c->manques[i] == m)
			return;
	if (c->n_manques < MH_ITN_MANQUES_MAX)
		c->manques[c->n_manques++] = m;
}

/* Deux indices qui ne mènent pas à la même cause : aucune des deux n'est dite, les deux preuves restent. */
static void proposer(mh_interne_cause *c, mh_interne_quoi q, mh_interne_certitude cert)
{
	if (c->quoi == MH_ITN_Q_AUCUNE) {
		c->quoi = q;
		c->certitude = cert;
	} else if (c->quoi != q) {
		c->quoi = MH_ITN_Q_INDECIDABLE;
		c->certitude = MH_ITN_CERT_AUCUNE;
	} else if (cert > c->certitude) {
		c->certitude = cert;
	}
}

static void conclure(mh_interne_cause *c, mh_interne_quoi q, mh_interne_certitude cert)
{
	c->quoi = q;
	c->certitude = cert;
}

static void indecidable(mh_interne_cause *c)
{
	conclure(c, MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE);
}

static int64_t valeur(mh_interne_nombre n)
{
	return n.la ? n.v : -1;
}

/* ---- une base que le hub ne peut pas suivre jusqu'à sa Station ---- */

/* Le hub l'a retirée du caster : sa source y est refusée, quoi que fasse la Station. */
static bool retiree(const mh_interne_base *b, const mh_interne_mesures *m)
{
	return !b->relayee && m->source_ouverte != MH_ITN_OUI && (b->etat == MH_ITN_E_QUARANTAINE || b->etat == MH_ITN_E_ARCHIVEE);
}

static void cause_retiree(const mh_interne_base *b, mh_interne_cause *c)
{
	*c = (mh_interne_cause){0};
	conclure(c, MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE);
	preuve(c, b->etat == MH_ITN_E_ARCHIVEE ? MH_ITN_PR_ARCHIVEE : MH_ITN_PR_QUARANTAINE, -1, -1);
	if (b->vue_s >= 0)
		preuve(c, MH_ITN_PR_SOURCE_ABSENTE, b->vue_s, -1);
}

/* D'un autre caster : ni cause de Station, ni compte rendu à attendre. Ce que le hub a mesuré reste dit. */
static void sans_station(mh_interne_cause *c)
{
	size_t n = 0;
	for (size_t i = 0; i < c->n_manques; i++)
		if (c->manques[i] != MH_ITN_M_TELEMETRIE && c->manques[i] != MH_ITN_M_TELEMETRIE_VIEILLE)
			c->manques[n++] = c->manques[i];
	c->n_manques = n;
	const mh_interne_cause avant = *c;
	switch (c->quoi) {
	case MH_ITN_Q_STATION:
	case MH_ITN_Q_SORTIE:
	case MH_ITN_Q_RECEPTEUR:
	case MH_ITN_Q_LIAISON:
	case MH_ITN_Q_INDECIDABLE: break;
	case MH_ITN_Q_HORS_TABLE:
		if (c->n_preuves && c->preuves[0].code == MH_ITN_PR_JAMAIS_BRANCHEE)
			break;
		return;
	default: return;
	}
	*c = (mh_interne_cause){0};
	conclure(c, MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE);
	preuve(c, MH_ITN_PR_RELAYEE, -1, -1);
	for (size_t i = 0; i < avant.n_preuves; i++)
		if (avant.preuves[i].code != MH_ITN_PR_JAMAIS_BRANCHEE)
			preuve(c, avant.preuves[i].code, avant.preuves[i].n, avant.preuves[i].sur);
}

/* ---- une base muette ---- */

static void cause_sortie(const mh_interne_mesures *m, const mh_interne_faits_base *f, mh_interne_cause *c)
{
	if (f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_TELEMETRIE_FRAICHE, valeur(m->telemetrie_s), -1);
	else
		preuve(c, MH_ITN_PR_CONTACT, valeur(m->contact_s), -1);
	if (f->v[MH_ITN_B_RECEPTEUR] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_RECEPTEUR_PARLE, -1, -1);
		conclure(c, MH_ITN_Q_SORTIE, MH_ITN_CERT_TRES_PROBABLE);
	} else {
		conclure(c, MH_ITN_Q_SORTIE, MH_ITN_CERT_POSSIBLE);
		manque(c, f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI ? MH_ITN_M_RECEPTEUR : MH_ITN_M_TELEMETRIE);
	}
	if (f->v[MH_ITN_B_SORTIE] == MH_ITN_NON)
		preuve(c, MH_ITN_PR_SORTIE_COUPEE, -1, -1);
	else if (f->v[MH_ITN_B_SORTIE] == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_SORTIE_AILLEURS, -1, -1);
	if (f->v[MH_ITN_B_CHANGEE] == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_CHANGEE, valeur(m->changee_s), -1);
}

/* Le caster ne reçoit plus cette base, et rien de plus large ne l'explique. */
static void cause_muette(const mh_interne_base *b, const mh_interne_mesures *m, const mh_interne_faits_base *f, mh_interne_cause *c)
{
	if (b->vue_s == MH_ITN_JAMAIS && f->v[MH_ITN_B_TELEMETRIE] != MH_ITN_OUI && f->contact != MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_JAMAIS_BRANCHEE, -1, -1);
		conclure(c, MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE);
		return;
	}
	if (b->vue_s >= 0)
		preuve(c, MH_ITN_PR_SOURCE_ABSENTE, b->vue_s, -1);
	bool caster_muet = f->v[MH_ITN_B_SOURCE] == MH_ITN_INCONNU;
	if (f->v[MH_ITN_B_RECEPTEUR] == MH_ITN_NON) {
		preuve(c, MH_ITN_PR_RECEPTEUR_MUET, valeur(m->octet_s), -1);
		preuve(c, MH_ITN_PR_TELEMETRIE_FRAICHE, valeur(m->telemetrie_s), -1);
		conclure(c, MH_ITN_Q_RECEPTEUR, caster_muet ? MH_ITN_CERT_POSSIBLE : MH_ITN_CERT_TRES_PROBABLE);
		return;
	}
	if (f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI || f->contact == MH_ITN_OUI) {
		cause_sortie(m, f, c);
		if (caster_muet) { /* elle émet peut-être de nouveau */
			indecidable(c);
			manque(c, MH_ITN_M_CASTER);
		}
		return;
	}
	if (f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_NON && b->vue_s >= 0) {
		int64_t t = m->telemetrie_s.v, avant = t - b->vue_s; /* deux âges : pas de débordement */
		if (avant <= MH_ITN_SILENCE_ENSEMBLE_S) {
			bool ensemble = avant >= -MH_ITN_SILENCE_ENSEMBLE_S;
			preuve(c, ensemble ? MH_ITN_PR_TELEMETRIE_ARRETEE : MH_ITN_PR_TELEMETRIE_ENSUITE, t, -1);
			conclure(c, MH_ITN_Q_STATION, ensemble ? MH_ITN_CERT_TRES_PROBABLE : MH_ITN_CERT_POSSIBLE);
			manque(c, MH_ITN_M_SUR_PLACE);
			return;
		}
		/* Les comptes rendus s'étaient arrêtés avant : ils ne disent rien de cette coupure. */
	}
	if (f->v[MH_ITN_B_RECONNEXIONS] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_RECONNEXIONS, valeur(m->connexions_1h), -1);
		conclure(c, MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE);
	} else {
		indecidable(c);
	}
	manque(c, m->telemetrie_s.la && f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_INCONNU ? MH_ITN_M_TELEMETRIE_VIEILLE : MH_ITN_M_TELEMETRIE);
}

/* Une base muette, et revenue. */
static void cause_revenue(const mh_interne_mesures *m, const mh_interne_faits_base *f, mh_interne_cause *c)
{
	mh_interne_trois r = f->v[MH_ITN_B_REDEMARREE];
	/* Trop courte pour qu'un compte rendu y manque : elle avait peut-être internet tout du long. */
	bool courte = !m->coupure_debut_s.la || !m->coupure_fin_s.la ||
		      (double)m->coupure_debut_s.v - (double)m->coupure_fin_s.v < (double)MH_ITN_COUPURE_COURTE_S;
	if (r == MH_ITN_INCONNU || (r == MH_ITN_NON && courte)) {
		indecidable(c);
		if (f->v[MH_ITN_B_TELEMETRIE] != MH_ITN_OUI)
			manque(c, MH_ITN_M_TELEMETRIE);
		return;
	}
	conclure(c, MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE);
	c->precision = r == MH_ITN_OUI ? MH_ITN_PREC_REDEMARREE : MH_ITN_PREC_RESEAU;
	preuve(c, r == MH_ITN_OUI ? MH_ITN_PR_REDEMARREE : MH_ITN_PR_PAS_REDEMARREE, valeur(m->marche_s), -1);
}

/* ---- corrections en retard : la liaison d'une base, ou l'horloge du hub ? ---- */

static void preuves_horloge(const mh_interne_entree *e, mh_interne_cause *c)
{
	if (e->mh->decalage_commun == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_DECALAGE_COMMUN, -1, -1);
	if (e->mh->horloge_ok == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_HORLOGE_A_L_HEURE, -1, -1);
	else if (e->mh->horloge_ok == MH_ITN_NON)
		preuve(c, MH_ITN_PR_HORLOGE_PAS_SYNCHRO, -1, -1);
	else
		manque(c, MH_ITN_M_HORLOGE);
}

/* Toutes les bases suivies hors tolérance : avec moins de 3 bases, le hub ne compare pas leurs décalages. */
static bool toutes_en_retard(const mh_interne_entree *e, const mh_interne_causes *o)
{
	size_t k = 0;
	for (size_t i = 0; i < e->nb; i++)
		k += mh_interne_suivie(&e->b[i]) && o->faits[i].v[MH_ITN_B_DATE] == MH_ITN_OUI;
	return k && k >= e->hub->bases_suivies;
}

/* Vrai si l'horloge du hub est en cause, ou peut l'être : la réponse est alors écrite. */
static bool horloge(const mh_interne_entree *e, const mh_interne_causes *o, mh_interne_cause *c)
{
	switch ((mh_interne_trois)o->hub.v[MH_ITN_H_HORLOGE]) {
	case MH_ITN_NON: return false;
	case MH_ITN_OUI: conclure(c, MH_ITN_Q_HORLOGE, MH_ITN_CERT_TRES_PROBABLE); break;
	case MH_ITN_INCONNU:
		if (e->mh->horloge_ok == MH_ITN_NON && toutes_en_retard(e, o))
			conclure(c, MH_ITN_Q_HORLOGE, MH_ITN_CERT_POSSIBLE);
		else
			indecidable(c);
		break;
	}
	preuves_horloge(e, c);
	return true;
}

/* ---- une base reçue, mais mal ---- */

static void cause_flux(const mh_interne_entree *e, const mh_interne_causes *o, size_t i, mh_interne_cause *c)
{
	const mh_interne_mesures *m = &e->m[i];
	const mh_interne_faits_base *f = &o->faits[i];
	bool lente = f->v[MH_ITN_B_LATENCE] == MH_ITN_OUI;
	bool hors_date = f->v[MH_ITN_B_DATE] == MH_ITN_OUI ||
			 (m->reception == MH_ITN_R_RETARD && f->v[MH_ITN_B_RECEPTION] == MH_ITN_NON);
	if (lente)
		preuve(c, MH_ITN_PR_LATENCE, valeur(m->latence_ms), valeur(m->latence_24h_ms));
	if (f->v[MH_ITN_B_RECONNEXIONS] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_RECONNEXIONS, valeur(m->connexions_1h), -1);
		proposer(c, MH_ITN_Q_LIAISON, MH_ITN_CERT_TRES_PROBABLE);
	} else if ((lente || hors_date) && !horloge(e, o, c)) {
		proposer(c, MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE);
	}
}

static void cause_materiel(const mh_interne_mesures *m, const mh_interne_faits_base *f, bool osnma, mh_interne_cause *c)
{
	/* La Station le dit, le hub mesure le contraire : une des deux mesures est fausse. */
	if (f->v[MH_ITN_B_RECEPTEUR] == MH_ITN_NON && f->v[MH_ITN_B_RECEPTION] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_RECEPTEUR_CONTREDIT, valeur(m->octet_s), -1);
		indecidable(c);
		return;
	}
	if (f->v[MH_ITN_B_RECEPTEUR] == MH_ITN_NON) {
		preuve(c, MH_ITN_PR_RECEPTEUR_MUET, valeur(m->octet_s), -1);
		proposer(c, MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_TRES_PROBABLE);
	}
	if (f->v[MH_ITN_B_TRAMES] == MH_ITN_OUI) {
		bool sure = f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI;
		preuve(c, MH_ITN_PR_TRAMES, valeur(m->crc_pm), -1);
		if (sure)
			preuve(c, MH_ITN_PR_TELEMETRIE_FRAICHE, valeur(m->telemetrie_s), -1);
		else
			manque(c, MH_ITN_M_TELEMETRIE);
		proposer(c, MH_ITN_Q_RECEPTEUR, sure ? MH_ITN_CERT_TRES_PROBABLE : MH_ITN_CERT_POSSIBLE);
	}
	if (m->crc_monte) {
		preuve(c, MH_ITN_PR_CRC_STATION, -1, -1);
		proposer(c, MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_POSSIBLE);
	}
	if (f->v[MH_ITN_B_SATELLITES] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_SATELLITES, valeur(m->sats), valeur(m->sats_24h));
		proposer(c, MH_ITN_Q_ANTENNE, MH_ITN_CERT_TRES_PROBABLE);
	}
	if (osnma) {
		preuve(c, MH_ITN_PR_OSNMA, -1, -1);
		proposer(c, MH_ITN_Q_ANTENNE, MH_ITN_CERT_POSSIBLE);
	}
	/* Des époques manquent aussi quand la liaison tombe : cet indice ne parle que s'il est seul. */
	if (f->v[MH_ITN_B_TROUS] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_TROUS, valeur(m->trous_pm), -1);
		if (c->quoi == MH_ITN_Q_AUCUNE)
			proposer(c, MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_POSSIBLE);
	}
}

/* Rien ne se dégage : dire ce que le hub n'a pas pu mesurer. */
static void sans_indice(const mh_interne_entree *e, const mh_interne_faits_base *f, mh_interne_cause *c)
{
	if (c->quoi != MH_ITN_Q_AUCUNE)
		return;
	indecidable(c);
	if (!e->mh->surveillance)
		manque(c, MH_ITN_M_SURVEILLANCE);
	if (f->v[MH_ITN_B_RECEPTION] == MH_ITN_INCONNU && f->v[MH_ITN_B_LATENCE] == MH_ITN_INCONNU)
		manque(c, MH_ITN_M_QUALITE);
	if (f->v[MH_ITN_B_TELEMETRIE] != MH_ITN_OUI)
		manque(c, MH_ITN_M_TELEMETRIE);
}

/* ---- la position d'une base ---- */

typedef struct {
	bool materiel, flux, silence, position; /* domaines des alertes du dossier */
	bool osnma, latence, reseau, crc;	/* sortes qui parlent même quand la mesure manque */
	bool contredite, sure, annoncee;	/* position : calculs qui se contredisent ; la base elle-même ; 1005 */
} sortes;

static void cause_position(const mh_interne_mesures *m, const mh_interne_faits_base *f, const sortes *s, mh_interne_cause *c)
{
	if (f->v[MH_ITN_B_CHANGEE] == MH_ITN_OUI)
		preuve(c, MH_ITN_PR_CHANGEE, valeur(m->changee_s), -1);
	if (f->v[MH_ITN_B_POSITION] == MH_ITN_OUI) {
		preuve(c, MH_ITN_PR_POSITION, valeur(m->ecart_h_mm), m->ecart_v_mm.v);
		conclure(c, MH_ITN_Q_POSITION, MH_ITN_CERT_TRES_PROBABLE);
		return;
	}
	if (s->contredite) {
		preuve(c, MH_ITN_PR_POSITION_CONTREDITE, -1, -1);
		indecidable(c);
		return;
	}
	if (f->v[MH_ITN_B_POSITION_DITE] == MH_ITN_OUI || s->annoncee) {
		preuve(c, MH_ITN_PR_POSITION_DITE, valeur(m->ecart_1005_mm), -1);
		conclure(c, MH_ITN_Q_POSITION, MH_ITN_CERT_POSSIBLE);
	} else if (f->v[MH_ITN_B_POSITION] == MH_ITN_NON) {
		preuve(c, MH_ITN_PR_POSITION_BONNE, valeur(m->ecart_h_mm), m->ecart_v_mm.v);
		indecidable(c);
		return;
	} else if (s->sure) {
		conclure(c, MH_ITN_Q_POSITION, MH_ITN_CERT_POSSIBLE);
	} else {
		preuve(c, MH_ITN_PR_LAQUELLE, -1, -1);
		indecidable(c);
	}
	if (f->v[MH_ITN_B_POSITION] == MH_ITN_INCONNU)
		manque(c, MH_ITN_M_POSITION);
}

/* ---- un dossier ---- */

static bool forme(const mh_interne_regle *r, const char *f)
{
	return !strcmp(r->forme, f);
}

static size_t rang_base(const mh_interne_entree *e, const size_t *ordre, const char *nom);

/* Une alerte de la machine du hub ou d'un calcul : sa sorte suffit. */
static void cause_par_sorte(const mh_interne_regle *r, mh_interne_quoi *q, mh_interne_certitude *cert)
{
	static const char *const AILLEURS[] = {"host:backup:offsite", "dns-repartition:*", "transform:*", "service:probe:*",
					       "vbs:probe:silent:*"};
	*q = r->famille == MH_ITN_F_SERVEUR ? MH_ITN_Q_SERVICE_HUB : MH_ITN_Q_CORRECTIONS;
	*cert = MH_ITN_CERT_TRES_PROBABLE;
	for (size_t i = 0; i < sizeof AILLEURS / sizeof *AILLEURS; i++)
		if (forme(r, AILLEURS[i])) {
			*q = MH_ITN_Q_HORS_TABLE;
			*cert = MH_ITN_CERT_AUCUNE;
		}
	if (forme(r, "host:agent")) /* l'agent seul est peut-être arrêté, ou toute la machine va mal */
		*cert = MH_ITN_CERT_POSSIBLE;
	if (forme(r, "host:container:caster")) {
		*q = MH_ITN_Q_CASTER;
		*cert = MH_ITN_CERT_POSSIBLE;
	}
}

static void cause_commune(const mh_interne_entree *e, const mh_interne_causes *o, const size_t *ordre,
			  const mh_interne_dossier *d, mh_interne_cause *c)
{
	mh_interne_lien cible = MH_ITN_L_SEULE;
	size_t ecartees = 0, relayees = 0;
	for (size_t k = 0; k < d->n_alertes; k++) {
		const mh_interne_regle *r = mh_interne_regle_de(e->a[d->alertes[k]].cle);
		if (r->lien == MH_ITN_L_COMMUNE)
			cible = r->cible;
	}
	for (size_t k = 0; k < d->n_bases; k++) {
		size_t b = rang_base(e, ordre, d->bases[k]);
		ecartees += b < e->nb && o->faits[b].v[MH_ITN_B_POSITION] == MH_ITN_OUI;
		relayees += b < e->nb && e->b[b].relayee;
	}
	preuve(c, MH_ITN_PR_COMMUNE, (int64_t)d->n_bases, e->hub->bases_suivies);
	if (cible == MH_ITN_L_POSITION) {
		/* Des antennes ne bougent pas ensemble : ce sont les corrections, ou le repère. */
		conclure(c, MH_ITN_Q_CORRECTIONS, ecartees >= 2 ? MH_ITN_CERT_TRES_PROBABLE : MH_ITN_CERT_POSSIBLE);
		if (ecartees < 2)
			manque(c, MH_ITN_M_POSITION);
		return;
	}
	if (cible == MH_ITN_L_SILENCE) {
		conclure(c, MH_ITN_Q_GROUPE, MH_ITN_CERT_POSSIBLE);
		if (d->n_bases && relayees == d->n_bases) { /* leur caster, pas le courant ni internet */
			conclure(c, MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE);
			sans_station(c);
		}
		return;
	}
	if (cible == MH_ITN_L_FLUX && horloge(e, o, c))
		return;
	if (cible == MH_ITN_L_FLUX)
		preuves_horloge(e, c);
	indecidable(c);
	manque(c, MH_ITN_M_VOISINES);
}

/* Rend le rang de la base du dossier, ou e->nb. */
static size_t cause_simple(const mh_interne_entree *e, const mh_interne_causes *o, const size_t *ordre,
			   const mh_interne_dossier *d, mh_interne_cause *c)
{
	sortes s = {0};
	size_t base = e->nb, ppp = 0, autres = 0;
	for (size_t k = 0; k < d->n_alertes; k++) {
		const mh_interne_alerte *a = &e->a[d->alertes[k]];
		const mh_interne_regle *r = mh_interne_regle_de(a->cle);
		/* Refermée dans un dossier encore ouvert : elle ne dit plus rien de maintenant. */
		if (!d->revenu && a->fermee_s != MH_ITN_ABSENT)
			continue;
		if (r->famille == MH_ITN_F_SERVEUR || r->famille == MH_ITN_F_CORRECTIONS) {
			mh_interne_quoi q;
			mh_interne_certitude cert;
			cause_par_sorte(r, &q, &cert);
			ppp += forme(r, "ppp:silent:*");
			autres++;
			/* Une machine et son caster, deux services : le plus précis des deux dits ensemble. */
			if (c->quoi == MH_ITN_Q_AUCUNE || cert > c->certitude)
				conclure(c, q, cert);
			continue;
		}
		if (a->base && *a->base && base == e->nb)
			base = rang_base(e, ordre, a->base);
		s.silence |= r->lien == MH_ITN_L_SILENCE;
		s.flux |= r->lien == MH_ITN_L_FLUX;
		s.materiel |= r->lien == MH_ITN_L_MATERIEL;
		s.position |= r->lien == MH_ITN_L_POSITION && !forme(r, "adoption:*");
		s.osnma |= forme(r, "osnma:*");
		s.latence |= forme(r, "qc:latency:*");
		s.reseau |= forme(r, "watch:network:*");
		s.crc |= forme(r, "qc:crc:*");
		s.contredite |= forme(r, "hybrid:inconsistent:*");
		s.annoncee |= forme(r, "qc:position:*");
		s.sure |= r->lien == MH_ITN_L_POSITION && !forme(r, "adoption:*") && !forme(r, "rtk:motion:*") &&
			  !forme(r, "hybrid:inconsistent:*");
		if (forme(r, "rtk:motion:*")) {
			const char *q = json_string_value(json_object_get(a->donnees, "culprit"));
			s.sure |= q && !strcmp(q, "base");
		}
		if (r->lien == MH_ITN_L_ANTENNES) {
			conclure(c, MH_ITN_Q_CORRECTIONS, MH_ITN_CERT_POSSIBLE);
			manque(c, MH_ITN_M_POSITION);
		}
	}
	if (!d->revenu && base < e->nb && (s.silence || s.flux || s.materiel) && retiree(&e->b[base], &e->m[base])) {
		cause_retiree(&e->b[base], c);
		return base;
	}
	if (s.silence && base < e->nb) {
		/* Elle se tait : ce que ses mesures d'avant disaient du reste ne compte plus. */
		*c = (mh_interne_cause){0};
		if (d->revenu)
			cause_revenue(&e->m[base], &o->faits[base], c);
		else if (o->faits[base].v[MH_ITN_B_SOURCE] == MH_ITN_OUI) {
			preuve(c, MH_ITN_PR_SOURCE_PRESENTE, -1, -1);
			cause_materiel(&e->m[base], &o->faits[base], s.osnma, c);
			cause_flux(e, o, base, c);
			sans_indice(e, &o->faits[base], c);
		} else {
			cause_muette(&e->b[base], &e->m[base], &o->faits[base], c);
		}
		return base;
	}
	if (autres) {
		/* Un seul calcul PPP arrêté : peut-être cette base, pas les corrections. */
		if (c->quoi == MH_ITN_Q_CORRECTIONS && ppp == autres && ppp < 2)
			c->certitude = MH_ITN_CERT_POSSIBLE;
		return base;
	}
	if (c->quoi != MH_ITN_Q_AUCUNE)
		return base;
	if (!s.silence && !s.flux && !s.materiel && !s.position) {
		conclure(c, d->famille == MH_ITN_F_MUETTE || d->famille == MH_ITN_F_FLUX || (d->famille == MH_ITN_F_MATERIEL && !d->n_bases)
				    ? MH_ITN_Q_INDECIDABLE
				    : MH_ITN_Q_HORS_TABLE,
			 MH_ITN_CERT_AUCUNE);
		return base;
	}
	if (d->revenu || base == e->nb) { /* les mesures d'alors ne sont plus là */
		indecidable(c);
		return base;
	}
	const mh_interne_mesures *m = &e->m[base];
	const mh_interne_faits_base *f = &o->faits[base];
	if (s.position) {
		cause_position(m, f, &s, c);
		return base;
	}
	cause_materiel(m, f, s.osnma, c);
	if (c->quoi != MH_ITN_Q_INDECIDABLE)
		cause_flux(e, o, base, c);
	/* La mesure manque, l'alerte est là : elle dit au moins de quel côté chercher. */
	if (c->quoi == MH_ITN_Q_AUCUNE && s.crc && f->v[MH_ITN_B_TRAMES] == MH_ITN_INCONNU)
		proposer(c, MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_POSSIBLE);
	if (c->quoi == MH_ITN_Q_AUCUNE && (s.reseau || s.latence) && f->v[MH_ITN_B_LATENCE] == MH_ITN_INCONNU && !horloge(e, o, c))
		proposer(c, MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE);
	sans_indice(e, f, c);
	return base;
}

typedef struct {
	size_t apres, arretees;
} comptes_groupe;

static void compter_station(const mh_interne_entree *e, size_t i, comptes_groupe *g)
{
	if (i >= e->nb || e->b[i].vue_s < 0 || !e->m[i].telemetrie_s.la)
		return;
	int64_t ecart = e->m[i].telemetrie_s.v - e->b[i].vue_s;
	if (ecart < 0)
		g->apres++;
	else if (ecart <= MH_ITN_SILENCE_ENSEMBLE_S)
		g->arretees++;
}

static void cause_groupe(const mh_interne_entree *e, size_t n, comptes_groupe g, mh_interne_cause *c)
{
	size_t total = mh_interne_locales(e->hub);
	bool ensemble = n < total && g.arretees > n / 2 && !g.apres;
	conclure(c, MH_ITN_Q_GROUPE, ensemble ? MH_ITN_CERT_TRES_PROBABLE : MH_ITN_CERT_POSSIBLE);
	preuve(c, MH_ITN_PR_GROUPE, (int64_t)n, (int64_t)total);
	if (g.apres)
		preuve(c, MH_ITN_PR_STATIONS_JOIGNABLES, (int64_t)g.apres, (int64_t)n);
}

static void cause_dossier(const mh_interne_entree *e, const mh_interne_causes *o, const size_t *ordre,
			  const mh_interne_dossier *d, mh_interne_cause *c)
{
	switch (d->sorte) {
	case MH_ITN_S_INCONNUE:
	case MH_ITN_S_SECURITE: conclure(c, MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE); return;
	case MH_ITN_S_ANNONCE:
		indecidable(c);
		preuve(c, MH_ITN_PR_ANNONCE, -1, -1);
		return;
	case MH_ITN_S_DEMARRAGE:
		conclure(c, MH_ITN_Q_HUB_REDEMARRE, MH_ITN_CERT_TRES_PROBABLE);
		preuve(c, MH_ITN_PR_HUB_DEMARRE, e->hub->demarre_s >= 0 ? e->hub->demarre_s : -1, -1);
		return;
	case MH_ITN_S_CASTER:
		conclure(c, MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE);
		preuve(c, MH_ITN_PR_CASTER, -1, -1);
		if (!d->revenu && o->hub.v[MH_ITN_H_CASTER] == MH_ITN_NON)
			preuve(c, MH_ITN_PR_REBRANCHEMENT, -1, -1);
		else if (!d->revenu && o->hub.v[MH_ITN_H_QC] == MH_ITN_OUI)
			preuve(c, MH_ITN_PR_QC_RECOIT, -1, -1);
		return;
	case MH_ITN_S_GROUPE: {
		comptes_groupe g = {0};
		for (size_t k = 0; k < d->n_bases; k++)
			compter_station(e, rang_base(e, ordre, d->bases[k]), &g);
		cause_groupe(e, d->n_bases, g, c);
		return;
	}
	case MH_ITN_S_COMMUNE: cause_commune(e, o, ordre, d, c); return;
	case MH_ITN_S_SIMPLE: {
		size_t b = cause_simple(e, o, ordre, d, c);
		if (b < e->nb && e->b[b].relayee && d->famille != MH_ITN_F_POSITION)
			sans_station(c);
		return;
	}
	case MH_ITN_SORTES: break;
	}
}

/* ---- une base, sans regarder ses alertes ---- */

static void cause_seule(const mh_interne_entree *e, const mh_interne_causes *o, size_t i, comptes_groupe g, mh_interne_cause *c)
{
	const mh_interne_base *b = &e->b[i];
	const mh_interne_mesures *m = &e->m[i];
	const mh_interne_faits_base *f = &o->faits[i];
	if (m->vue_future) {
		conclure(c, MH_ITN_Q_HORLOGE, MH_ITN_CERT_POSSIBLE);
		preuve(c, MH_ITN_PR_DATE_FUTURE, -1, -1);
		return;
	}
	if (retiree(b, m)) { /* le caster ou les autres bases n'y changent rien */
		cause_retiree(b, c);
		return;
	}
	if (m->source_ouverte != MH_ITN_OUI && o->hub.v[MH_ITN_H_CASTER] == MH_ITN_OUI) {
		conclure(c, MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE);
		preuve(c, MH_ITN_PR_CASTER, -1, -1);
		if (o->hub.v[MH_ITN_H_QC] == MH_ITN_OUI)
			preuve(c, MH_ITN_PR_QC_RECOIT, -1, -1);
		return;
	}
	if (m->source_ouverte == MH_ITN_NON) {
		if (o->hub.panne_s > 0 && b->vue_s >= o->hub.retour_s &&
		    b->vue_s - MH_ITN_CASTER_S <= o->hub.panne_s) {
			conclure(c, MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE);
			preuve(c, MH_ITN_PR_REBRANCHEMENT, -1, -1);
			return;
		}
		/* Muette avant l'arrêt du hub : ce n'est pas son démarrage. */
		if (o->hub.v[MH_ITN_H_DEMARRE] == MH_ITN_OUI && b->vue_s >= e->hub->demarre_s &&
		    b->vue_s - e->hub->demarre_s <= MH_ITN_ENSEMBLE_S) {
			conclure(c, MH_ITN_Q_HUB_REDEMARRE, MH_ITN_CERT_TRES_PROBABLE);
			preuve(c, MH_ITN_PR_HUB_DEMARRE, e->hub->demarre_s, -1);
		} else if (o->hub.v[MH_ITN_H_GROUPE] == MH_ITN_OUI && mh_interne_suivie(b) && !b->relayee &&
			   b->vue_s >= o->hub.groupe_de && b->vue_s <= o->hub.groupe_a) {
			cause_groupe(e, o->hub.groupe, g, c);
		} else {
			cause_muette(b, m, f, c);
		}
		return;
	}
	if (f->v[MH_ITN_B_RECEPTION] == MH_ITN_OUI && !m->crc_monte)
		return;
	if (f->v[MH_ITN_B_RECEPTION] != MH_ITN_NON && f->v[MH_ITN_B_RECEPTEUR] != MH_ITN_NON && !m->crc_monte)
		return;
	if (m->reception == MH_ITN_R_FIGE)
		preuve(c, MH_ITN_PR_FIGE, -1, -1);
	cause_materiel(m, f, false, c);
	if (c->quoi != MH_ITN_Q_INDECIDABLE)
		cause_flux(e, o, i, c);
	sans_indice(e, f, c);
}

/* ---- vrai sans alerte ---- */

static void sans_alerte(const mh_interne_entree *e, mh_interne_causes *o)
{
	size_t decalees = 0, muettes = 0, futures = 0;
	int64_t jeune = INT64_MAX, vieux = 0;
	bool dite = false, fraiche = false;
	for (size_t i = 0; i < e->d->n_ouverts; i++)
		dite |= o->dossiers[i].quoi == MH_ITN_Q_HORLOGE;
	for (size_t i = 0; i < e->nb; i++) {
		const mh_interne_mesures *m = &e->m[i];
		futures += m->vue_future;
		decalees += mh_interne_suivie(&e->b[i]) && o->faits[i].v[MH_ITN_B_DATE] == MH_ITN_OUI;
		fraiche |= o->faits[i].v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI;
		/* La base diffuse toujours, sa Station n'envoie plus de compte rendu depuis aujourd'hui. */
		if (o->faits[i].v[MH_ITN_B_TELEMETRIE] != MH_ITN_NON || m->source_ouverte != MH_ITN_OUI ||
		    m->telemetrie_s.v >= MH_ITN_EPISODE_S)
			continue;
		muettes++;
		jeune = m->telemetrie_s.v < jeune ? m->telemetrie_s.v : jeune;
		vieux = m->telemetrie_s.v > vieux ? m->telemetrie_s.v : vieux;
	}
	if (futures) {
		mh_interne_sans_alerte *x = &o->sans_alerte[o->n_sans_alerte++];
		x->bases = futures;
		conclure(&x->cause, MH_ITN_Q_HORLOGE, MH_ITN_CERT_POSSIBLE);
		preuve(&x->cause, MH_ITN_PR_DATE_FUTURE, -1, -1);
	} else if (o->hub.v[MH_ITN_H_HORLOGE] == MH_ITN_OUI && decalees >= 3 && !dite) {
		mh_interne_sans_alerte *x = &o->sans_alerte[o->n_sans_alerte++];
		x->bases = decalees;
		conclure(&x->cause, MH_ITN_Q_HORLOGE, MH_ITN_CERT_TRES_PROBABLE);
		preuves_horloge(e, &x->cause);
	}
	if (muettes >= 3 && !fraiche && vieux - jeune <= MH_ITN_ENSEMBLE_S) {
		mh_interne_sans_alerte *x = &o->sans_alerte[o->n_sans_alerte++];
		x->bases = muettes;
		conclure(&x->cause, MH_ITN_Q_SERVICE_HUB, MH_ITN_CERT_POSSIBLE);
		preuve(&x->cause, MH_ITN_PR_TELEMETRIES_ENSEMBLE, (int64_t)muettes, jeune);
	}
}

/* ---- tout ---- */

typedef struct {
	const char *nom;
	size_t rang;
} nomme;

static int par_nom(const void *a, const void *b)
{
	return strcmp(((const nomme *)a)->nom, ((const nomme *)b)->nom);
}

/* `ordre` : rangs des bases par ordre alphabétique. e->nb si elle n'y est pas. */
static size_t rang_base(const mh_interne_entree *e, const size_t *ordre, const char *nom)
{
	size_t de = 0, a = e->nb;
	while (de < a) {
		size_t k = de + (a - de) / 2;
		int x = strcmp(e->b[ordre[k]].nom, nom);
		if (!x)
			return ordre[k];
		if (x < 0)
			de = k + 1;
		else
			a = k;
	}
	return e->nb;
}

static size_t *ranger_noms(const mh_interne_entree *e)
{
	size_t *ordre = calloc(e->nb + 1, sizeof *ordre);
	nomme *v = ordre ? calloc(e->nb + 1, sizeof *v) : nullptr;
	if (!v) {
		free(ordre);
		return nullptr;
	}
	for (size_t i = 0; i < e->nb; i++)
		v[i] = (nomme){e->b[i].nom, i};
	if (e->nb)
		qsort(v, e->nb, sizeof *v, par_nom);
	for (size_t i = 0; i < e->nb; i++)
		ordre[i] = v[i].rang;
	free(v);
	return ordre;
}

/* Les dossiers ouverts de chaque base, d'après leurs propres alertes : la liste d'une panne commune cite aussi des
 * bases guéries depuis. */
static int relier(const mh_interne_entree *e, const size_t *ordre, mh_interne_causes *o)
{
	const mh_interne_dossiers *d = e->d;
	size_t *dernier = calloc(e->nb + 1, sizeof *dernier);
	o->deb = calloc(e->nb + 2, sizeof *o->deb);
	o->v = calloc(e->n + 1, sizeof *o->v);
	if (!dernier || !o->deb || !o->v) {
		free(dernier);
		return -1;
	}
	for (int tour = 0; tour < 2; tour++) { /* compter, puis écrire */
		memset(dernier, 0, (e->nb + 1) * sizeof *dernier);
		for (size_t i = 0; i < d->n_ouverts; i++)
			for (size_t k = 0; k < d->v[i].n_alertes; k++) {
				const mh_interne_alerte *a = &e->a[d->v[i].alertes[k]];
				size_t b = a->base && *a->base && a->fermee_s == MH_ITN_ABSENT ? rang_base(e, ordre, a->base) : e->nb;
				if (b == e->nb || dernier[b] == i + 1)
					continue;
				dernier[b] = i + 1;
				if (tour)
					o->v[o->deb[b + 1]++] = i;
				else
					o->deb[b + 2]++;
			}
		if (!tour)
			for (size_t b = 2; b < e->nb + 2; b++)
				o->deb[b] += o->deb[b - 1];
	}
	free(dernier);
	return 0;
}

int mh_interne_chercher(const mh_interne_entree *e, mh_interne_causes *out)
{
	*out = (mh_interne_causes){0};
	size_t *ordre = ranger_noms(e);
	out->faits = calloc(e->nb + 1, sizeof *out->faits);
	out->dossiers = calloc(e->d->n + 1, sizeof *out->dossiers);
	out->seules = calloc(e->nb + 1, sizeof *out->seules);
	if (!ordre || !out->faits || !out->dossiers || !out->seules || relier(e, ordre, out) != 0 ||
	    mh_interne_faits_du_hub(e->a, e->n, e->b, e->m, e->nb, e->hub, e->mh, &out->hub) != 0) {
		free(ordre);
		mh_interne_causes_free(out);
		return -1;
	}
	for (size_t i = 0; i < e->nb; i++)
		mh_interne_faits_de_base(&e->b[i], &e->m[i], &out->faits[i]);
	comptes_groupe g = {0};
	for (size_t i = 0; i < e->nb; i++)
		if (mh_interne_suivie(&e->b[i]) && e->b[i].etat != MH_ITN_E_QUARANTAINE && !e->b[i].relayee &&
		    e->m[i].source_ouverte == MH_ITN_NON && e->b[i].vue_s >= out->hub.groupe_de && e->b[i].vue_s <= out->hub.groupe_a)
			compter_station(e, i, &g);
	for (size_t i = 0; i < e->nb; i++) {
		cause_seule(e, out, i, g, &out->seules[i]);
		if (e->b[i].relayee)
			sans_station(&out->seules[i]);
	}
	for (size_t i = 0; i < e->d->n; i++)
		cause_dossier(e, out, ordre, &e->d->v[i], &out->dossiers[i]);
	sans_alerte(e, out);
	free(ordre);
	return 0;
}

void mh_interne_causes_free(mh_interne_causes *c)
{
	free(c->faits);
	free(c->dossiers);
	free(c->seules);
	free(c->deb);
	free(c->v);
	*c = (mh_interne_causes){0};
}

/* Une demande ou une sauvegarde n'est pas la cause d'une panne ; une base jamais branchée, d'un autre caster ou retirée
 * par le hub est à dire. */
static bool a_dire(const mh_interne_cause *c)
{
	if (c->quoi != MH_ITN_Q_HORS_TABLE)
		return c->quoi != MH_ITN_Q_AUCUNE;
	mh_interne_preuve p = c->n_preuves ? c->preuves[0].code : MH_ITN_PREUVES;
	return p == MH_ITN_PR_JAMAIS_BRANCHEE || p == MH_ITN_PR_RELAYEE || p == MH_ITN_PR_QUARANTAINE || p == MH_ITN_PR_ARCHIVEE;
}

size_t mh_interne_causes_de_base(const mh_interne_entree *e, const mh_interne_causes *c, size_t base,
				 const mh_interne_cause **out, size_t max)
{
	size_t n = 0;
	bool flux = false;
	for (size_t k = c->deb[base]; k < c->deb[base + 1]; k++)
		flux |= e->d->v[c->v[k]].famille != MH_ITN_F_POSITION && a_dire(&c->dossiers[c->v[k]]);
	/* Muette depuis un instant, aucune alerte encore : ses mesures parlent en premier. */
	if (!flux && a_dire(&c->seules[base]) && n < max)
		out[n++] = &c->seules[base];
	for (size_t k = c->deb[base]; k < c->deb[base + 1] && n < max; k++)
		if (a_dire(&c->dossiers[c->v[k]]))
			out[n++] = &c->dossiers[c->v[k]];
	return n;
}

/* ---- en JSON ---- */

json_t *mh_interne_cause_json(const mh_interne_cause *c, bool a_soi)
{
	json_t *preuves = json_array(), *manques = json_array();
	for (size_t i = 0; i < c->n_preuves; i++) {
		mh_interne_preuve p = c->preuves[i].code;
		bool tu = a_soi && (p == MH_ITN_PR_GROUPE || p == MH_ITN_PR_STATIONS_JOIGNABLES || p == MH_ITN_PR_COMMUNE);
		json_array_append_new(preuves, json_pack("{s:s, s:I, s:I}", "code", mh_interne_preuve_str(p), "n",
							 (json_int_t)(tu ? -1 : c->preuves[i].n), "sur",
							 (json_int_t)(tu ? -1 : c->preuves[i].sur)));
	}
	for (size_t i = 0; i < c->n_manques; i++)
		json_array_append_new(manques, json_string(mh_interne_manque_str(c->manques[i])));
	return json_pack("{s:s, s:s, s:s?, s:o, s:o}", "cause", mh_interne_quoi_str(c->quoi), "certitude",
			 mh_interne_certitude_str(c->certitude), "precision", mh_interne_precision_str(c->precision), "preuves",
			 preuves, "manque", manques);
}

json_t *mh_interne_base_json(const mh_interne_entree *e, const mh_interne_causes *c, size_t base, bool a_soi)
{
	const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
	mh_interne_point t[4];
	mh_interne_constat k = mh_interne_constater(&e->b[base], &e->m[base], &c->faits[base], e->hub, &c->hub, t);
	size_t n = mh_interne_causes_de_base(e, c, base, v, MH_ITN_CAUSES_BASE);
	json_t *causes = json_array();
	for (size_t i = 0; i < n; i++)
		json_array_append_new(causes, mh_interne_cause_json(v[i], a_soi));
	int64_t age = e->m[base].reception_s.la ? e->m[base].reception_s.v : MH_ITN_FRAIS_S;
	return json_pack("{s:s, s:s, s:[s, s, s, s], s:I, s:o}", "mountpoint", e->b[base].nom, "constat",
			 mh_interne_constat_str(k), "trajet", mh_interne_point_str(t[0]), mh_interne_point_str(t[1]),
			 mh_interne_point_str(t[2]), mh_interne_point_str(t[3]), "valable_s",
			 (json_int_t)(age < MH_ITN_FRAIS_S ? MH_ITN_FRAIS_S - age : -1), "causes", causes);
}

/* ---- codes ---- */

const char *mh_interne_quoi_str(mh_interne_quoi q)
{
	static const char *const T[MH_ITN_CAUSES] = {
		"aucune", "indecidable", "hors_table", "hub_redemarre", "caster_non_joint", "service_hub", "panne_groupe",
		"station_coupee", "sortie_ntrip", "recepteur_cable", "liaison_instable", "antenne_signal", "position", "horloge",
		"corrections_calculees"};
	return (unsigned)q < MH_ITN_CAUSES ? T[q] : "?";
}

const char *mh_interne_certitude_str(mh_interne_certitude c)
{
	static const char *const T[MH_ITN_CERTITUDES] = {"aucune", "possible", "tres_probable"};
	return (unsigned)c < MH_ITN_CERTITUDES ? T[c] : "?";
}

const char *mh_interne_precision_str(mh_interne_precision p)
{
	static const char *const T[MH_ITN_PRECISIONS] = {nullptr, "station_redemarree", "reseau_ou_logiciel"};
	return (unsigned)p < MH_ITN_PRECISIONS ? T[p] : "?";
}

const char *mh_interne_preuve_str(mh_interne_preuve p)
{
	static const char *const T[MH_ITN_PREUVES] = {
		"source_absente", "jamais_branchee", "relayee", "quarantaine", "archivee", "source_presente",
		"telemetrie_arretee", "telemetrie_ensuite", "telemetrie_fraiche", "contact",
		"recepteur_muet", "recepteur_parle", "recepteur_contredit", "sortie_coupee",
		"sortie_ailleurs", "changee", "reconnexions", "latence", "trames", "crc_station", "trous", "satellites", "osnma",
		"fige", "position", "position_bonne", "position_contredite", "position_dite", "laquelle", "groupe", "commune",
		"annonce", "caster", "qc_recoit", "hub_demarre", "decalage_commun", "horloge_a_l_heure", "horloge_pas_synchro",
		"telemetries_ensemble", "redemarree", "pas_redemarree", "stations_joignables", "rebranchement", "date_future"};
	return (unsigned)p < MH_ITN_PREUVES ? T[p] : "?";
}

const char *mh_interne_manque_str(mh_interne_manque m)
{
	static const char *const T[MH_ITN_MANQUES] = {"telemetrie", "telemetrie_vieille", "recepteur", "sur_place", "horloge",
						      "position",   "qualite",		  "surveillance", "caster",  "voisines"};
	return (unsigned)m < MH_ITN_MANQUES ? T[m] : "?";
}
