/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub (src/castreg.c, propre au hub C) : fichiers lus par stat dans un
 * dossier jetable (présents, absents, dossier au lieu d'un fichier, dossier absent), heure de la
 * sourcetable, ports, choix recommandé et différence, source des valeurs. La route est essayée
 * de bout en bout par tools/essai_castreg.py.
 *
 * Réglages modifiables (src/castreg_reglages.c) : corps de PUT (valeurs permises, refus), valeur
 * gardée relue et réécrite, bloc balisé de caster.yaml (trouvé, refusé sans balises ou en double,
 * remplacé sans toucher au reste, relu comme le choix écrit), écriture atomique avec la copie
 * « .precedent » et les droits gardés, date d'expiration d'un certificat de test fabriqué pendant
 * l'essai (clé en mémoire seulement, jamais écrite), port de la sonde de santé du conteneur
 * (deploy/docker/caster.Dockerfile) ouvert en clair dans chaque mode de ports, vue : réglages, différence et « to_apply ».
 */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include "castreg.h"
#include "castreg_muette.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static void ecrire(const char *dir, const char *nom, const char *texte, time_t t, long ns)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	FILE *f = fopen(p, "w");
	CHECK(f != nullptr);
	if (!f)
		return;
	fputs(texte, f);
	fclose(f);
	struct timespec ts[2] = {{.tv_sec = t, .tv_nsec = ns}, {.tv_sec = t, .tv_nsec = ns}};
	CHECK(utimensat(AT_FDCWD, p, ts, 0) == 0);
}

static const char *s(const json_t *o, const char *k)
{
	return json_string_value(json_object_get(o, k));
}

static const json_t *port(const json_t *v, size_t i)
{
	return json_array_get(json_object_get(v, "ports"), i);
}

static const json_t *reglage_de(const json_t *v, const char *cle)
{
	size_t i;
	const json_t *r;
	json_array_foreach(json_object_get(v, "settings"), i, r)
		if (!strcmp(s(r, "key"), cle))
			return r;
	return nullptr;
}

/* Port visé par la sonde de santé de l'image du caster (HEALTHCHECK, « /dev/tcp/127.0.0.1/<port> ») ; 0 : illisible. */
static int port_sonde(void)
{
	size_t n = 0;
	char *t = mh_castreg_lire_fichier("../../deploy/docker/caster.Dockerfile", &n);
	const char *h = t ? strstr(t, "\nHEALTHCHECK ") : nullptr;
	static const char CIBLE[] = "</dev/tcp/127.0.0.1/";
	const char *c = h ? strstr(h, CIBLE) : nullptr;
	int p = 0;
	if (c && !strstr(h + 1, "\nHEALTHCHECK ") && !strstr(c + 1, CIBLE))
		p = atoi(c + sizeof CIBLE - 1);
	free(t);
	return p;
}

/* La sonde aboutit-elle avec ce bloc « listen: » ? Vrai si une entrée écoute sur `p`, sur toutes les adresses,
 * sans TLS ni ligne PROXY (une simple connexion y est normale). */
static bool sonde_ouverte(const char *bloc, size_t n, int p)
{
	bool port_ok = false, ip_ok = false, autre = false, ouverte = false;
	for (const char *l = bloc, *f = bloc + n; l < f;) {
		const char *nl = memchr(l, '\n', (size_t)(f - l));
		int k = nl ? (int)(nl - l) : (int)(f - l);
		char ligne[256], cle[64], v[128];
		snprintf(ligne, sizeof ligne, "%.*s", k, l);
		l += (size_t)k + 1;
		char *a = ligne + strspn(ligne, " ");
		if (*a == '#')
			continue;
		if (*a == '-') {
			ouverte |= port_ok && ip_ok && !autre;
			port_ok = ip_ok = autre = false;
			a++;
		}
		if (sscanf(a, " %63[^: ]: %127s", cle, v) != 2)
			continue;
		if (!strcmp(cle, "port"))
			port_ok = atoi(v) == p;
		else if (!strcmp(cle, "ip"))
			ip_ok = !strcmp(v, "0.0.0.0");
		else if (!strcmp(cle, "tls") || !strcmp(cle, "proxy_protocol"))
			autre |= !strcmp(v, "true");
	}
	return ouverte || (port_ok && ip_ok && !autre);
}

static int analyser(const char *texte, mh_castreg_changement *ch, char *err)
{
	json_t *v = json_loads(texte, JSON_DECODE_ANY, nullptr);
	int r = mh_castreg_put_analyser(v, ch, err, 256);
	json_decref(v);
	return r;
}

static char *lire(const char *p)
{
	size_t n;
	return mh_castreg_lire_fichier(p, &n);
}

/* Certificat auto-signé de test : clé EC en mémoire, seul le certificat est écrit. */
static bool certificat(const char *chemin, long jours)
{
	EVP_PKEY *k = EVP_EC_gen("P-256");
	X509 *x = X509_new();
	bool ok = k && x && ASN1_INTEGER_set(X509_get_serialNumber(x), 1) && X509_gmtime_adj(X509_getm_notBefore(x), 0) &&
		  X509_time_adj_ex(X509_getm_notAfter(x), (int)jours, 0, nullptr) && X509_set_pubkey(x, k) &&
		  X509_NAME_add_entry_by_txt(X509_get_subject_name(x), "CN", MBSTRING_ASC, (const unsigned char *)"essai", -1, -1, 0) &&
		  X509_set_issuer_name(x, X509_get_subject_name(x)) && X509_sign(x, k, EVP_sha256()) > 0;
	FILE *f = ok ? fopen(chemin, "w") : nullptr;
	ok = f && PEM_write_X509(f, x);
	if (f)
		fclose(f);
	X509_free(x);
	EVP_PKEY_free(k);
	return ok;
}

static void reglages_modifiables(const char *dir)
{
	char err[256];
	mh_castreg_changement ch;
	/* Corps de PUT. */
	CHECK(analyser("{\"ports\":\"both\",\"wrong_passwords\":\"block_15min_10\",\"mfa\":\"staff\",\"silent_source_s\":30}", &ch, err) == 0);
	CHECK(ch.a_ports && ch.ports == MH_PORTS_DEUX && ch.a_mdp && ch.mots_de_passe == MH_MDP_15MIN_10);
	CHECK(ch.a_mfa && ch.mfa == MH_MFA_OPERATEURS && ch.a_muette && ch.muette_s == 30 && !ch.a_certificat);
	CHECK(analyser("{\"certificate\":\"auto\",\"ntrip_versions\":\"2.0\"}", &ch, err) == 0 && ch.certificat_auto && !ch.versions_toutes);
	CHECK(analyser("{\"ports\":\"443\"}", &ch, err) == 0 && ch.ports == MH_PORTS_443);
	CHECK(analyser("{\"wrong_passwords\":\"never\"}", &ch, err) == 0 && ch.mots_de_passe == MH_MDP_JAMAIS);
	CHECK(analyser("{}", &ch, err) != 0 && strstr(err, "aucun"));
	CHECK(analyser("[]", &ch, err) != 0 && strstr(err, "objet"));
	CHECK(analyser("null", &ch, err) != 0);
	CHECK(analyser("{\"ports\":\"8080\"}", &ch, err) != 0 && strstr(err, "ports"));
	CHECK(analyser("{\"ports\":2101}", &ch, err) != 0);
	CHECK(analyser("{\"silent_source_s\":45}", &ch, err) != 0 && strstr(err, "30 ou 60"));
	CHECK(analyser("{\"silent_source_s\":\"30\"}", &ch, err) != 0);
	CHECK(analyser("{\"mfa\":\"required\"}", &ch, err) != 0);
	CHECK(analyser("{\"auth_hash\":\"sha512\"}", &ch, err) != 0 && strstr(err, "auth_hash"));
	CHECK(analyser("{\"mfa\":\"staff\",\"x\\u0001\\\"y\":1}", &ch, err) != 0 && strstr(err, "x??y"));

	/* Valeur gardée. */
	mh_castreg_reglages r;
	static const char G[] = "{\"wrong_passwords\":\"never\",\"mfa\":\"staff\",\"silent_source_s\":30,"
				"\"ports_written_at\":\"2026-12-16T10:00:00.000Z\"}";
	CHECK(mh_castreg_reglages_lire(G, sizeof G - 1, &r));
	CHECK(r.mots_de_passe == MH_MDP_JAMAIS && r.mfa == MH_MFA_OPERATEURS && r.muette_s == 30);
	CHECK(!strcmp(r.ports_ecrit, "2026-12-16T10:00:00.000Z"));
	json_t *j = mh_castreg_reglages_json(&r);
	char *t = json_dumps(j, JSON_COMPACT | JSON_SORT_KEYS);
	CHECK(t && !strcmp(t, "{\"mfa\":\"staff\",\"ports_written_at\":\"2026-12-16T10:00:00.000Z\",\"silent_source_s\":30,"
			      "\"wrong_passwords\":\"never\"}"));
	free(t);
	json_decref(j);
	static const char G2[] = "{\"mfa\":\"x\",\"silent_source_s\":45,\"ports_written_at\":\"hier\"}";
	CHECK(mh_castreg_reglages_lire(G2, sizeof G2 - 1, &r));
	CHECK(r.mfa == MH_MFA_DEFAUT && r.muette_s == 0 && r.ports_ecrit[0] == 0 && r.mots_de_passe == MH_MDP_DEFAUT);
	CHECK(!mh_castreg_reglages_lire("[1]", 3, &r) && !mh_castreg_reglages_lire("{", 1, &r));

	/* Bloc balisé. */
	static const char Y[] = "# tête\n"
				"# début : géré par le hub\n"
				"listen:\n"
				"  - port:   2101\n"
				"    ip:     0.0.0.0\n"
				"  - port:   2103\n"
				"#  - port:   2102\n"
				"#    tls:    true\n"
				"# fin : géré par le hub  \n"
				"proxy: []\n";
	size_t d = 0, f = 0;
	CHECK(mh_castreg_bloc_trouver(Y, sizeof Y - 1, &d, &f) == 0 && !strncmp(Y + d, "listen:", 7) && !strncmp(Y + f, "# fin", 5));
	CHECK(mh_castreg_bloc_ports(Y + d, f - d) == MH_PORTS_2101);
	CHECK(mh_castreg_bloc_ports("listen:\n  - ip: 1\n    port: 2102\n    tls: true\n", 46) == MH_PORTS_443);
	CHECK(mh_castreg_bloc_ports("listen:\n  - port: 2103\n", 23) == MH_PORTS_INCONNU);
	CHECK(mh_castreg_bloc_ports("", 0) == MH_PORTS_INCONNU);
	CHECK(mh_castreg_bloc_trouver("listen:\n", 8, &d, &f) != 0);
	static const char DEUX[] = "# début : géré par le hub\n# début : géré par le hub\n# fin : géré par le hub\n";
	CHECK(mh_castreg_bloc_trouver(DEUX, sizeof DEUX - 1, &d, &f) != 0);
	static const char ENVERS[] = "# fin : géré par le hub\n# début : géré par le hub\n";
	CHECK(mh_castreg_bloc_trouver(ENVERS, sizeof ENVERS - 1, &d, &f) != 0);
	static const char DECALE[] = "  # début : géré par le hub\n# fin : géré par le hub\n";
	CHECK(mh_castreg_bloc_trouver(DECALE, sizeof DECALE - 1, &d, &f) != 0);
	/* Sonde du conteneur : ouverte dans les trois modes (boucle) et avec le caster.yaml du dépôt, celui d'une
	 * installation dont Vigie n'a jamais réglé les ports. Contre-épreuves : ports fermés, chiffrés ou à ligne PROXY. */
	int sonde = port_sonde();
	CHECK(sonde > 0);
	size_t dn = 0;
	char *depot = mh_castreg_lire_fichier("../../deploy/caster/caster.yaml", &dn);
	CHECK(depot && mh_castreg_bloc_trouver(depot, dn, &d, &f) == 0 && sonde_ouverte(depot + d, f - d, sonde));
	free(depot);
	for (int p = MH_PORTS_2101; p <= MH_PORTS_DEUX; p++) {
		mh_buf b, o;
		mh_buf_init(&b, 0);
		mh_buf_init(&o, 0);
		mh_castreg_bloc_ecrire((mh_ports)p, "/etc/rtkc/tls", &b);
		CHECK(mh_castreg_bloc_remplacer(Y, sizeof Y - 1, b.data, b.len, &o, err, sizeof err) == 0);
		CHECK(o.len > 30 && !strncmp(o.data, "# tête\n# début : géré par le hub\n", 33));
		CHECK(strstr(o.data, "proxy: []\n") && strstr(o.data, "# fin : géré par le hub  \n"));
		size_t d2, f2;
		CHECK(mh_castreg_bloc_trouver(o.data, o.len, &d2, &f2) == 0 && mh_castreg_bloc_ports(o.data + d2, f2 - d2) == (mh_ports)p);
		CHECK((strstr(o.data, "tls_private_key:            /etc/rtkc/tls/privkey.pem") != nullptr) == (p != MH_PORTS_2101));
		CHECK((strstr(o.data, "port:   2101") != nullptr) == (p != MH_PORTS_443));
		CHECK(sonde_ouverte(b.data, b.len, sonde));
		CHECK(sonde_ouverte(b.data, b.len, 2101) == (p != MH_PORTS_443));
		CHECK(!sonde_ouverte(b.data, b.len, 2102) && !sonde_ouverte(b.data, b.len, 2104));
		CHECK(strstr(o.data, "port:   2103") && strstr(o.data, "proxy_protocol: true"));
		mh_buf_free(&b);
		mh_buf_free(&o);
	}
	mh_buf o;
	mh_buf_init(&o, 0);
	CHECK(mh_castreg_bloc_remplacer("listen:\n", 8, "x\n", 2, &o, err, sizeof err) != 0 && strstr(err, "balises"));
	mh_buf_free(&o);

	/* Écriture atomique, copie « .precedent », droits gardés. */
	char p[512], prec[600];
	snprintf(p, sizeof p, "%s/caster.yaml", dir);
	snprintf(prec, sizeof prec, "%s.precedent", p);
	CHECK(mh_castreg_ecrire_fichier(p, "a", 1, "b", 1, err, sizeof err) != 0); /* fichier absent */
	ecrire(dir, "caster.yaml", Y, 1796385600, 0);
	CHECK(chmod(p, 0640) == 0);
	CHECK(mh_castreg_ecrire_fichier(p, Y, sizeof Y - 1, "neuf\n", 5, err, sizeof err) == 0);
	char *lu = lire(p), *lp = lire(prec);
	CHECK(lu && !strcmp(lu, "neuf\n") && lp && !strcmp(lp, Y));
	free(lu);
	free(lp);
	struct stat st;
	CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0640 && stat(prec, &st) == 0 && (st.st_mode & 0777) == 0640);
	/* Inscriptible : fichier et dossier ; absent, ou dossier absent : non. Sans les droits du
	 * dossier (seulement hors de root, qui passe outre les droits) : non. */
	CHECK(mh_castreg_inscriptible(p));
	char absent[600];
	snprintf(absent, sizeof absent, "%s/absent/caster.yaml", dir);
	CHECK(!mh_castreg_inscriptible(absent) && !mh_castreg_inscriptible(nullptr));
	if (geteuid() != 0) {
		CHECK(chmod(dir, 0555) == 0);
		CHECK(!mh_castreg_inscriptible(p));
		CHECK(chmod(dir, 0755) == 0);
		CHECK(chmod(p, 0440) == 0);
		CHECK(!mh_castreg_inscriptible(p));
		CHECK(chmod(p, 0640) == 0);
	}
	/* Aucun fichier temporaire laissé. */
	char cmd[700];
	snprintf(cmd, sizeof cmd, "ls %s | grep -c tmp- >/dev/null", dir);
	CHECK(system(cmd) != 0);
	unlink(prec);
	unlink(p);

	/* Date d'expiration d'un certificat fabriqué ici. */
	snprintf(p, sizeof p, "%s/fullchain.pem", dir);
	time_t avant = time(nullptr);
	CHECK(certificat(p, 70));
	time_t q = 0;
	CHECK(mh_castreg_cert_expire(p, &q, err, sizeof err) == 0);
	CHECK(q >= avant + 70 * 86400 - 5 && q <= time(nullptr) + 70 * 86400 + 5);
	ecrire(dir, "faux.pem", "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n", 0, 0);
	snprintf(prec, sizeof prec, "%s/faux.pem", dir);
	CHECK(mh_castreg_cert_expire(prec, &q, err, sizeof err) != 0 && strstr(err, "certificat"));
	CHECK(mh_castreg_cert_expire("/nonexistent/x.pem", &q, err, sizeof err) != 0 && strstr(err, "illisible"));
	unlink(prec);
	unlink(p);

	/* Vue : réglages lus dans caster.yaml, certificat présent, choix éteints. */
	mh_castreg_entree e = {.caster_host = "caster", .caster_port = 2101, .adm_port = 2103, .hashed_auth = true,
			       .reg = {.mots_de_passe = MH_MDP_JAMAIS, .mfa = MH_MFA_PERMIS, .muette_s = 60,
				       .ports_ecrit = "2026-12-16T10:00:00.000Z"},
			       .yaml_etat = MH_CASTREG_YAML_LU, .ports = MH_PORTS_2101, .tls_dir = "/srv/tls",
			       .tls_present = true, .cert_etat = 0, .cert_expire = 1802563200, .mfa_env = "optional",
			       .silent_env = 60, .recharge_connu = true, .recharge = 1796385600, .recharge_ms = 5};
	json_t *jr = json_pack("[{s:s, s:s, s:s, s:s, s:s}]", "at", "2026-12-16T10:00:00.000Z", "actor", "admin", "key",
			       "mfa", "from", "optional", "to", "staff");
	e.journal = jr;
	json_t *v = mh_castreg_vue(&e);
	json_decref(jr);
	CHECK(v && !strcmp(s(v, "reloaded_at"), "2026-12-04T12:00:00.005Z"));
	CHECK(json_array_size(json_object_get(v, "journal")) == 1);
	const json_t *rp = reglage_de(v, "ports"), *rc = reglage_de(v, "certificate"), *rn = reglage_de(v, "ntrip_versions");
	const json_t *rm = reglage_de(v, "wrong_passwords"), *rf = reglage_de(v, "mfa"), *rs = reglage_de(v, "silent_source_s");
	CHECK(rp && !strcmp(s(rp, "current"), "2101") && json_is_true(json_object_get(rp, "editable")));
	CHECK(rp && !strcmp(s(rp, "written_at"), "2026-12-16T10:00:00.000Z") && !strcmp(s(rp, "applies"), "caster_restart"));
	CHECK(rc && !strcmp(s(json_object_get(rc, "file"), "not_after"), "2027-02-14T00:00:00.000Z"));
	CHECK(rc && json_is_false(json_object_get(json_array_get(json_object_get(rc, "choices"), 0), "available")));
	CHECK(rc && !strcmp(s(json_array_get(json_object_get(rc, "choices"), 0), "reason"), "production_certificate_off"));
	CHECK(rn && json_is_false(json_object_get(rn, "editable")) && !strcmp(s(rn, "reason"), "no_caster_key"));
	CHECK(rm && !strcmp(s(rm, "current"), "never") && !strcmp(s(rm, "source"), "setting"));
	CHECK(rf && !strcmp(s(rf, "current"), "optional") && rs && json_integer_value(json_object_get(rs, "current")) == 60);
	CHECK(rs && !strcmp(s(rs, "action"), "signal"));
	/* À changer : ports (both), mots de passe, double authentification, source muette ; pas le
	 * certificat (automatique éteint). */
	CHECK(json_array_size(json_object_get(v, "to_apply")) == 4 && json_array_size(json_object_get(v, "diff")) == 4);
	CHECK(!strcmp(s(json_array_get(json_object_get(v, "to_apply"), 0), "key"), "ports"));
	json_decref(v);
	/* HUB_MFA=required sans réglage : valeur « required » montrée, éteinte ici ; HUB_CASTER_YAML
	 * vide : ports éteints avec leur raison ; ALERT_SILENT_AFTER_S=120 montré. */
	e.reg = (mh_castreg_reglages){.mots_de_passe = MH_MDP_DEFAUT, .mfa = MH_MFA_DEFAUT};
	e.mfa_env = "required";
	e.silent_env = 120;
	e.yaml_etat = MH_CASTREG_YAML_NON_REGLE;
	e.journal = nullptr;
	v = mh_castreg_vue(&e);
	rp = reglage_de(v, "ports");
	rf = reglage_de(v, "mfa");
	rs = reglage_de(v, "silent_source_s");
	CHECK(rp && json_is_null(json_object_get(rp, "current")) && json_is_false(json_object_get(rp, "editable")));
	CHECK(rp && !strcmp(s(rp, "reason"), "caster_yaml_unset"));
	CHECK(rf && !strcmp(s(rf, "current"), "required") && json_array_size(json_object_get(rf, "choices")) == 3);
	CHECK(rs && json_integer_value(json_object_get(rs, "current")) == 120 && json_array_size(json_object_get(rs, "choices")) == 3);
	CHECK(!strcmp(s(reglage_de(v, "wrong_passwords"), "current"), "progressive"));
	CHECK(json_array_size(json_object_get(v, "journal")) == 0);
	json_decref(v);
	CHECK(!strcmp(mh_castreg_yaml_raison(MH_CASTREG_YAML_BALISES), "caster_yaml_markers_missing") &&
	      mh_castreg_yaml_raison(MH_CASTREG_YAML_LU) == nullptr);
	CHECK(!strcmp(mh_castreg_yaml_raison(MH_CASTREG_YAML_LECTURE), "caster_yaml_readonly"));
	/* Bloc lu mais fichier non inscriptible : ports montrés (valeur en service), non modifiables,
	 * avec leur raison ; rien à changer pour « Prendre les choix recommandés ». Sans fichier du
	 * certificat : aucun certificat coché (current null), « fichier fourni » éteint avec sa raison. */
	e.yaml_etat = MH_CASTREG_YAML_LECTURE;
	e.ports = MH_PORTS_2101;
	e.tls_present = false;
	e.cert_etat = 1;
	v = mh_castreg_vue(&e);
	rp = reglage_de(v, "ports");
	rc = reglage_de(v, "certificate");
	CHECK(rp && !strcmp(s(rp, "current"), "2101") && json_is_false(json_object_get(rp, "editable")));
	CHECK(rp && !strcmp(s(rp, "reason"), "caster_yaml_readonly") && !strcmp(s(rp, "source"), "caster_yaml"));
	CHECK(rc && json_is_null(json_object_get(rc, "current")));
	CHECK(rc && json_is_false(json_object_get(json_array_get(json_object_get(rc, "choices"), 1), "available")));
	CHECK(rc && !strcmp(s(json_array_get(json_object_get(rc, "choices"), 1), "reason"), "tls_files_missing"));
	size_t ia;
	const json_t *xa;
	json_array_foreach(json_object_get(v, "to_apply"), ia, xa) CHECK(strcmp(s(xa, "key"), "ports") && strcmp(s(xa, "key"), "certificate"));
	json_decref(v);
	/* Avec le certificat : « fichier fourni » coché et permis. */
	e.tls_present = true;
	e.cert_etat = 0;
	v = mh_castreg_vue(&e);
	rc = reglage_de(v, "certificate");
	CHECK(rc && !strcmp(s(rc, "current"), "file"));
	CHECK(rc && json_is_true(json_object_get(json_array_get(json_object_get(rc, "choices"), 1), "available")));
	json_decref(v);

	/* Que faire d'une source muette : « cut » éteint sans HUB_CASTER_COUPURE_AUTO=1, même gardé. */
	CHECK(analyser("{\"silent_source_action\":\"cut\"}", &ch, err) == 0 && ch.a_action && ch.action == MH_MUETTE_COUPER);
	CHECK(analyser("{\"silent_source_action\":\"signal\"}", &ch, err) == 0 && ch.action == MH_MUETTE_SIGNALER);
	CHECK(analyser("{\"silent_source_action\":\"kill\"}", &ch, err) != 0 && strstr(err, "silent_source_action"));
	CHECK(analyser("{\"silent_source_action\":1}", &ch, err) != 0);
	static const char G3[] = "{\"silent_source_action\":\"cut\"}";
	CHECK(mh_castreg_reglages_lire(G3, sizeof G3 - 1, &r) && r.muette_action == MH_MUETTE_COUPER);
	j = mh_castreg_reglages_json(&r);
	t = json_dumps(j, JSON_COMPACT | JSON_SORT_KEYS);
	CHECK(t && !strcmp(t, G3));
	free(t);
	json_decref(j);
	static const char G4[] = "{\"silent_source_action\":\"autre\"}";
	CHECK(mh_castreg_reglages_lire(G4, sizeof G4 - 1, &r) && r.muette_action == MH_MUETTE_SIGNALER);
	CHECK(mh_castreg_coupure_permise("1") && !mh_castreg_coupure_permise(nullptr) && !mh_castreg_coupure_permise("") &&
	      !mh_castreg_coupure_permise("oui") && !mh_castreg_coupure_permise("1 "));
	e.reg = (mh_castreg_reglages){.mots_de_passe = MH_MDP_DEFAUT, .mfa = MH_MFA_DEFAUT, .muette_action = MH_MUETTE_COUPER};
	e.coupure_permise = false;
	v = mh_castreg_vue(&e);
	const json_t *ra = reglage_de(v, "silent_source_action");
	CHECK(ra && !strcmp(s(ra, "current"), "signal") && !strcmp(s(ra, "stored"), "cut") && !strcmp(s(ra, "recommended"), "signal"));
	CHECK(ra && json_is_false(json_object_get(json_array_get(json_object_get(ra, "choices"), 1), "available")));
	CHECK(ra && !strcmp(s(json_array_get(json_object_get(ra, "choices"), 1), "reason"), "owner_consent_required"));
	CHECK(!strcmp(s(reglage_de(v, "silent_source_s"), "action"), "signal"));
	json_decref(v);
	e.coupure_permise = true;
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "silent_source_action");
	CHECK(ra && !strcmp(s(ra, "current"), "cut") && json_is_true(json_object_get(json_array_get(json_object_get(ra, "choices"), 1), "available")));
	CHECK(!strcmp(s(reglage_de(v, "silent_source_s"), "action"), "cut"));
	/* Différent du recommandé (signaler) : dans diff et to_apply. */
	bool vu = false;
	for (size_t i = 0; i < json_array_size(json_object_get(v, "to_apply")); i++)
		vu = vu || !strcmp(s(json_array_get(json_object_get(v, "to_apply"), i), "key"), "silent_source_action");
	CHECK(vu);
	json_decref(v);

	/* Journal détaillé : éteint d'origine, allumé jusqu'à une date, jamais recommandé. */
	CHECK(analyser("{\"log_detail\":\"24h\"}", &ch, err) == 0 && ch.a_detail && ch.detail == MH_DETAIL_24H);
	CHECK(analyser("{\"log_detail\":\"off\"}", &ch, err) == 0 && ch.a_detail && ch.detail == MH_DETAIL_ETEINT);
	CHECK(analyser("{\"log_detail\":\"always\"}", &ch, err) == 0 && ch.a_detail && ch.detail == MH_DETAIL_PERMANENT);
	CHECK(analyser("{\"log_detail\":\"Always\"}", &ch, err) != 0 && analyser("{\"log_detail\":true}", &ch, err) != 0);
	CHECK(analyser("{\"log_detail\":\"7d\"}", &ch, err) != 0 && strstr(err, "log_detail"));
	CHECK(analyser("{\"log_detail\":24}", &ch, err) != 0);
	static const char G5[] = "{\"log_detail_until\":\"2026-12-17T10:00:00.000Z\"}";
	CHECK(mh_castreg_reglages_lire(G5, sizeof G5 - 1, &r) && !strcmp(r.detail_fin, "2026-12-17T10:00:00.000Z"));
	j = mh_castreg_reglages_json(&r);
	t = json_dumps(j, JSON_COMPACT);
	CHECK(t && !strcmp(t, G5));
	free(t);
	json_decref(j);
	static const char G6[] = "{\"log_detail_until\":\"toujours\"}";
	CHECK(mh_castreg_reglages_lire(G6, sizeof G6 - 1, &r) && !r.detail_fin[0] && r.detail == MH_DETAIL_ETEINT);
	/* En permanence : gardé tel quel. Valeur inconnue (version plus récente) : éteint, même avec une date. */
	static const char G7[] = "{\"log_detail\":\"always\"}";
	CHECK(mh_castreg_reglages_lire(G7, sizeof G7 - 1, &r) && r.detail == MH_DETAIL_PERMANENT && !r.detail_fin[0]);
	j = mh_castreg_reglages_json(&r);
	t = json_dumps(j, JSON_COMPACT);
	CHECK(t && !strcmp(t, G7));
	free(t);
	json_decref(j);
	static const char *const G8[] = {"{\"log_detail\":\"7d\"}", "{\"log_detail\":true}",
					 "{\"log_detail\":\"7d\",\"log_detail_until\":\"2026-12-17T10:00:00.000Z\"}"};
	for (size_t i = 0; i < sizeof G8 / sizeof *G8; i++)
		CHECK(mh_castreg_reglages_lire(G8[i], strlen(G8[i]), &r) && r.detail == MH_DETAIL_ETEINT && !r.detail_fin[0]);
	CHECK(!strcmp(mh_castreg_detail_nom(MH_DETAIL_ETEINT), "off") && !strcmp(mh_castreg_detail_nom(MH_DETAIL_24H), "24h") &&
	      !strcmp(mh_castreg_detail_nom(MH_DETAIL_PERMANENT), "always") && !mh_castreg_detail_nom((mh_detail)3));
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "log_detail");
	CHECK(ra && !strcmp(s(ra, "current"), "off") && json_is_null(json_object_get(ra, "until")));
	CHECK(ra && !strcmp(s(json_array_get(json_object_get(ra, "choices"), 1), "reason"), "caster_restart_needed"));
	CHECK(ra && json_array_size(json_object_get(ra, "choices")) == 3);
	const json_t *toujours = json_array_get(json_object_get(ra, "choices"), 2);
	CHECK(!strcmp(s(toujours, "value"), "always") && json_is_false(json_object_get(toujours, "available")) &&
	      !strcmp(s(toujours, "reason"), "caster_restart_needed"));
	json_decref(v);
	e.detail_permis = true;
	e.detail = MH_DETAIL_24H;
	memcpy(e.reg.detail_fin, "2026-12-17T10:00:00.000Z", 25);
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "log_detail");
	CHECK(ra && !strcmp(s(ra, "current"), "24h") && !strcmp(s(ra, "until"), "2026-12-17T10:00:00.000Z"));
	CHECK(ra && !strcmp(s(ra, "recommended"), "off") && json_is_null(json_object_get(json_array_get(json_object_get(ra, "choices"), 1), "reason")));
	json_decref(v);
	/* En permanence : aucune date de fin, et la recommandation reste « Réduites ». */
	e.detail = MH_DETAIL_PERMANENT;
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "log_detail");
	CHECK(ra && !strcmp(s(ra, "current"), "always") && json_is_null(json_object_get(ra, "until")));
	CHECK(ra && !strcmp(s(ra, "recommended"), "off") && !strcmp(s(ra, "source"), "setting"));
	json_decref(v);
	/* Correction GPS L2 : éteinte d'origine, gardée en base seulement allumée, éteinte sans sa place. */
	CHECK(analyser("{\"gps_l2_correction\":\"on\"}", &ch, err) == 0 && ch.a_l2 && ch.l2);
	CHECK(analyser("{\"gps_l2_correction\":\"off\"}", &ch, err) == 0 && ch.a_l2 && !ch.l2);
	CHECK(analyser("{\"gps_l2_correction\":true}", &ch, err) != 0 && strstr(err, "gps_l2_correction"));
	static const char L_ON[] = "{\"gps_l2_correction\":\"on\"}", L_VRAI[] = "{\"gps_l2_correction\":true}";
	CHECK(mh_castreg_reglages_lire(L_VRAI, sizeof L_VRAI - 1, &r) && !r.l2);
	CHECK(mh_castreg_reglages_lire(L_ON, sizeof L_ON - 1, &r) && r.l2);
	v = mh_castreg_reglages_json(&r);
	CHECK(json_object_size(v) == 1 && !strcmp(s(v, "gps_l2_correction"), "on"));
	json_decref(v);
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "gps_l2_correction");
	CHECK(ra && !strcmp(s(ra, "current"), "off") && !strcmp(s(ra, "recommended"), "off") && !strcmp(s(ra, "tab"), "limites"));
	CHECK(ra && !strcmp(s(json_array_get(json_object_get(ra, "choices"), 1), "reason"), "caster_restart_needed"));
	json_decref(v);
	/* Allumée en base, mais le caster ne la fait pas encore : le réglage dit pourquoi. */
	e.reg.l2 = true;
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "gps_l2_correction");
	CHECK(ra && !strcmp(s(ra, "current"), "on") && !strcmp(s(ra, "reason"), "caster_restart_needed"));
	json_decref(v);
	e.l2_permis = true;
	v = mh_castreg_vue(&e);
	ra = reglage_de(v, "gps_l2_correction");
	CHECK(ra && json_is_null(json_object_get(ra, "reason")));
	CHECK(ra && !strcmp(s(ra, "current"), "on") && !strcmp(s(ra, "source"), "setting") &&
	      json_is_true(json_object_get(json_array_get(json_object_get(ra, "choices"), 1), "available")));
	json_decref(v);
}

/* Suivi des sources muettes (castreg_muette.c). */
static void muettes(void)
{
	mh_muette m = {0};
	mh_muette_coupe out[4];
	size_t nc = 9;
	mh_muette_session v[3] = {{.id = 1, .mp = "MIEN1", .mpn = 5, .rx = 100, .eligible = true},
				  {.id = 2, .mp = "MIEN2", .mpn = 5, .rx = 50, .eligible = false},
				  {.id = 3, .mp = "MIEN3xyz", .mpn = 5, .rx = 7, .eligible = true}};
	/* Première vue : rien à couper, même muette depuis longtemps d'après le caster. */
	CHECK(mh_muette_tour(&m, v, 3, 0, 30000, true, out, 4, &nc) == 0 && nc == 0 && m.ns == 3);
	/* 25 s : sous le seuil. MIEN3 reçoit des octets. */
	v[2].rx = 8;
	CHECK(mh_muette_tour(&m, v, 3, 25000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	/* 30 s : MIEN1 muette depuis 30 s → coupée ; MIEN2 non éligible (quarantaine…) ; MIEN3 vient de recevoir. */
	CHECK(mh_muette_tour(&m, v, 3, 30000, 30000, true, out, 4, &nc) == 0 && nc == 1);
	CHECK(out[0].id == 1 && !strcmp(out[0].mp, "MIEN1") && out[0].muette_ms == 30000 && out[0].rx == 100);
	/* Le caster n'a pas coupé (même session) : pas de deuxième coupure dans la minute. MIEN3 n'est
	 * plus éligible (mise en quarantaine) : jamais coupée, même muette. */
	v[2].eligible = false;
	CHECK(mh_muette_tour(&m, v, 3, 65000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	/* Reconnexion muette (nouvelle session, même point de montage) : toujours pas avant une minute. */
	v[0].id = 11;
	CHECK(mh_muette_tour(&m, v, 3, 70000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	CHECK(mh_muette_tour(&m, v, 3, 89000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	/* Plus d'une minute après la coupure, muette depuis 30 s : coupée de nouveau. */
	CHECK(mh_muette_tour(&m, v, 3, 100000, 30000, true, out, 4, &nc) == 0 && nc == 1 && out[0].id == 11);
	/* Coupure non permise (réglage, maintenance) : suivi seulement. */
	CHECK(mh_muette_tour(&m, v, 3, 500000, 30000, false, out, 4, &nc) == 0 && nc == 0);
	/* Sessions disparues : oubliées. */
	CHECK(mh_muette_tour(&m, v, 1, 500000, 30000, true, out, 4, &nc) == 0 && m.ns == 1);
	/* Point de montage vide ou trop long : jamais coupé. */
	char lp[MH_MUETTE_MP_MAX + 2];
	memset(lp, 'A', sizeof lp);
	mh_muette_session w[2] = {{.id = 20, .mp = lp, .mpn = sizeof lp, .rx = 1, .eligible = true},
				  {.id = 21, .mp = nullptr, .mpn = 0, .rx = 1, .eligible = true}};
	CHECK(mh_muette_tour(&m, w, 2, 0, 30000, true, out, 4, &nc) == 0);
	CHECK(mh_muette_tour(&m, w, 2, 999000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	mh_muette_free(&m);
	CHECK(m.ns == 0 && m.s == nullptr);

	/* Fenêtre de maintenance en cours (couper faux) : jamais de coupure, même muette depuis
	 * longtemps ; le délai repart de zéro à chaque relevé de la fenêtre, donc après sa fin la
	 * source muette n'est coupée qu'au bout d'un délai complet. */
	mh_muette_session u[1] = {{.id = 30, .mp = "MIEN1", .mpn = 5, .rx = 100, .eligible = true}};
	CHECK(mh_muette_tour(&m, u, 1, 0, 30000, false, out, 4, &nc) == 0 && nc == 0);
	CHECK(mh_muette_tour(&m, u, 1, 30000, 30000, false, out, 4, &nc) == 0 && nc == 0);
	CHECK(mh_muette_tour(&m, u, 1, 600000, 30000, false, out, 4, &nc) == 0 && nc == 0);
	/* Fin de la fenêtre à 600 s : pas coupée à 610 s ni à 629 s, coupée à 630 s. */
	CHECK(mh_muette_tour(&m, u, 1, 610000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	CHECK(mh_muette_tour(&m, u, 1, 629000, 30000, true, out, 4, &nc) == 0 && nc == 0);
	CHECK(mh_muette_tour(&m, u, 1, 630000, 30000, true, out, 4, &nc) == 0 && nc == 1 && out[0].id == 30 &&
	      out[0].muette_ms == 30000);
	mh_muette_free(&m);
}

int main(void)
{
	char dir[] = "/tmp/test-castreg-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);

	/* Dates. */
	char d[32];
	CHECK(mh_castreg_date(0, 0, d) && !strcmp(d, "1970-01-01T00:00:00.000Z"));
	CHECK(mh_castreg_date(1796385600, 7, d) && !strcmp(d, "2026-12-04T12:00:00.007Z"));
	CHECK(!mh_castreg_date(0, 1000, d) && !mh_castreg_date(0, -1, d));

	/* Dossier vide : rien de présent, pas d'heure de sourcetable. */
	mh_castreg_entree e = {.caster_host = "caster", .caster_port = 2101, .adm_port = 2101, .hashed_auth = true,
			       .reg = {.mots_de_passe = MH_MDP_DEFAUT, .mfa = MH_MFA_DEFAUT},
			       .yaml_etat = MH_CASTREG_YAML_NON_REGLE, .ports = MH_PORTS_INCONNU, .tls_dir = "/etc/rtkc/tls",
			       .cert_etat = 1, .mfa_env = "optional", .silent_env = 60};
	mh_castreg_fichiers(dir, &e);
	for (size_t i = 0; i < MH_CASTREG_NFICHIERS; i++)
		CHECK(!e.fichiers[i].present && e.fichiers[i].nom);
	json_t *v = mh_castreg_vue(&e);
	CHECK(v && json_is_null(json_object_get(v, "sourcetable_at")));
	CHECK(json_is_true(json_object_get(v, "editable")));
	CHECK(json_array_size(json_object_get(v, "files")) == 4);
	CHECK(json_array_size(json_object_get(v, "files")) == 4 &&
	      !strcmp(s(json_array_get(json_object_get(v, "files"), 3), "name"), "rover.auth"));
	CHECK(!strcmp(s(json_array_get(json_object_get(v, "files"), 0), "name"), "sourcetable.dat"));
	CHECK(json_is_null(json_object_get(json_array_get(json_object_get(v, "files"), 0), "bytes")));
	/* Défaut du hub : sha512, rien à changer. */
	const json_t *r0 = json_array_get(json_object_get(v, "settings"), 0);
	CHECK(!strcmp(s(r0, "key"), "auth_hash") && !strcmp(s(r0, "variable"), "CASTER_AUTH_HASH"));
	CHECK(!strcmp(s(r0, "current"), "sha512") && !strcmp(s(r0, "recommended"), "sha512"));
	CHECK(!strcmp(s(r0, "source"), "default") && json_is_false(json_object_get(r0, "editable")));
	/* Défauts : verrou progressif, HUB_MFA permis, 60 s ; recommandés : 15 min après 10 essais,
	 * demandé aux administrateurs, 30 s ; ports non lus (HUB_CASTER_YAML vide) ; certificat
	 * automatique éteint, donc ni différence ni changement pour lui. */
	CHECK(json_array_size(json_object_get(v, "diff")) == 3);
	CHECK(json_array_size(json_object_get(v, "to_apply")) == 3);
	CHECK(!strcmp(s(json_array_get(json_object_get(v, "to_apply"), 0), "key"), "wrong_passwords"));
	CHECK(json_is_null(json_object_get(v, "reloaded_at")) && json_array_size(json_object_get(v, "journal")) == 0);
	CHECK(!strcmp(s(json_object_get(v, "current"), "auth_hash"), "sha512"));
	CHECK(json_is_null(json_object_get(json_object_get(v, "current"), "public_host")));
	CHECK(!strcmp(s(json_object_get(v, "recommended"), "auth_hash"), "sha512"));
	/* Ports : même port pour NTRIP et l'administration ; public = CASTER_PORT sans adresse. */
	CHECK(json_array_size(json_object_get(v, "ports")) == 3);
	CHECK(!strcmp(s(port(v, 0), "role"), "ntrip") && json_integer_value(json_object_get(port(v, 0), "port")) == 2101);
	CHECK(json_is_false(json_object_get(port(v, 0), "tls")) && !strcmp(s(port(v, 0), "host"), "caster"));
	CHECK(!strcmp(s(port(v, 1), "role"), "admin") && !strcmp(s(port(v, 1), "setting"), "CASTER_ADM_PORT"));
	CHECK(!strcmp(s(port(v, 2), "role"), "public") && json_is_null(json_object_get(port(v, 2), "host")));
	CHECK(json_integer_value(json_object_get(port(v, 2), "port")) == 2101);
	CHECK(json_is_null(json_object_get(port(v, 2), "tls")) && !strcmp(s(port(v, 2), "setting"), "CASTER_PORT"));
	json_decref(v);

	/* Fichiers écrits : heure de la sourcetable = sa date de modification ; un dossier nommé
	 * comme un fichier ne compte pas. */
	ecrire(dir, "sourcetable.dat", "STR;A;\nENDSOURCETABLE\r\n", 1796385600, 123456789);
	ecrire(dir, "source.auth", "x\n", 1796385000, 0);
	char sous[512];
	snprintf(sous, sizeof sous, "%s/blocklist", dir);
	CHECK(mkdir(sous, 0700) == 0);
	e = (mh_castreg_entree){.reg = {.mots_de_passe = MH_MDP_15MIN_10, .mfa = MH_MFA_OPERATEURS, .muette_s = 30},
				.yaml_etat = MH_CASTREG_YAML_LU, .ports = MH_PORTS_2101, .tls_dir = "/etc/rtkc/tls",
				.cert_etat = 1, .mfa_env = "required", .silent_env = 120,
				.caster_host = "caster.local",
				.caster_port = 2101,
				.adm_port = 2102,
				.hashed_auth = false,
				.auth_env = "off",
				.public_host = "rtk.example.org",
				.has_public_port = true,
				.public_port = 443};
	mh_castreg_fichiers(dir, &e);
	CHECK(e.fichiers[0].present && e.fichiers[0].octets == 23 && e.fichiers[0].modifie_ms == 123);
	CHECK(e.fichiers[1].present && !e.fichiers[2].present);
	v = mh_castreg_vue(&e);
	CHECK(v && !strcmp(s(v, "sourcetable_at"), "2026-12-04T12:00:00.123Z"));
	const json_t *f1 = json_array_get(json_object_get(v, "files"), 1);
	CHECK(!strcmp(s(f1, "updated_at"), "2026-12-04T11:50:00.000Z") && json_integer_value(json_object_get(f1, "bytes")) == 2);
	CHECK(json_is_false(json_object_get(json_array_get(json_object_get(v, "files"), 2), "present")));
	/* Mots de passe en clair, fixé par la variable : la différence dit quoi changer. */
	r0 = json_array_get(json_object_get(v, "settings"), 0);
	CHECK(!strcmp(s(r0, "current"), "off") && !strcmp(s(r0, "source"), "env"));
	const json_t *d0 = json_array_get(json_object_get(v, "diff"), 0);
	/* Différences : mots de passe des sources (variable, pas dans to_apply) ; ports 2101 sans les
	 * fichiers du certificat : « both » ne peut pas être en service, pas de différence. */
	CHECK(json_array_size(json_object_get(v, "diff")) == 1 && !strcmp(s(d0, "variable"), "CASTER_AUTH_HASH"));
	CHECK(json_array_size(json_object_get(v, "to_apply")) == 0);
	CHECK(!strcmp(s(d0, "current"), "off") && !strcmp(s(d0, "recommended"), "sha512"));
	CHECK(json_integer_value(json_object_get(port(v, 1), "port")) == 2102);
	CHECK(!strcmp(s(port(v, 1), "setting"), "CASTER_ADM_PORT"));
	CHECK(!strcmp(s(port(v, 2), "host"), "rtk.example.org") && json_integer_value(json_object_get(port(v, 2), "port")) == 443);
	CHECK(!strcmp(s(port(v, 2), "setting"), "HUB_PUBLIC_CASTER_PORT"));
	CHECK(!strcmp(s(json_object_get(v, "current"), "public_host"), "rtk.example.org"));
	json_decref(v);

	/* Dossier absent ou non donné : rien de présent, pas d'erreur. */
	mh_castreg_fichiers("/nonexistent/castreg", &e);
	CHECK(!e.fichiers[0].present && !e.fichiers[1].present);
	mh_castreg_fichiers(nullptr, &e);
	CHECK(!e.fichiers[0].present);

	reglages_modifiables(dir);
	muettes();

	char p[512];
	snprintf(p, sizeof p, "%s/sourcetable.dat", dir);
	unlink(p);
	snprintf(p, sizeof p, "%s/source.auth", dir);
	unlink(p);
	rmdir(sous);
	rmdir(dir);
	printf("test_castreg : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
