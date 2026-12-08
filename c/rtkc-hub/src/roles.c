/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Tableau des droits par rôle et courriel de rappel de la double vérification (voir roles.h).
 *
 * Chaque ligne renvoie au contrôle de rôle qui la fonde (route du hub, fichier C) ; l'essai
 * tools/essai_roles.py appelle cette route avec un compte de chaque rôle.
 */
#include <string.h>

#include "roles.h"

#define T MH_DROIT_TOUT
#define S MH_DROIT_SES_BASES
#define N MH_DROIT_NON

const mh_droit mh_droits[] = {
    /* GET /bases, /alerts, /stats/network : tout compte ; un propriétaire ne voit que ses bases
     * (routes_bases.c, routes_stats.c). */
    {"voir_reseau", "Voir l’état du réseau (bases, alertes, statistiques)",
     "See the network state (bases, alerts, statistics)", T, T, S, T, nullptr, nullptr},
    /* GET /caster/status, /sessions : require_staff, le propriétaire est refusé (routes_caster.c,
     * routes_sessions.c). */
    {"voir_caster", "Voir le caster et les connexions ouvertes", "See the caster and open connections", T, T, N, T,
     nullptr, nullptr},
    /* GET /pairing, POST /pairing/{id}/accept : opérateur (routes_pairing.c). */
    {"valider_appairage", "Valider un appairage de Station", "Approve a Station pairing", T, T, N, N, nullptr,
     nullptr},
    /* PATCH /bases/{mp} : opérateur, ou propriétaire de la base (bases::check_owner,
     * routes_bases_w.c). */
    {"regler_base", "Régler une base", "Configure a base", T, T, S, N,
     "un propriétaire ne change que le nom, le pays, le réseau et la position de ses bases",
     "an owner only changes the name, country, network and position of their own bases"},
    /* POST /updates/rollouts : opérateur, double vérification si exigée (routes_updates.c). */
    {"lancer_maj", "Lancer une mise à jour des Stations", "Start a Station update", T, T, N, N, nullptr, nullptr},
    /* POST /caster/reload : opérateur (routes_caster.c). */
    {"recharger_caster", "Recharger le caster", "Reload the caster", T, T, N, N, nullptr, nullptr},
    /* POST /agent/proposals/{id}/approve : opérateur humain (routes_agent.c). */
    {"decider_ia", "Accepter ou refuser une proposition d’un compte IA", "Accept or refuse an AI account proposal",
     T, T, N, N, nullptr, nullptr},
    /* GET/POST /users, PATCH /users/{id} : administrateur (routes_users.c). */
    {"gerer_comptes", "Gérer les comptes", "Manage accounts", T, N, N, N, nullptr, nullptr},
    /* PUT /conservation, /security/csp : administrateur (routes_conservation.c,
     * routes_securite.c). */
    {"regler_serveur", "Régler le serveur (conservation, sécurité des pages)",
     "Configure the server (retention, page security)", T, N, N, N, nullptr, nullptr},
};
const size_t mh_droits_n = sizeof mh_droits / sizeof mh_droits[0];

#undef T
#undef S
#undef N

const char *mh_portee_nom(mh_portee p)
{
	switch (p) {
	case MH_DROIT_TOUT:
		return "all";
	case MH_DROIT_SES_BASES:
		return "own";
	case MH_DROIT_NON:
		break;
	}
	return "none";
}

static json_t *opt(const char *s)
{
	return s ? json_string(s) : json_null();
}

json_t *mh_roles_json(const char *role)
{
	json_t *roles = json_pack("[{s:s, s:s, s:s}, {s:s, s:s, s:s}, {s:s, s:s, s:s}, {s:s, s:s, s:s}]", "key",
				  "admin", "label", "Administrateur", "label_en", "Administrator", "key", "operator",
				  "label", "Opérateur", "label_en", "Operator", "key", "owner", "label", "Propriétaire",
				  "label_en", "Owner", "key", "viewer", "label", "Lecteur", "label_en", "Viewer");
	json_t *droits = json_array();
	if (!roles || !droits)
		goto fail;
	for (size_t i = 0; i < mh_droits_n; i++) {
		const mh_droit *d = &mh_droits[i];
		json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:o, s:o}", "key", d->cle, "label", d->libelle,
				      "label_en", d->label, "admin", mh_portee_nom(d->admin), "operator",
				      mh_portee_nom(d->operateur), "owner", mh_portee_nom(d->proprietaire), "viewer",
				      mh_portee_nom(d->lecteur), "note", opt(d->note), "note_en", opt(d->note_en));
		if (!o || json_array_append_new(droits, o) != 0)
			goto fail;
	}
	json_t *doc = json_pack("{s:o, s:o, s:{s:s, s:s, s:s}, s:o}", "roles", roles, "rights", droits, "values", "all",
				"oui", "own", "ses bases", "none", "non", "your_role", opt(role));
	return doc;
fail:
	json_decref(roles);
	json_decref(droits);
	return nullptr;
}

int mh_rappel_mfa_courriel(const char *issuer, mh_buf *objet, mh_buf *corps)
{
	const char *nom = issuer && *issuer ? issuer : "Hub de RTK Community";
	mh_buf_puts(objet, "Rappel : activez la double vérification de votre compte");
	mh_buf_puts(corps, "Bonjour,\n\nUn administrateur du hub « ");
	mh_buf_puts(corps, nom);
	mh_buf_puts(corps,
		    " » vous rappelle d’activer la double vérification de votre compte.\n\n"
		    "Votre compte peut agir sur le réseau : avec la double vérification, un mot de passe volé ne "
		    "suffit plus pour y entrer.\n\n"
		    "Pour l’activer : connectez-vous au hub comme d’habitude, ouvrez « Votre compte », puis « Double vérification », et suivez les étapes avec une "
		    "application d’authentification. Gardez les codes de secours en lieu sûr.\n\n"
		    "Ce message est envoyé à la demande d’un administrateur. Il ne contient volontairement aucun "
		    "lien : ne suivez jamais un lien reçu par courriel pour entrer votre mot de passe.\n");
	return mh_buf_failed(objet) || mh_buf_failed(corps) ? -1 : 0;
}
