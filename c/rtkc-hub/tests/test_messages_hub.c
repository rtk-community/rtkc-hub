/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai des codes de messages du hub (src/messages_hub.c) et de leur catalogue (vigie/messages.js) :
 *  - chaque code de la table est au catalogue, avec le même gabarit français et une traduction
 *    anglaise aux mêmes emplacements ; le catalogue n'a pas de code que le hub n'émet pas ;
 *  - des messages tels que le hub les écrit sont reconnus avec le bon code et les bons
 *    paramètres, et le gabarit français rempli redonne le texte exact du hub ;
 *  - un texte inconnu n'a pas de code ; des entrées malformées ne font rien de travers.
 * Lancé depuis c/rtkc-hub (make messages-check).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "messages_hub.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static char *lire(const char *chemin)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	char *b = nullptr;
	size_t n = 0, cap = 0;
	for (;;) {
		if (n + 4096 + 1 > cap) {
			cap = (n + 4096 + 1) * 2;
			char *nb = realloc(b, cap);
			if (!nb) {
				free(b);
				fclose(f);
				return nullptr;
			}
			b = nb;
		}
		size_t r = fread(b + n, 1, 4096, f);
		n += r;
		if (r < 4096)
			break;
	}
	fclose(f);
	b[n] = 0;
	return b;
}

/* Catalogue : lignes « "code": ["fr", "en"], » entre les marques, relues comme du JSON. */
static json_t *catalogue(const char *js)
{
	const char *d = strstr(js, "/* CATALOGUE-DEBUT */"), *f = strstr(js, "/* CATALOGUE-FIN */");
	if (!d || !f || f < d)
		return nullptr;
	json_t *cat = json_object();
	const char *p = strchr(d, '\n');
	while (p && p < f) {
		const char *q = strchr(p + 1, '\n');
		if (!q || q > f)
			break;
		const char *a = p + 1;
		while (*a == ' ')
			a++;
		if (a < q && *a == '"') {
			/* { ligne sans la virgule finale } : un objet JSON à une clé */
			size_t l = (size_t)(q - a);
			if (l && a[l - 1] == ',')
				l--;
			char *o = malloc(l + 3);
			if (!o)
				break;
			o[0] = '{';
			memcpy(o + 1, a, l);
			o[l + 1] = '}';
			o[l + 2] = 0;
			json_error_t err;
			json_t *x = json_loads(o, 0, &err);
			free(o);
			CHECK(x && json_object_size(x) == 1);
			const char *k;
			json_t *v;
			if (x) {
				json_object_foreach(x, k, v)
				{
					CHECK(!json_object_get(cat, k)); /* pas de code en double */
					json_object_set(cat, k, v);
				}
				json_decref(x);
			}
		}
		p = q;
	}
	return cat;
}

/* Emplacements « {n…} » d'un gabarit, en texte (« 01;2 »…) : dans l'ordre du texte, ou triés. */
static void emplacements(const char *g, char *out, size_t cap, bool trier)
{
	char e[10][3] = {{0}};
	size_t k = 0, m = 0;
	for (const char *p = g; *p && k < 10; p++) {
		if (p[0] != '{' || p[1] < '0' || p[1] > '9')
			continue;
		size_t i = (size_t)(p[1] - '0');
		e[trier ? i : k][0] = p[1];
		/* * et ! ne changent que la lecture du français ; ; et , (listes) valent pour les deux */
		e[trier ? i : k][1] = p[2] == ';' || p[2] == ',' ? p[2] : 0;
		k++;
	}
	out[0] = 0;
	for (size_t i = 0; i < 10; i++)
		if (e[i][0] && m + 3 < cap) {
			out[m++] = e[i][0];
			if (e[i][1])
				out[m++] = e[i][1];
			out[m] = 0;
		}
}

/* Remplit un gabarit français avec des paramètres (texte, message ou liste) : texte du hub. */
static bool rendre(json_t *v, const json_t *cat, char marque, char *out, size_t cap, size_t *n);

static bool ajouter(const char *s, size_t l, char *out, size_t cap, size_t *n)
{
	if (*n + l + 1 > cap)
		return false;
	memcpy(out + *n, s, l);
	*n += l;
	out[*n] = 0;
	return true;
}

static bool rendre(json_t *v, const json_t *cat, char marque, char *out, size_t cap, size_t *n)
{
	if (json_is_string(v))
		return ajouter(json_string_value(v), json_string_length(v), out, cap, n);
	if (json_is_array(v)) {
		const char *sep = marque == ';' ? " ; " : ", ";
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if ((i && !ajouter(sep, strlen(sep), out, cap, n)) || !rendre(x, cat, 0, out, cap, n))
				return false;
		}
		return true;
	}
	json_t *g = json_object_get(cat, json_string_value(json_object_get(v, "msg_code")));
	json_t *params = json_object_get(v, "params");
	const char *t = json_string_value(json_array_get(g, 0));
	if (!t || !json_is_array(params))
		return false;
	for (const char *p = t; *p;) {
		if (p[0] == '{' && p[1] >= '0' && p[1] <= '9') {
			char m = p[2] == '}' ? 0 : p[2];
			if (!rendre(json_array_get(params, (size_t)(p[1] - '0')), cat, m, out, cap, n))
				return false;
			p += m ? 4 : 3;
			continue;
		}
		if (!ajouter(p, 1, out, cap, n))
			return false;
		p++;
	}
	return true;
}

static void essai(const json_t *cat, const char *texte, const char *code, const char *params)
{
	json_t *r = mh_msg_reconnaitre(texte, strlen(texte));
	if (!code) {
		CHECK(!r);
		if (r)
			fprintf(stderr, "  reconnu à tort : %s → %s\n", texte,
				json_string_value(json_object_get(r, "msg_code")));
		json_decref(r);
		return;
	}
	CHECK(r);
	if (!r) {
		fprintf(stderr, "  non reconnu : %s\n", texte);
		return;
	}
	const char *c = json_string_value(json_object_get(r, "msg_code"));
	CHECK(c && !strcmp(c, code));
	char *pj = json_dumps(json_object_get(r, "params"), JSON_COMPACT | JSON_ENSURE_ASCII * 0);
	CHECK(pj && params && !strcmp(pj, params));
	if (pj && params && strcmp(pj, params))
		fprintf(stderr, "  %s : paramètres %s, attendus %s\n", code, pj, params);
	if (c && strcmp(c, code))
		fprintf(stderr, "  %s : code %s, attendu %s\n", texte, c, code);
	free(pj);
	char buf[4096];
	size_t n = 0;
	buf[0] = 0;
	CHECK(rendre(r, cat, 0, buf, sizeof buf, &n) && !strcmp(buf, texte));
	json_decref(r);
}

int main(void)
{
	char *js = lire("vigie/messages.js");
	CHECK(js);
	json_t *cat = js ? catalogue(js) : nullptr;
	CHECK(cat && json_object_size(cat) == mh_msg_ngabarits);
	if (!cat) {
		free(js);
		fprintf(stderr, "test_messages_hub : catalogue illisible\n");
		return 1;
	}
	/* Table du hub ↔ catalogue de la page. */
	for (size_t i = 0; i < mh_msg_ngabarits; i++) {
		const mh_msg_gabarit *g = &mh_msg_gabarits[i];
		json_t *e = json_object_get(cat, g->code);
		const char *fr = json_string_value(json_array_get(e, 0)), *en = json_string_value(json_array_get(e, 1));
		CHECK(json_array_size(e) == 2 && fr && en && *en);
		CHECK(fr && !strcmp(fr, g->fr));
		if (!e || !fr || strcmp(fr, g->fr))
			fprintf(stderr, "  %s : absent du catalogue ou gabarit français différent\n", g->code);
		char a[32], b[32], c[32];
		emplacements(g->fr, a, sizeof a, false);
		emplacements(g->fr, c, sizeof c, true);
		emplacements(en ? en : "", b, sizeof b, true);
		CHECK(!strcmp(a, c)); /* emplacements dans l'ordre 0, 1, 2… */
		CHECK(!strcmp(b, c)); /* l'anglais a les mêmes */
		for (size_t j = 0; j < i; j++)
			CHECK(strcmp(mh_msg_gabarits[j].code, g->code));
	}
	{
		const char *k;
		json_t *v;
		json_object_foreach(cat, k, v)
		{
			bool vu = false;
			for (size_t i = 0; i < mh_msg_ngabarits && !vu; i++)
				vu = !strcmp(mh_msg_gabarits[i].code, k);
			CHECK(vu);
		}
	}

	/* Messages tels que le hub les écrit. */
	essai(cat, "nouvelle base en validation", "base.inscription", "[]");
	essai(cat, "caster injoignable : connexion refusée", "caster.injoignable", "[\"connexion refusée\"]");
	/* Le compte par son numéro (texte d'aujourd'hui), ou par son nom (alertes d'avant). */
	essai(cat, "référence alignée sur le réseau par le compte n° 7 : E +0.012 N -0.004 U +0.031 m", "reseau.reference_alignee_compte",
	      "[\"7\",\"+0.012\",\"-0.004\",\"+0.031\"]");
	essai(cat, "référence alignée sur le réseau par exploitant : E +0.012 N -0.004 U +0.031 m", "reseau.reference_alignee",
	      "[\"exploitant\",\"+0.012\",\"-0.004\",\"+0.031\"]");
	essai(cat, "le dossier des archives du hub ne s'écrit plus : des enregistrements peuvent manquer, et un blocage des tâches de fond ne se verrait pas (elles tournent toujours). Cause probable : disque en panne ou passé en lecture seule, ou droits du dossier changés. Que faire : docker compose logs backoffice, puis l'état du disque des archives. L'alerte se referme quand il s'écrit de nouveau.",
	      "hub.archives_fermees", "[]");
	essai(cat, "tâches de fond du hub arrêtées (tuées par le signal 9, souvent le manque de mémoire) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après 10 min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine.",
	      "hub.taches_arretees", "[{\"msg_code\":\"hub.taches_memoire\",\"params\":[\"9\"]},\"10\"]");
	essai(cat, "tâches de fond du hub arrêtées (tuées par le signal 11) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après 10 min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine.",
	      "hub.taches_arretees", "[{\"msg_code\":\"hub.taches_signal\",\"params\":[\"11\"]},\"10\"]");
	essai(cat, "tâches de fond du hub arrêtées (bloquées, sans signe de vie depuis 120 s) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après 10 min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine.",
	      "hub.taches_arretees", "[{\"msg_code\":\"hub.taches_bloquees\",\"params\":[\"120\"]},\"10\"]");
	essai(cat, "tâches de fond du hub arrêtées (code de sortie 2) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après 10 min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine.",
	      "hub.taches_arretees", "[{\"msg_code\":\"hub.taches_code\",\"params\":[\"2\"]},\"10\"]");
	essai(cat, "tâches de fond du hub arrêtées (programme non lancé) : surveillance des bases, collecte et alertes interrompues. Le hub les relance seul ; l'alerte se referme après 10 min sans nouvel arrêt. Si elle reste : docker compose logs backoffice, et la mémoire de la machine.",
	      "hub.taches_arretees", "[{\"msg_code\":\"hub.taches_non_lancees\",\"params\":[]},\"10\"]");
	essai(cat, "base instable, coupures répétées en moins de 15 minutes", "base.instable", "[]");
	essai(cat, "aucune source connectée", "base.sans_source", "[]");
	essai(cat, "3 bases sur 5 sans source connectée en même temps (B001, B002, B003) : vérifier le caster et l'accès réseau du hub",
	      "base.silence_ensemble", "[\"3\",\"5\",\"B001, B002, B003\"]");
	essai(cat, "200 bases sur 200 sans source connectée en même temps (B001, B002 et 190 de plus) : vérifier le caster et l'accès réseau du hub",
	      "base.silence_ensemble_plus", "[\"200\",\"200\",\"B001, B002\",\"190\"]");
	essai(cat, "relais sans compte rendu depuis 5 min : R1, R2", "hub.relais_muets", "[[\"R1\",\"R2\"]]");
	essai(cat,
	      "données de rovers au-delà de leur rétention : 12 GGA de rover gardées au-delà de 24 h ; 3 sessions de rover gardées au-delà de 30 jours",
	      "vie_privee.retention",
	      "[[{\"msg_code\":\"vie_privee.gga\",\"params\":[\"12\",\"24\"]},{\"msg_code\":\"vie_privee.sessions\",\"params\":[\"3\",\"30\"]}]]");
	essai(cat, "mode commun sur le réseau : bande L5 affaiblie sur 4 bases sur 9 ; cause probable : brouillage régional ou signal retiré par la constellation",
	      "reseau.mode_commun",
	      "[{\"msg_code\":\"reseau.bande\",\"params\":[\"L5\"]},\"4\",\"9\",{\"msg_code\":\"reseau.cause_bande\",\"params\":[]}]");
	essai(cat, "station hors ligne depuis 2.1 j : micro-ordinateur, alimentation ou accès internet", "surv.hors_ligne",
	      "[{\"msg_code\":\"duree.j\",\"params\":[\"2.1\"]},{\"msg_code\":\"surv.cause_hors_ligne\",\"params\":[]}]");
	essai(cat, "station hors ligne depuis 42 min : accès internet instable (reconnexions répétées avant le silence) — mode commun : 3 bases sur 8 au même moment (bases muettes) ; cause probable : côté hub ou caster (service arrêté, pare-feu, certificat) : les stations ne sont pas en cause",
	      "surv.hors_ligne", /* deux lectures couvrent autant : la première de la table gagne */
	      "[{\"msg_code\":\"duree.min\",\"params\":[\"42\"]},{\"msg_code\":\"surv.avec_mode_commun\",\"params\":[{\"msg_code\":\"surv.cause_instable\",\"params\":[]},{\"msg_code\":\"reseau.mode_commun_base\",\"params\":[\"3\",\"8\",{\"msg_code\":\"reseau.muettes\",\"params\":[]},{\"msg_code\":\"reseau.cause_muettes\",\"params\":[]}]}]}]");
	essai(cat, "antenne déplacée : déplacement de 0.5 m (horizontal) / 0.1 m (vertical) par PPP — mode commun : 3 bases sur 8 au même moment (antennes déplacées) ; cause probable : corrections PPP/SSR fausses, référence du réseau ou repère changé : ce ne sont pas les antennes",
	      "surv.deplacee",
	      "[{\"msg_code\":\"surv.deplacement\",\"params\":[]},\"0.5\",\"0.1\",{\"msg_code\":\"surv.avec_mode_commun\",\"params\":[{\"msg_code\":\"surv.source_ppp\",\"params\":[]},{\"msg_code\":\"reseau.mode_commun_base\",\"params\":[\"3\",\"8\",{\"msg_code\":\"reseau.antennes\",\"params\":[]},{\"msg_code\":\"reseau.cause_antennes\",\"params\":[]}]}]}]");
	essai(cat, "antenne déplacée : déplacement récent (saut) de 0.084 m (horizontal) / 0.012 m (vertical) par ligne de base RTK",
	      "surv.deplacee",
	      "[{\"msg_code\":\"surv.deplacement_saut\",\"params\":[]},\"0.084\",\"0.012\",{\"msg_code\":\"surv.source_rtk\",\"params\":[]}]");
	essai(cat, "équipement : 2.5 % de trames corrompues (câble ou liaison série du récepteur), 14 satellites contre 22 habituellement (antenne, câble d'antenne ou masque)",
	      "surv.equipement",
	      "[[{\"msg_code\":\"surv.trames\",\"params\":[\"2.5\"]},{\"msg_code\":\"surv.satellites\",\"params\":[\"14\",\"22\"]}]]");
	essai(cat, "accès internet dégradé : 7 reconnexions en une heure, latence 840 ms (habituellement 120 ms)", "surv.internet",
	      "[[{\"msg_code\":\"surv.reconnexions\",\"params\":[\"7\"]},{\"msg_code\":\"surv.latence\",\"params\":[\"840\",\"120\"]}]]");
	essai(cat, "liaison instable, cause à vérifier — 7 connexions en une heure, latence 840 ms (habituellement 120 ms)", "surv.liaison",
	      "[[{\"msg_code\":\"surv.connexions\",\"params\":[\"7\"]},{\"msg_code\":\"surv.latence\",\"params\":[\"840\",\"120\"]}]]");
	essai(cat, "station hors ligne depuis 12 min : connexions répétées avant le silence, cause à vérifier",
	      "surv.hors_ligne", "[{\"msg_code\":\"duree.min\",\"params\":[\"12\"]},{\"msg_code\":\"surv.connexions_avant\",\"params\":[]}]");
	essai(cat, "stable : écart RTK 0.004 m (horizontal) / 0.009 m (vertical)", "surv.stable",
	      "[{\"msg_code\":\"surv.court_rtk\",\"params\":[]},\"0.004\",\"0.009\"]");
	/* « Ne peut pas juger » (watch.h, réglage éteint par défaut) : les quatre raisons. */
	essai(cat, "ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée (PPP, RTK ou réseau)",
	      "surv.incertain_sans_position", "[]");
	essai(cat, "ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins (écart 5.000 m (horizontal) / -1.250 m (vertical))",
	      "surv.incertain_peu", "[\"2\",{\"msg_code\":\"surv.source_ppp\",\"params\":[]},\"3\",\"5.000\",\"-1.250\"]");
	essai(cat, "ne peut pas juger : écart PPP 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, mais pour 60 % des solutions seulement (il en faut 80 %)",
	      "surv.incertain_partage",
	      "[{\"msg_code\":\"surv.source_ppp\",\"params\":[]},\"0.080\",\"+0.010\",\"60\",\"80\"]");
	/* Source « réseau » : pas de pourcentage (le contrôle du réseau dit « déplacée » ou non). */
	essai(cat, "ne peut pas juger : écart réseau 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, mais le contrôle du réseau ne dit pas que l'antenne a bougé",
	      "surv.incertain_reseau_partage", "[\"0.080\",\"+0.010\"]");
	essai(cat, "ne peut pas juger : écart réseau 0.030 m (horizontal) / -0.020 m (vertical) sous le seuil, alors que le contrôle du réseau dit que l'antenne a bougé",
	      "surv.incertain_reseau_contraire", "[\"0.030\",\"-0.020\"]");
	essai(cat, "ne peut pas juger : écart RTK 0.030 m (horizontal) / +0.020 m (vertical) sous le seuil, mais 90 % des solutions au-delà",
	      "surv.incertain_disperse", "[{\"msg_code\":\"surv.court_rtk\",\"params\":[]},\"0.030\",\"+0.020\",\"90\"]");
	essai(cat, "base passée automatiquement en « quarantaine » : antenne déplacée : déplacement de 1.2 m (horizontal) / 0.3 m (vertical) par PPP",
	      "surv.action",
	      "[{\"msg_code\":\"surv.quarantaine\",\"params\":[]},{\"msg_code\":\"surv.deplacee\",\"params\":[{\"msg_code\":\"surv.deplacement\",\"params\":[]},\"1.2\",\"0.3\",{\"msg_code\":\"surv.source_ppp\",\"params\":[]}]}]");
	essai(cat, "identifiants de station RTCM incohérents", "service.identifiants", "[]");
	essai(cat, "observations interrompues au-delà de trois intervalles mesurés", "service.interruption", "[]");
	essai(cat, "le service rendu aux rovers sur QVNT est en panne : connexion impossible ; position de la base (1005/1006) non reçue (mesuré par le caster interne caster:2101 : adresse publique non configurée, chemin public non essayé)",
	      "service.etat",
	      "[\"QVNT\",{\"msg_code\":\"service.panne\",\"params\":[]},[{\"msg_code\":\"service.connexion\",\"params\":[]},{\"msg_code\":\"service.sans_position\",\"params\":[]}],{\"msg_code\":\"service.mesure_interne_seul\",\"params\":[\"caster:2101\"]}]");
	essai(cat, "le service rendu aux rovers sur ABCD est dégradé : cycles précédents insatisfaisants (mesuré par l'adresse publique rtk.exemple.org:2102 (TLS))",
	      "service.etat",
	      "[\"ABCD\",{\"msg_code\":\"service.degrade\",\"params\":[]},[{\"msg_code\":\"service.cycles\",\"params\":[]}],{\"msg_code\":\"service.mesure_publique\",\"params\":[\"rtk.exemple.org:2102 (TLS)\"]}]");
	essai(cat, "RTK et PPP en désaccord depuis 25 min (PPP écarté : trop peu de satellites ; RTK écarté : sans fixation) : base déplacée, référence voisine ou produits SSR à vérifier",
	      "gnss.desaccord",
	      "[\"25\",[{\"msg_code\":\"gnss.ecarte\",\"params\":[{\"msg_code\":\"surv.source_ppp\",\"params\":[]},\"trop peu de satellites\"]},{\"msg_code\":\"gnss.ecarte\",\"params\":[{\"msg_code\":\"surv.court_rtk\",\"params\":[]},\"sans fixation\"]}]]");
	essai(cat, "PPP sans solution : SSR absent — aucune correction SSR reçue sur SSRA00RTK0", "ppp.sans_solution",
	      "[{\"msg_code\":\"ppp.sans_ssr\",\"params\":[\"SSR absent\",\"SSRA00RTK0\"]}]");
	essai(cat, "PPP sans solution nouvelle depuis plus de 30 min", "ppp.sans_solution_neuve",
	      "[{\"msg_code\":\"duree.min\",\"params\":[\"30\"]}]");
	essai(cat, "PPP sans solution nouvelle depuis plus de 90 s", "ppp.sans_solution_neuve", "[\"90 s\"]");
	essai(cat, "PPP sans solution nouvelle depuis plus de 30 min : flux de la base interrompu",
	      "ppp.sans_solution_neuve_cause", "[{\"msg_code\":\"duree.min\",\"params\":[\"30\"]},{\"msg_code\":\"ppp.flux_interrompu\",\"params\":[]}]");
	essai(cat, "PPP sans solution nouvelle depuis plus de 45 min : SSR absent — aucune correction SSR reçue sur SSRA00RTK0",
	      "ppp.sans_solution_neuve_cause",
	      "[{\"msg_code\":\"duree.min\",\"params\":[\"45\"]},{\"msg_code\":\"ppp.sans_ssr\",\"params\":[\"SSR absent\",\"SSRA00RTK0\"]}]");
	essai(cat, "position PPP à 0.31 m (horizontal) / 0.52 m (vertical) de la référence ; la référence semble exprimée en ITRF2014 : vérifier le repère déclaré de la base",
	      "ppp.ecart_repere", "[\"0.31\",\"0.52\",\"ITRF2014\"]");
	essai(cat, "position PPP à 0.31 m (horizontal) / 0.52 m (vertical) de la référence", "ppp.ecart", "[\"0.31\",\"0.52\"]");
	essai(cat, "frontal public : certificat public expiré : les rovers en TLS sont refusés ; vérifier le service certbot (nom DNS, port 80)",
	      "frontal.certificat", "[\"frontal public\",{\"msg_code\":\"frontal.expire\",\"params\":[]}]");
	essai(cat, "saut sur la ligne de base AAAA ← BBBB (est 4.2 cm, nord -1.0 cm, haut 0.5 cm), vu par cette seule liaison : antenne de l'une des deux stations déplacée, ou mauvaise fixation ; à confirmer par une autre liaison ou l'ajustement réseau",
	      "rtk.saut", "[\"AAAA\",\"BBBB\",{\"msg_code\":\"rtk.saut_valeurs\",\"params\":[\"4.2\",\"-1.0\",\"0.5\"]}]");
	essai(cat, "mise à jour du récepteur SN123 vers 7.09 : refusée par la station (sans détail)", "recepteur.maj_echec",
	      "[\"SN123\",\"7.09\",{\"msg_code\":\"recepteur.refusee\",\"params\":[]},{\"msg_code\":\"recepteur.sans_detail\",\"params\":[]}]");
	essai(cat, "demande d'appairage : Station « sans nom » (Unicore UM980) : à accepter ou refuser dans Bases › Appairages",
	      "appairage.demande", "[\"sans nom\",\"Unicore UM980\"]");
	essai(cat, "demande d'appairage : Station « sans nom » (Unicore UM980) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station",
	      "appairage.demande_ancienne", "[\"sans nom\",\"Unicore UM980\"]");
	essai(cat, "Balayage de ports depuis 203.0.113.7 : ports 22, 23 essayés en peu de temps (10:02) ; adresse bloquée une heure. Cause probable : un robot d'internet qui cherche des services ouverts. Que faire : rien si l'adresse est inconnue et bloquée ; vérifiez que la box ne redirige que WireGuard (UDP 51820), que l'UPnP est coupé et qu'aucune machine n'est en DMZ.",
	      "securite.balayage",
	      "[\"203.0.113.7\",\"22, 23\",\"10:02\",{\"msg_code\":\"securite.balayage_bloquee\",\"params\":[]},\"\"]");
	essai(cat, "Rafale d'échecs de connexion (compte n° 4, dernière adresse 192.0.2.1) : connexion suspendue 60 s, puis attente doublée à chaque nouvel échec. Cause probable : quelqu'un essaie des mots de passe, ou un mot de passe oublié. Que faire : si ce n'est pas vous, vérifiez que l'administration n'est pas joignable d'internet (redirections de la box, UPnP, IPv6), gardez HUB_AUTH=on et activez la double authentification ; si c'est vous, attendez la fin du délai ou réinitialisez le mot de passe sur la machine.",
	      "securite.rafale", "[{\"msg_code\":\"securite.sujet_compte\",\"params\":[\"4\",\"192.0.2.1\"]},\"60\"]");
	essai(cat, "Nouveau compte administrateur n° 7, créé par le compte n° 1. Cause probable : une action d'un administrateur. Que faire : si personne ne l'a faite, traitez-la comme une intrusion : changez les mots de passe administrateur (hubctl reset-password), annulez ce qui n'est pas de vous (versions et déploiements, pairs, comptes) et lisez docs/securite/audit-exterieur-2026-11.md § 5.4.",
	      "securite.evenement", "[{\"msg_code\":\"securite.admin_cree\",\"params\":[\"7\",\"1\"]}]");
	essai(cat, "état → quarantine (surveillance automatique)", "base.etat_auto", "[\"quarantine\"]");
	essai(cat, "sauvegarde de la nuit en échec, ou aucune copie depuis plus de 26 h : la cause est dans « docker compose logs backup » (disque plein, base bloquée, mot de passe de la base, ou machine éteinte à l'heure de la copie). L'alerte se ferme à la prochaine copie réussie ; pour la faire tout de suite : docker compose exec backup sh /usr/local/bin/hub-backup maintenant",
	      "hub.copie_nuit", "[]");
	essai(cat, "score santé 41", "qc.score", "[\"41\"]");
	/* Textes sans gabarit : pas de code. */
	essai(cat, "", nullptr, nullptr);
	essai(cat, "DNS ntrip : le serveur a-1 est en panne et encore présent dans le DNS ; aucun retrait automatique : lancer le cycle",
	      "dns.panne_presente", "[\"ntrip\",\"a-1\"]");
	essai(cat, "DNS ntrip (à blanc) : le serveur a-1 est en panne ; rien n'est écrit chez le fournisseur", "dns.panne_blanc",
	      "[\"ntrip\",\"a-1\"]");
	essai(cat, "un message que le hub n'écrit pas", nullptr, nullptr);
	essai(cat, "PPS du récepteur absent", "decipede.pps", "[]");
	essai(cat, "inclinaison de l'antenne changée de 1.50° (seuil 1°) ; le PPP du hub confirmera ou non un déplacement",
	      "decipede.inclinaison", "[\"1.50\",\"1\"]");
	essai(cat, "Les courriels du hub partent en clair, ou le peuvent si le serveur ne propose pas le chiffrement : les liens « mot de passe oublié », et le mot de passe SMTP s'il y en a un, peuvent être lus en chemin. Cause probable : SMTP_URL sans chiffrement exigé, ou avec ?tls=none. Que faire : dans .env, ajouter ?tls=required à la fin de SMTP_URL (à la place du tls= déjà écrit). Si les courriels ne partent plus, la raison est dans docker compose logs backoffice : sans STARTTLS, employer smtps://…:465 ; certificat refusé, en mettre un valable sur le serveur. Un serveur de votre réseau qui ne sait pas chiffrer : ?tls=none, tout part alors en clair. Puis docker compose up -d backoffice (docs/exploitation/securite-par-defaut.md, § 5).",
	      "securite.courriel_clair", "[]");
	essai(cat, "SMTP_URL porte un mot de passe sans exiger le chiffrement : le hub exige maintenant STARTTLS, et n'envoie plus aucun courriel si le serveur ne le propose pas ou si son certificat n'est pas reconnu. Cause probable : SMTP_URL sans ?tls=required. Que faire : dans .env, ajouter ?tls=required à la fin de SMTP_URL (à la place du tls= déjà écrit). Si les courriels ne partent plus, la raison est dans docker compose logs backoffice : sans STARTTLS, employer smtps://…:465 ; certificat refusé, en mettre un valable sur le serveur. Un serveur de votre réseau qui ne sait pas chiffrer : ?tls=none, tout part alors en clair. Puis docker compose up -d backoffice (docs/exploitation/securite-par-defaut.md, § 5).",
	      "securite.courriel_starttls", "[]");
	essai(cat, "caster injoignable", "reseau.caster", "[]");
	/* Entrées dures : longues, répétitives, octets quelconques (pas de plantage ni de fuite). */
	{
		static char long_[3000];
		for (size_t i = 0; i + 3 < sizeof long_; i += 3)
			memcpy(long_ + i, " ; ", 3);
		long_[sizeof long_ - 1] = 0;
		json_decref(mh_msg_reconnaitre(long_, strlen(long_)));
		const char *pref = "données de rovers au-delà de leur rétention : ";
		memcpy(long_, pref, strlen(pref));
		json_decref(mh_msg_reconnaitre(long_, strlen(long_)));
		char brut[] = "relais sans compte rendu depuis 5 min : \xff\xfe, \x80";
		json_decref(mh_msg_reconnaitre(brut, sizeof brut - 1));
		CHECK(!mh_msg_reconnaitre(nullptr, 0));
		/* Trouvé par fuzz_messages_hub : lectures imbriquées qui se disputaient une case du
		 * mémo (fuite) ; octets nuls et UTF-8 coupé compris. */
		static const char fuzz1[] =
			"\xc3\xa9\x71\x75\x69\x6e\x74\x6d\x65\x65\x70\x20\x3a\x20\x76\xc3\xa9\x71\x65\x70\x20\x3a\x20\x76"
			"\x00\x64\x20\xc3\xa9\x63\x61\x72\x74\xc3\xa9\x20\x3a\x20\x20\x3b\xe2\x80\x94\x20\x00\x64\x20\xc3"
			"\xa9\x63\x61\x72\x74\xc3\xa9\x20\x3a\x20\x20\xe2\x80\x94\x20\x3a\x20\x20\xe2\x80\x94\x20\x20\xe2"
			"\x80\x94\x20\x3a\x20\x20\xe2\x80\x94\x20\x20\xe2\x80\x94\x20\x76\x00\x64\x20\xc3\xa9\x63\x61\x72"
			"\x74\xc3\xa9\x20\x3a\x20\x20\xe2\x80\x94\x20\x00\x64\x20\xc3\xa9\x63\x61\x72\x74\xc3\xa9\x20\x3a"
			"\x20\x20\xe2\x80\x94\x20\x3a\x20\x20\xe2\x80\x94\x20\x20\xe2\x80\x94\x20\x3a\x20\x20\xe2\x80\x94"
			"\x20\x20\xe2\x80\x94\x20\x80\x94\x20\x55\x80";
		json_decref(mh_msg_reconnaitre(fuzz1, sizeof fuzz1 - 1));
	}
	/* Annotation d'une réponse (liste d'alertes). */
	{
		json_t *items = json_loads("[{\"message\":\"score santé 9\"},{\"message\":\"inconnu\"},{\"message\":3},{}]", 0, nullptr);
		mh_msg_annoter(items, "message", "msg_code", "params");
		CHECK(!strcmp(json_string_value(json_object_get(json_array_get(items, 0), "msg_code")), "qc.score"));
		CHECK(json_array_size(json_object_get(json_array_get(items, 0), "params")) == 1);
		CHECK(!json_object_get(json_array_get(items, 1), "msg_code"));
		CHECK(!json_object_get(json_array_get(items, 2), "msg_code"));
		CHECK(json_object_size(json_array_get(items, 3)) == 0);
		json_decref(items);
	}
	json_decref(cat);
	free(js);
	printf("test_messages_hub : %d vérifications, %d échecs (%zu codes)\n", checks, failures, mh_msg_ngabarits);
	return failures ? 1 : 0;
}
