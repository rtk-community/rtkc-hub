/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Actions de l'agent hôte planifiées dans une fenêtre de maintenance : règles pures (voir
 * planif.h). Aucune entrée/sortie : le fichier des fenêtres est lu par l'appelant.
 */
#include <string.h>

#include "planif.h"

static const char *const ACTIONS[] = {"hub-update", "prune", "reboot"};

bool mh_planif_action_connue(const char *s, size_t n)
{
	for (size_t i = 0; i < sizeof ACTIONS / sizeof ACTIONS[0]; i++)
		if (strlen(ACTIONS[i]) == n && !memcmp(ACTIONS[i], s, n))
			return true;
	return false;
}

bool mh_planif_signature_ok(const json_t *updates)
{
	const char *s = json_string_value(json_object_get(updates, "hub_signature"));
	return s && !strcmp(s, "valid");
}

bool mh_planif_active(const json_t *stock)
{
	return json_is_true(json_object_get(stock, "enabled"));
}

static const json_t *prevues(const json_t *stock)
{
	const json_t *p = json_object_get(stock, "planned");
	return json_is_array(p) ? p : nullptr;
}

/* Copie de l'état avec un nouveau tableau « planned » (référence volée). */
static json_t *avec(const json_t *stock, json_t *planned)
{
	json_t *n = json_is_object(stock) ? json_copy((json_t *)stock) : json_object();
	if (!n || !planned || json_object_set_new(n, "planned", planned) != 0) {
		json_decref(n);
		return nullptr;
	}
	if (!json_object_get(n, "enabled") && json_object_set_new(n, "enabled", json_false()) != 0) {
		json_decref(n);
		return nullptr;
	}
	return n;
}

int mh_planif_regler(const json_t *stock, bool actif, int64_t acteur, const char *maintenant, json_t **out)
{
	*out = nullptr;
	const json_t *p = prevues(stock);
	int effacees = !actif && p ? (int)json_array_size(p) : 0;
	json_t *planned = actif && p ? json_deep_copy(p) : json_array();
	json_t *n = avec(stock, planned);
	if (!n || json_object_set_new(n, "enabled", json_boolean(actif)) != 0 ||
	    json_object_set_new(n, "changed_at", json_string(maintenant)) != 0 ||
	    json_object_set_new(n, "changed_by", json_integer((json_int_t)acteur)) != 0) {
		json_decref(n);
		return -1;
	}
	*out = n;
	return effacees;
}

const char *mh_planif_ajouter(const json_t *stock, const char *action, size_t action_len, const char *fenetre,
			      size_t fenetre_len, const mh_fenetres *l, int64_t maintenant, bool signature_ok,
			      int64_t acteur, const char *heure, const char *id, json_t **out)
{
	*out = nullptr;
	if (!mh_planif_active(stock))
		return "planification désactivée : l'activer d'abord (réglage de l'administrateur)";
	if (!mh_planif_action_connue(action, action_len))
		return "action inconnue (hub-update, prune, reboot)";
	if (!mh_fen_id_valide(fenetre, fenetre_len))
		return "fenêtre de maintenance attendue (identifiant f-…)";
	char fid[MH_FEN_ID_MAX];
	memcpy(fid, fenetre, fenetre_len);
	fid[fenetre_len] = '\0';
	const mh_fenetre *f = mh_fen_trouver(l, fid);
	if (!f)
		return "fenêtre de maintenance inconnue";
	if (mh_fen_etat_a(f, maintenant) != MH_FEN_A_VENIR)
		return "fenêtre de maintenance déjà commencée, finie ou annulée : en choisir une à venir";
	if (action_len == strlen("hub-update") && !memcmp(action, "hub-update", action_len) && !signature_ok)
		return "mise à jour du hub refusée : l'agent hôte n'a pas vérifié la signature de la version visée";
	const json_t *p = prevues(stock);
	size_t i;
	const json_t *e;
	json_array_foreach(p, i, e) {
		const char *a = json_string_value(json_object_get(e, "action"));
		if (a && strlen(a) == action_len && !memcmp(a, action, action_len))
			return "cette action est déjà planifiée : retirer d'abord l'autre";
	}
	json_t *planned = p ? json_deep_copy(p) : json_array();
	json_t *ent = json_pack("{s:s, s:s%, s:s, s:I, s:s}", "id", id, "action", action, action_len, "window", fid, "by",
				(json_int_t)acteur, "at", heure);
	if (!planned || !ent || json_array_append_new(planned, ent) != 0) {
		json_decref(planned);
		return "mémoire";
	}
	*out = avec(stock, planned);
	return *out ? nullptr : "mémoire";
}

int mh_planif_retirer(const json_t *stock, const char *id, size_t n, json_t **out)
{
	*out = nullptr;
	const json_t *p = prevues(stock);
	json_t *planned = json_array();
	if (!planned)
		return -1;
	bool trouve = false;
	size_t i;
	const json_t *e;
	json_array_foreach(p, i, e) {
		const char *x = json_string_value(json_object_get(e, "id"));
		if (x && strlen(x) == n && !memcmp(x, id, n)) {
			trouve = true;
			continue;
		}
		if (json_array_append(planned, (json_t *)e) != 0) {
			json_decref(planned);
			return -1;
		}
	}
	if (!trouve) {
		json_decref(planned);
		return 0;
	}
	*out = avec(stock, planned);
	return *out ? 0 : -1;
}

int mh_planif_echeances(const json_t *stock, const mh_fenetres *l, int64_t maintenant, bool signature_ok,
			bool demande_en_attente, json_t **livrer, json_t **abandons, json_t **out)
{
	*livrer = *abandons = *out = nullptr;
	const json_t *p = prevues(stock);
	if (!mh_planif_active(stock) || !p || json_array_size(p) == 0)
		return 0;
	json_t *reste = json_array(), *ab = json_array();
	if (!reste || !ab)
		goto mem;
	json_t *choisie = nullptr;
	size_t i;
	const json_t *e;
	json_array_foreach(p, i, e) {
		const char *fid = json_string_value(json_object_get(e, "window"));
		const char *a = json_string_value(json_object_get(e, "action"));
		const mh_fenetre *f = fid ? mh_fen_trouver(l, fid) : nullptr;
		mh_fen_etat et = f ? mh_fen_etat_a(f, maintenant) : MH_FEN_ANNULEE;
		bool connue = a && mh_planif_action_connue(a, strlen(a));
		int rc;
		if (!connue || et == MH_FEN_FINIE || et == MH_FEN_ANNULEE)
			rc = json_array_append(ab, (json_t *)e);
		else if (et == MH_FEN_EN_COURS && !choisie && !demande_en_attente &&
			 (strcmp(a, "hub-update") || signature_ok))
			rc = (choisie = json_deep_copy(e)) ? 0 : -1;
		else
			rc = json_array_append(reste, (json_t *)e);
		if (rc != 0) {
			json_decref(choisie);
			goto mem;
		}
	}
	if (!choisie && json_array_size(ab) == 0) {
		json_decref(reste);
		json_decref(ab);
		return 0;
	}
	*out = avec(stock, reste);
	reste = nullptr;
	if (!*out) {
		json_decref(choisie);
		goto mem;
	}
	*livrer = choisie;
	if (json_array_size(ab) > 0)
		*abandons = ab;
	else
		json_decref(ab);
	return 0;
mem:
	json_decref(reste);
	json_decref(ab);
	json_decref(*out);
	*out = nullptr;
	return -1;
}
