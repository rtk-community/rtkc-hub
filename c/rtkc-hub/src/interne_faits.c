/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Des mesures aux faits : voir interne_faits.h et le protocole, § 5. */
#include <stdlib.h>
#include <string.h>

#include "interne_faits.h"

#include "mh_common.h"

static mh_interne_trois trois(bool la, bool oui)
{
	return !la ? MH_ITN_INCONNU : oui ? MH_ITN_OUI : MH_ITN_NON;
}

/* |v| > borne, sans déborder sur INT64_MIN. */
static bool loin(int64_t v, int64_t borne)
{
	return v > borne || v < -borne;
}

bool mh_interne_suivie(const mh_interne_base *b)
{
	return b->etat == MH_ITN_E_ACTIVE || b->etat == MH_ITN_E_DEGRADEE || b->etat == MH_ITN_E_QUARANTAINE;
}

/* Dit après la coupure ? Un compte rendu parti avant ne dit rien de l'état présent. */
static bool apres_coupure(const mh_interne_base *b, const mh_interne_mesures *m, int64_t age)
{
	return m->source_ouverte != MH_ITN_NON || b->vue_s < 0 || age < b->vue_s;
}

void mh_interne_faits_de_base(const mh_interne_base *b, const mh_interne_mesures *m, mh_interne_faits_base *f)
{
	*f = (mh_interne_faits_base){0};
	bool frais = m->reception_s.la && m->reception_s.v < MH_ITN_FRAIS_S;
	mh_interne_trois recu = MH_ITN_INCONNU;
	if (frais && (m->reception == MH_ITN_R_OK || m->reception == MH_ITN_R_IRREGULIER))
		recu = MH_ITN_OUI;
	else if (frais && m->reception >= MH_ITN_R_FIGE && m->reception <= MH_ITN_R_INVALIDE)
		recu = MH_ITN_NON;
	mh_interne_trois tele = trois(m->telemetrie_s.la, m->telemetrie_s.v < MH_ITN_TELEMETRIE_S);
	if (tele == MH_ITN_OUI && !apres_coupure(b, m, m->telemetrie_s.v))
		tele = MH_ITN_INCONNU;
	bool rendu = tele == MH_ITN_OUI;
	mh_interne_trois pos = MH_ITN_INCONNU;
	if (m->solutions.la && m->solutions.v >= 3 && m->ecart_h_mm.la && m->ecart_v_mm.la && m->part_pm.la) {
		bool ecartee = loin(m->ecart_h_mm.v, MH_ITN_ECART_MM) || loin(m->ecart_v_mm.v, MH_ITN_ECART_MM);
		if (ecartee == (m->part_pm.v >= 800))
			pos = ecartee ? MH_ITN_OUI : MH_ITN_NON;
	}
	bool lent = m->latence_ms.v > 2000 || (m->latence_24h_ms.la && m->latence_24h_ms.v > 0 && m->latence_ms.v > 500 &&
					       (double)m->latence_ms.v > 3.0 * (double)m->latence_24h_ms.v);
	const mh_interne_trois v[MH_ITN_B_FAITS] = {
		[MH_ITN_B_SOURCE] = m->source_ouverte,
		[MH_ITN_B_RECEPTION] = recu,
		[MH_ITN_B_TELEMETRIE] = tele,
		[MH_ITN_B_RECEPTEUR] = trois(rendu && m->octet_s.la, m->octet_s.v < MH_ITN_OCTET_S),
		[MH_ITN_B_SORTIE] = rendu ? m->sortie : MH_ITN_INCONNU,
		[MH_ITN_B_RECONNEXIONS] = trois(m->connexions_1h.la, m->connexions_1h.v >= 4),
		[MH_ITN_B_LATENCE] = trois(m->latence_ms.la, lent),
		[MH_ITN_B_TRAMES] = trois(m->crc_pm.la, m->crc_pm.v >= 10),
		[MH_ITN_B_TROUS] = trois(m->trous_pm.la, m->trous_pm.v >= 200),
		[MH_ITN_B_SATELLITES] = trois(m->sats.la && m->sats_24h.la && m->sats_24h.v >= 8,
					      10.0 * (double)m->sats.v < 6.0 * (double)m->sats_24h.v),
		[MH_ITN_B_POSITION] = pos,
		[MH_ITN_B_POSITION_DITE] = trois(m->ecart_1005_mm.la, m->ecart_1005_mm.v > 500),
		[MH_ITN_B_DATE] = trois(frais && m->decalage_ms.la, m->decalage_ms.v < -1500 || m->decalage_ms.v > 3000),
		[MH_ITN_B_CHANGEE] = trois(true, m->changee_s.la && m->changee_s.v < 86400),
		[MH_ITN_B_REDEMARREE] = trois(rendu && m->marche_s.la && m->coupure_debut_s.la, m->marche_s.v < m->coupure_debut_s.v),
	};
	for (size_t i = 0; i < MH_ITN_B_FAITS; i++)
		f->v[i] = (uint8_t)v[i];
	f->contact = m->contact_s.la && m->contact_s.v < MH_ITN_TELEMETRIE_S && apres_coupure(b, m, m->contact_s.v) ? MH_ITN_OUI
															: MH_ITN_INCONNU;
}

static int par_age(const void *a, const void *b)
{
	const int64_t *x = a, *y = b;
	return (*x > *y) - (*x < *y);
}

static bool commence(const char *s, const char *debut)
{
	return !strncmp(s, debut, strlen(debut));
}

/* Deux sources : la machine se dit synchronisée ou non, les bases sont toutes décalées pareil ou non. « Pas
 * synchronisée » ne veut pas dire « fausse », et deux sources qui se contredisent ne disent rien. */
static mh_interne_trois horloge_fausse(mh_interne_trois ok, mh_interne_trois commun)
{
	if (commun == MH_ITN_OUI)
		return ok == MH_ITN_OUI ? MH_ITN_INCONNU : MH_ITN_OUI;
	if (ok == MH_ITN_OUI)
		return MH_ITN_NON;
	return commun == MH_ITN_NON && ok == MH_ITN_INCONNU ? MH_ITN_NON : MH_ITN_INCONNU;
}

int mh_interne_faits_du_hub(const mh_interne_alerte *a, size_t n, const mh_interne_base *b, const mh_interne_mesures *m,
			    size_t nb, const mh_interne_hub *hub, const mh_interne_mesures_hub *mh, mh_interne_faits_hub *f)
{
	*f = (mh_interne_faits_hub){0};
	bool caster = false, machine = false, corrections = false;
	for (size_t i = 0; i < n; i++) {
		const char *c = a[i].cle;
		if (a[i].fermee_s != MH_ITN_ABSENT) {
			if (!strcmp(c, "caster:down") && a[i].fermee_s >= 0 && a[i].fermee_s < MH_ITN_REPRISE_S &&
			    (!f->panne_s || a[i].fermee_s < f->retour_s)) {
				f->retour_s = a[i].fermee_s;
				f->panne_s = a[i].ouverte_s;
			}
			continue;
		}
		caster |= !strcmp(c, "caster:down");
		machine |= (commence(c, "host:") || commence(c, "hub:") || commence(c, "frontal:")) && strcmp(c, "host:agent") &&
			   strcmp(c, "host:backup:offsite");
		corrections |= commence(c, "ssr:") || commence(c, "ginan:") || commence(c, "ppp:silent:");
	}
	/* Le plus grand nombre de bases suivies dont la source a disparu dans les mêmes 10 minutes. Pas une base d'un autre
	 * caster, ni une base en quarantaine : c'est le hub qui a coupé sa source. */
	int64_t *ages = calloc(nb + 1, sizeof *ages);
	if (!ages)
		return -1;
	size_t k = 0;
	for (size_t i = 0; i < nb; i++)
		if (mh_interne_suivie(&b[i]) && b[i].etat != MH_ITN_E_QUARANTAINE && !b[i].relayee && m[i].source_ouverte == MH_ITN_NON &&
		    b[i].vue_s >= 0)
			ages[k++] = b[i].vue_s;
	if (k)
		qsort(ages, k, sizeof *ages, par_age);
	for (size_t i = 0, j = 0; i < k; i++) {
		while (j < k && ages[j] - ages[i] <= MH_ITN_ENSEMBLE_S)
			j++;
		if (j - i > f->groupe) {
			f->groupe = j - i;
			f->groupe_de = ages[i];
			f->groupe_a = ages[j - 1];
		}
	}
	free(ages);
	bool suivie = mh->agent_s.la && mh->agent_s.v < 600;
	const mh_interne_trois v[MH_ITN_H_FAITS] = {
		[MH_ITN_H_DEMARRE] = trois(hub->demarre_s >= 0, hub->demarre_s < MH_ITN_DEMARRAGE_S),
		[MH_ITN_H_CASTER] = trois(true, caster),
		[MH_ITN_H_QC] = trois(mh->qc_s.la, mh->qc_s.v < MH_ITN_FRAIS_S),
		[MH_ITN_H_MACHINE] = trois(machine || suivie, machine),
		[MH_ITN_H_HORLOGE] = horloge_fausse(mh->horloge_ok, mh->decalage_commun),
		[MH_ITN_H_GROUPE] = trois(!caster, mh_interne_commune(f->groupe, mh_interne_locales(hub))),
		[MH_ITN_H_CORRECTIONS] = trois(corrections || mh->ssr_suivi, corrections),
		[MH_ITN_H_SURVEILLANCE] = trois(true, mh->surveillance),
	};
	for (size_t i = 0; i < MH_ITN_H_FAITS; i++)
		f->v[i] = (uint8_t)v[i];
	return 0;
}

/* ---- la fiche d'une base ---- */

static mh_interne_constat constat_reception(const mh_interne_mesures *m, const mh_interne_faits_hub *h)
{
	if (!m->reception_s.la || m->reception_s.v >= MH_ITN_FRAIS_S)
		return m->source_ouverte == MH_ITN_OUI ? MH_ITN_K_NON_LUE : MH_ITN_K_INCONNUE;
	switch (m->reception) {
	case MH_ITN_R_HORLOGE: return MH_ITN_K_HORLOGE;
	case MH_ITN_R_RETARD: return h->v[MH_ITN_H_HORLOGE] == MH_ITN_OUI ? MH_ITN_K_HORLOGE : MH_ITN_K_RETARD;
	case MH_ITN_R_MESURE: return MH_ITN_K_MESURE;
	case MH_ITN_R_ATTENTE: return MH_ITN_K_ATTENTE;
	case MH_ITN_R_OK:
		return m->crc_monte ? MH_ITN_K_CRC : m->source_ouverte == MH_ITN_OUI ? MH_ITN_K_OK : MH_ITN_K_OK_SOURCE_INCONNUE;
	case MH_ITN_R_IRREGULIER: return MH_ITN_K_IRREGULIER;
	case MH_ITN_R_FIGE: return MH_ITN_K_FIGE;
	case MH_ITN_R_SILENCE: return MH_ITN_K_SILENCE;
	case MH_ITN_R_PERTES: return MH_ITN_K_PERTES;
	case MH_ITN_R_DEGRADE: return MH_ITN_K_DEGRADE;
	case MH_ITN_R_INVALIDE: return MH_ITN_K_INVALIDE;
	case MH_ITN_R_INCONNU:
	case MH_ITN_RECEPTIONS: break;
	}
	return m->source_ouverte == MH_ITN_OUI ? MH_ITN_K_NON_LUE : MH_ITN_K_INCONNUE;
}

mh_interne_constat mh_interne_constater(const mh_interne_base *b, const mh_interne_mesures *m, const mh_interne_faits_base *f,
					const mh_interne_hub *hub, const mh_interne_faits_hub *h, mh_interne_point t[4])
{
	mh_interne_trois recepteur = f->v[MH_ITN_B_RECEPTEUR];
	bool jointe = f->v[MH_ITN_B_TELEMETRIE] == MH_ITN_OUI || f->contact == MH_ITN_OUI;
	mh_interne_constat k = constat_reception(m, h);
	bool recente = hub->demarre_s >= 0 && hub->demarre_s < MH_ITN_FIN_DEMARRAGE_S;
	if (k == MH_ITN_K_NON_LUE && (recente || (m->premiere_s.la && m->premiere_s.v < MH_ITN_PREMIERE_S)))
		k = MH_ITN_K_PREMIERE;
	/* Le hub reçoit ses corrections : cette mesure est plus fraîche que le compte rendu, qui ne prouve plus rien. */
	if (recepteur == MH_ITN_NON && m->source_ouverte == MH_ITN_OUI && f->v[MH_ITN_B_RECEPTION] == MH_ITN_OUI)
		recepteur = MH_ITN_INCONNU;
	t[0] = recepteur == MH_ITN_NON ? MH_ITN_T_ARRET : recepteur == MH_ITN_INCONNU ? MH_ITN_T_INCONNU
			  : m->crc_monte ? MH_ITN_T_ALERTE : MH_ITN_T_OK;
	t[1] = jointe ? MH_ITN_T_OK : MH_ITN_T_INCONNU;
	t[2] = m->source_ouverte == MH_ITN_OUI ? MH_ITN_T_OK : MH_ITN_T_INCONNU;
	t[3] = MH_ITN_T_INCONNU;
	if (m->vue_future)
		return MH_ITN_K_HORLOGE;
	/* Le premier point coupé explique les suivants : ils restent gris. */
	if (recepteur == MH_ITN_NON) {
		t[1] = t[2] = MH_ITN_T_INCONNU;
		return MH_ITN_K_RECEPTEUR_MUET;
	}
	/* Muette bien avant l'arrêt du hub : elle ne reviendra pas parce qu'il a redémarré. */
	if (recente && m->source_ouverte != MH_ITN_OUI &&
	    (b->vue_s < 0 || (b->vue_s >= hub->demarre_s && b->vue_s - hub->demarre_s <= MH_ITN_ENSEMBLE_S)) && k != MH_ITN_K_OK_SOURCE_INCONNUE &&
	    k != MH_ITN_K_CRC && k != MH_ITN_K_FIGE)
		return MH_ITN_K_DEMARRAGE;
	if (h->v[MH_ITN_H_CASTER] == MH_ITN_OUI) {
		t[2] = MH_ITN_T_ARRET;
		return MH_ITN_K_CASTER;
	}
	if (m->source_ouverte == MH_ITN_NON) {
		if (b->vue_s == MH_ITN_JAMAIS && !jointe)
			return MH_ITN_K_JAMAIS;
		t[2] = MH_ITN_T_ARRET;
		return MH_ITN_K_SOURCE_ABSENTE;
	}
	if (k == MH_ITN_K_OK || k == MH_ITN_K_OK_SOURCE_INCONNUE || k == MH_ITN_K_CRC)
		t[3] = MH_ITN_T_OK;
	else if (k == MH_ITN_K_FIGE || k == MH_ITN_K_SILENCE || k == MH_ITN_K_INVALIDE)
		t[3] = MH_ITN_T_ARRET;
	else if (k == MH_ITN_K_PERTES || k == MH_ITN_K_RETARD || k == MH_ITN_K_IRREGULIER || k == MH_ITN_K_DEGRADE)
		t[3] = MH_ITN_T_ALERTE;
	return k;
}

/* ---- codes ---- */

const char *mh_interne_trois_str(mh_interne_trois t)
{
	static const char *const T[] = {"inconnu", "non", "oui"};
	return (unsigned)t < sizeof T / sizeof *T ? T[t] : "?";
}

const char *mh_interne_fait_base_str(mh_interne_fait_base f)
{
	static const char *const T[MH_ITN_B_FAITS] = {
		"source_branchee", "reception_saine", "telemetrie_fraiche", "recepteur_parle", "sortie_branchee",
		"reconnexions_nombreuses", "latence_haute", "trames_abimees", "epoques_manquantes", "satellites_en_baisse",
		"position_ecartee", "position_declaree_ecartee", "date_hors_tolerance", "changee_par_une_personne",
		"station_redemarree"};
	return (unsigned)f < MH_ITN_B_FAITS ? T[f] : "?";
}

const char *mh_interne_fait_hub_str(mh_interne_fait_hub f)
{
	static const char *const T[MH_ITN_H_FAITS] = {
		"hub_demarre_recemment", "caster_injoignable", "qc_recoit_encore", "machine_en_alerte", "horloge_hub_fausse",
		"panne_de_groupe", "corrections_en_alerte", "surveillance_allumee"};
	return (unsigned)f < MH_ITN_H_FAITS ? T[f] : "?";
}

const char *mh_interne_point_str(mh_interne_point p)
{
	static const char *const T[] = {"inconnu", "ok", "alerte", "arret"};
	return (unsigned)p < sizeof T / sizeof *T ? T[p] : "?";
}

const char *mh_interne_constat_str(mh_interne_constat k)
{
	static const char *const T[MH_ITN_CONSTATS] = {
		"recepteur_muet", "demarrage", "caster", "jamais", "source_absente", "horloge", "premiere", "non_lue", "inconnue",
		"mesure", "attente", "ok", "ok_source_inconnue", "crc", "irregulier", "fige", "silence", "pertes", "retard", "invalide",
		"degrade"};
	return (unsigned)k < MH_ITN_CONSTATS ? T[k] : "?";
}

mh_interne_reception mh_interne_reception_de(const char *etat, int64_t recues, mh_interne_nombre dure_s)
{
	static const char *const T[MH_ITN_RECEPTIONS] = {"inconnu", "ok",	"irregulier", "fige",	 "silence", "pertes",
							 "retard",  "degrade", "invalide",   "mesure", "attente", "horloge"};
	if (etat && !strcmp(etat, "attente") && dure_s.la && dure_s.v > MH_ITN_ATTENTE_S)
		return MH_ITN_R_OK;
	for (size_t i = 0; etat && i < MH_ITN_RECEPTIONS; i++)
		if (!strcmp(etat, T[i]))
			return i == MH_ITN_R_OK && recues <= 0 ? MH_ITN_R_INCONNU : (mh_interne_reception)i;
	return MH_ITN_R_INCONNU;
}
