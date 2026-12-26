// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du chargement de caster.yaml (docs/contrats/caster-yaml.md), dont tous les fichiers
// réels connus (tests/donnees/). À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config/config.h"
#include "config/yaml.h"
#include "harnais.h"

#define DONNEES "tests/donnees/"

[[nodiscard]] static bool charger_fichier(const char *nom, struct caster_config *cfg)
{
	struct erreur err;
	bool ok = config_lire_fichier(nom, cfg, &err);
	if (!ok) {
		fprintf(stderr, "    %s:%lu: %s\n", nom, err.ligne, err.texte);
	}
	return ok;
}

// Concatène deux fichiers comme deploy/caster/entrypoint.sh (une ligne vide entre les deux).
// *cfg est toujours écrit, même en cas d'échec (vide : listen nul), comme config_lire_fichier :
// l'appelant peut le lire sans risque.
[[nodiscard]] static bool charger_concatenation(const char *a, const char *b, struct caster_config *cfg)
{
	*cfg = (struct caster_config){};
	size_t ta;
	size_t tb;
	char *ca = harnais_lire_fichier(a, &ta);
	char *cb = harnais_lire_fichier(b, &tb);
	bool ok = false;
	if (ca != nullptr && cb != nullptr) {
		char *tout = malloc(ta + tb + 1);
		if (tout != nullptr) {
			memcpy(tout, ca, ta);
			tout[ta] = '\n';
			memcpy(tout + ta + 1, cb, tb);
			struct erreur err;
			ok = config_lire_texte(tout, ta + tb + 1, cfg, &err);
			if (!ok) {
				fprintf(stderr, "    %s + %s:%lu: %s\n", a, b, err.ligne, err.texte);
			}
			free(tout);
		}
	}
	free(ca);
	free(cb);
	return ok;
}

static void refuse_n(const char *texte, unsigned long ligne, const char *fragment, const char *fichier,
		     int ligne_source)
{
	struct caster_config cfg;
	struct erreur err;
	bool ok = config_lire_texte(texte, strlen(texte), &cfg, &err);
	harnais_verifier(!ok, "configuration refusée", fichier, ligne_source);
	if (ok) {
		config_liberer(&cfg);
		return;
	}
	harnais_verifier_entiers((long long)err.ligne, (long long)ligne, "ligne de l'erreur", fichier,
				 ligne_source);
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
	// Échec : la structure est vide, rien à libérer.
	harnais_verifier(cfg.listen == nullptr && cfg.avertissements == nullptr && cfg.log == nullptr,
			 "configuration vide après échec", fichier, ligne_source);
}

#define REFUSE(texte, ligne, fragment) refuse_n((texte), (ligne), (fragment), __FILE__, __LINE__)

#define ECOUTE "listen:\n  - ip: 127.0.0.1\n"

// ---------------------------------------------------------------------------------------------
// Fichiers réels

static void essai_deploy(void)
{
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "deploy-caster.yaml", &c));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_listen, 3);
	VERIFIE_CHAINES(c.listen[0].ip, "0.0.0.0");
	VERIFIE_ENTIERS(c.listen[0].port, 2101);
	VERIFIE(c.listen[0].no_adm && !c.listen[0].proxy_protocol);
	VERIFIE_ENTIERS(c.listen[1].port, 2103);
	VERIFIE(!c.listen[1].no_adm);
	VERIFIE_ENTIERS(c.listen[2].port, 2104);
	VERIFIE(c.listen[2].no_adm && c.listen[2].proxy_protocol);
	VERIFIE_ENTIERS(c.listen[2].queue_size, 2000);
	VERIFIE_ENTIERS(c.nb_proxy, 1);
	VERIFIE_CHAINES(c.proxy[0].host, "crtk.net");
	VERIFIE_ENTIERS(c.proxy[0].port, 2101);
	VERIFIE_ENTIERS(c.proxy[0].table_refresh_delay, 600);
	VERIFIE(c.proxy[0].filter_file == nullptr);
	VERIFIE_ENTIERS(c.nb_trusted_http_proxy, 1);
	VERIFIE_CHAINES(c.trusted_http_proxy[0], "172.31.254.2/32");
	VERIFIE_CHAINES(c.host_auth_file, "/etc/rtkc/host.auth");
	VERIFIE_CHAINES(c.blocklist_file, "/etc/rtkc/generated/blocklist");
	VERIFIE_CHAINES(c.source_auth_file, "/etc/rtkc/generated/source.auth");
	VERIFIE_CHAINES(c.sourcetable_file, "/etc/rtkc/generated/sourcetable.dat");
	VERIFIE_CHAINES(c.access_log, "/dev/stdout");
	VERIFIE_CHAINES(c.log, "/dev/stderr");
	VERIFIE_ENTIERS(c.log_level, NIVEAU_INFO);
	VERIFIE(c.hysteresis_m == 500.0);
	VERIFIE_ENTIERS(c.backlog_socket, 114688);
	VERIFIE_ENTIERS(c.backlog_evbuffer, 16384);
	VERIFIE_CHAINES(c.admin_user, "admin");
	VERIFIE_ENTIERS(c.nb_vbs, 0);
	VERIFIE_ENTIERS(c.nb_avertissements, 0);
	config_liberer(&c);
}

static void essai_deploy_avec_vbs(void)
{
	struct caster_config c;
	VERIFIE(charger_concatenation(DONNEES "deploy-caster.yaml", DONNEES "deploy-caster-vbs.yaml", &c));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_listen, 3);
	VERIFIE_ENTIERS(c.nb_vbs, 1);
	VERIFIE_CHAINES(c.vbs[0].host, "vbsd");
	VERIFIE_ENTIERS(c.vbs[0].port, 2102);
	VERIFIE(c.vbs[0].vbs_min_km == 13.0 && c.vbs[0].vbs_max_km == 60.0);
	VERIFIE(c.vbs[0].hysteresis_m == 500.0);
	VERIFIE_CHAINES(c.vbs[0].vbs_mountpoint, "VBS");
	VERIFIE_ENTIERS(c.nb_avertissements, 0);
	config_liberer(&c);

	// Le bloc VBS seul n'a pas d'écoute : refusé.
	struct erreur err;
	VERIFIE(!config_lire_fichier(DONNEES "deploy-caster-vbs.yaml", &c, &err));
	VERIFIE(strstr(err.texte, "listen") != nullptr);
}

static void essai_banc(void)
{
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "banc-caster.yaml", &c));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_listen, 3);
	VERIFIE_ENTIERS(c.listen[0].port, 24100);
	VERIFIE_ENTIERS(c.listen[2].port, 24102);
	VERIFIE(c.listen[2].proxy_protocol);
	VERIFIE_ENTIERS(c.nb_trusted_http_proxy, 1);
	VERIFIE_CHAINES(c.trusted_http_proxy[0], "127.0.0.1");
	VERIFIE_CHAINES(c.trusted_http_ip_header, "X-Forwarded-For");
	VERIFIE_CHAINES(c.host_auth_file, "host.auth");
	VERIFIE_ENTIERS(c.ntripsrv_default_read_timeout, 3);
	VERIFIE_ENTIERS(c.ntripsrv_default_write_timeout, 5);
	VERIFIE_ENTIERS(c.source_read_timeout, 15);
	VERIFIE_ENTIERS(c.idle_max_delay, 3);
	VERIFIE_ENTIERS(c.http_content_length_max, 200);
	VERIFIE_ENTIERS(c.http_header_max_size, 512);
	VERIFIE_ENTIERS(c.nb_vbs, 1);
	VERIFIE_CHAINES(c.vbs[0].host, "127.0.0.1");
	VERIFIE_ENTIERS(c.vbs[0].port, 24103);
	VERIFIE_ENTIERS(c.nb_avertissements, 0);
	config_liberer(&c);
}

static void essai_banc_invalide(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(!config_lire_fichier(DONNEES "banc-caster-invalide.yaml", &c, &err));
	VERIFIE_ENTIERS(err.ligne, 4); // ligne 3 de l'original, plus l'en-tête de copie
	VERIFIE(strstr(err.texte, "listen.port") != nullptr);
	VERIFIE(strstr(err.texte, "nombre entier attendu") != nullptr);
	VERIFIE(strstr(err.texte, "pas-un-nombre") == nullptr); // jamais la valeur lue
}

static void essai_repetition(void)
{
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "repetition-caster.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_listen, 2);
		VERIFIE_ENTIERS(c.nb_proxy, 0);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	VERIFIE(charger_concatenation(DONNEES "repetition-caster.yaml", DONNEES "repetition-caster-vbs.yaml",
				      &c));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_vbs, 2);
	VERIFIE_CHAINES(c.vbs[0].vbs_mountpoint, "VBS");
	VERIFIE_ENTIERS(c.vbs[0].port, 2102);
	VERIFIE_CHAINES(c.vbs[1].vbs_mountpoint, "VBST");
	VERIFIE_CHAINES(c.vbs[1].host, "reseau");
	VERIFIE_ENTIERS(c.vbs[1].port, 2112);
	config_liberer(&c);
}

static void essai_scripts(void)
{
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "scripts-charge.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.listen[0].queue_size, 4096);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "scripts-e2e.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_listen, 3);
		VERIFIE(c.vbs[0].vbs_max_km == 100.0);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "sonde-proxy.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.trusted_http_proxy[0], "127.0.0.1/32");
		VERIFIE_CHAINES(c.admin_user, "admin"); // clé absente : « admin », comme l'actuel
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "recharge.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE(!c.listen[0].proxy_protocol && c.listen[0].no_adm);
		VERIFIE(!c.listen[1].no_adm);
		config_liberer(&c);
	}
}

static void essai_exemple_complet(void)
{
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "exemple-complet.yaml", &c));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_avertissements, 0);
	VERIFIE_ENTIERS(c.nb_listen, 3);
	VERIFIE_CHAINES(c.listen[1].ip, "::1");
	VERIFIE_ENTIERS(c.listen[1].queue_size, 4096);
	VERIFIE(c.listen[2].tls);
	VERIFIE_CHAINES(c.listen[2].tls_full_certificate_chain, "fullchain.pem");
	VERIFIE_CHAINES(c.listen[2].tls_private_key, "privkey.pem");
	VERIFIE_CHAINES(c.proxy[0].filter_file, "sourcetable-filter.json");
	VERIFIE_ENTIERS(c.nb_syslog, 1);
	VERIFIE_CHAINES(c.syslog[0].facility, "local0");
	VERIFIE_ENTIERS(c.syslog[0].log_level, NIVEAU_DEBUG);
	VERIFIE_ENTIERS(c.nb_graylog, 1);
	VERIFIE_CHAINES(c.graylog[0].uri, "/gelf");
	VERIFIE(c.graylog[0].tls);
	VERIFIE_ENTIERS(c.graylog[0].retry_delay, 30);
	VERIFIE_ENTIERS(c.graylog[0].queue_max_size, 1000000);
	VERIFIE_ENTIERS(c.graylog[0].bulk_max_size, 62000);
	VERIFIE_CHAINES(c.graylog[0].drainfile, "/tmp/%Y%m%d-%H%M%S.log");
	VERIFIE_CHAINES(c.graylog[0].authorization, "jeton-factice-pour-essai");
	VERIFIE_ENTIERS(c.nb_trusted_http_proxy, 3);
	VERIFIE_CHAINES(c.trusted_http_proxy[2], "10.0.0.0/8");
	VERIFIE_ENTIERS(c.nb_rtcm_filter, 1);
	VERIFIE_CHAINES(c.rtcm_filter[0].apply, "NEAR4");
	VERIFIE_ENTIERS(c.rtcm_filter[0].pass.nb, 14);
	VERIFIE_ENTIERS(c.rtcm_filter[0].pass.types[0], 1005);
	VERIFIE_ENTIERS(c.rtcm_filter[0].pass.types[13], 1230);
	VERIFIE_ENTIERS(c.rtcm_filter[0].nb_convert, 1);
	VERIFIE_ENTIERS(c.rtcm_filter[0].convert[0].types.nb, 6);
	VERIFIE_ENTIERS(c.rtcm_filter[0].convert[0].types.types[5], 1127);
	VERIFIE_ENTIERS(c.rtcm_filter[0].convert[0].conversion, CONVERSION_MSM7_4);

	// Le résumé ne montre jamais le jeton Graylog.
	char *texte = nullptr;
	size_t taille = 0;
	FILE *f = open_memstream(&texte, &taille);
	VERIFIE(f != nullptr);
	if (f != nullptr) {
		config_resumer(&c, f);
		fclose(f);
		VERIFIE(strstr(texte, "jeton-factice") == nullptr);
		VERIFIE(strstr(texte, "jeton défini") != nullptr);
		VERIFIE(strstr(texte, "[::0]:2443") != nullptr);
		free(texte);
	}
	config_liberer(&c);
}

// ---------------------------------------------------------------------------------------------
// Défauts, avertissements, refus

static void essai_defauts(void)
{
	struct caster_config c;
	struct erreur err;
	const char *t = "listen:\n  - ip: 127.0.0.1\n  - ip: \"::\"\n    port: \"2102\"\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.listen[0].port, 2101);
	VERIFIE_ENTIERS(c.listen[0].queue_size, 2000);
	VERIFIE(!c.listen[0].tls && !c.listen[0].no_adm && !c.listen[0].proxy_protocol);
	VERIFIE_ENTIERS(c.listen[1].port, 2102); // les guillemets ne changent pas le type
	VERIFIE_ENTIERS(c.log_level, NIVEAU_INFO);
	VERIFIE(c.hysteresis_m == 500.0);
	// Défauts mesurés sur l'actuel (docs/contrats/defauts.md).
	VERIFIE_ENTIERS(c.ntripsrv_default_read_timeout, 60);
	VERIFIE_ENTIERS(c.source_read_timeout, 60);
	VERIFIE_ENTIERS(c.idle_max_delay, 60);
	VERIFIE_ENTIERS(c.http_content_length_max, 4000000);
	VERIFIE_ENTIERS(c.http_header_max_size, 8192);
	VERIFIE_ENTIERS(c.ntripsrv_default_write_timeout, CONFIG_NON_FIXE);
	VERIFIE_ENTIERS(c.backlog_socket, 114688);
	VERIFIE_ENTIERS(c.backlog_evbuffer, 16384);
	VERIFIE_CHAINES(c.admin_user, "admin");
	VERIFIE(c.sourcetable_file == nullptr && c.log == nullptr);
	config_liberer(&c);

	// « clé: » sans valeur vaut absente ; listes vides admises.
	t = ECOUTE "log:\nproxy:\nvbs: []\ntrusted_http_proxy:\nlog_level: debug\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.log == nullptr && c.nb_proxy == 0 && c.nb_vbs == 0 && c.nb_trusted_http_proxy == 0);
		VERIFIE_ENTIERS(c.log_level, NIVEAU_DEBUG);
		config_liberer(&c);
	}

	// Adresses du hub (auth.md § 4.3) : absentes, vides, ou liste d'adresses et de préfixes.
	static const char sans_hub[] = ECOUTE "log_level: info\n";
	VERIFIE(config_lire_texte(sans_hub, sizeof sans_hub - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.hub_addresses == nullptr && c.nb_hub_addresses == 0);
		config_liberer(&c);
	}
	static const char hub_vide[] = ECOUTE "hub_addresses: []\n";
	VERIFIE(config_lire_texte(hub_vide, sizeof hub_vide - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.hub_addresses == nullptr && c.nb_hub_addresses == 0);
		config_liberer(&c);
	}
	static const char hub_trois[] = ECOUTE "hub_addresses:\n  - 127.0.0.30\n  - 10.0.0.0/8\n  - ::1\n";
	VERIFIE(config_lire_texte(hub_trois, sizeof hub_trois - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_hub_addresses, 3);
		VERIFIE_CHAINES(c.hub_addresses[0], "127.0.0.30");
		VERIFIE_CHAINES(c.hub_addresses[1], "10.0.0.0/8");
		VERIFIE_CHAINES(c.hub_addresses[2], "::1");
		config_liberer(&c);
	}

	// Flux bruts (ntrip.md § 7.1) : absents par défaut, ou liste de points de montage.
	VERIFIE(config_lire_texte(sans_hub, sizeof sans_hub - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.raw_mountpoints == nullptr && c.nb_raw_mountpoints == 0);
		config_liberer(&c);
	}
	static const char brut_vide[] = ECOUTE "raw_mountpoints: []\n";
	VERIFIE(config_lire_texte(brut_vide, sizeof brut_vide - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.raw_mountpoints == nullptr && c.nb_raw_mountpoints == 0);
		config_liberer(&c);
	}
	static const char brut_deux[] = ECOUTE "raw_mountpoints:\n  - SSRX\n  - ppp.rtk-2_A\n";
	VERIFIE(config_lire_texte(brut_deux, sizeof brut_deux - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_raw_mountpoints, 2);
		VERIFIE_CHAINES(c.raw_mountpoints[0], "SSRX");
		VERIFIE_CHAINES(c.raw_mountpoints[1], "ppp.rtk-2_A");
		config_liberer(&c);
	}
	// Points de montage PPP-RTK (ntrip.md § 2.3) : absents par défaut, ou liste de noms.
	VERIFIE(config_lire_texte(sans_hub, sizeof sans_hub - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.ppp_rtk_mountpoints == nullptr && c.nb_ppp_rtk_mountpoints == 0);
		config_liberer(&c);
	}
	static const char ppp_deux[] = ECOUTE "ppp_rtk_mountpoints:\n  - PPP1\n  - ssr.eu-2\n";
	VERIFIE(config_lire_texte(ppp_deux, sizeof ppp_deux - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_ppp_rtk_mountpoints, 2);
		VERIFIE_CHAINES(c.ppp_rtk_mountpoints[0], "PPP1");
		VERIFIE_CHAINES(c.ppp_rtk_mountpoints[1], "ssr.eu-2");
		config_liberer(&c);
	}
	// NEAR et les droits des comptes (ntrip.md § 2.3) : éteint par défaut.
	VERIFIE(config_lire_texte(sans_hub, sizeof sans_hub - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(!c.near_respect_rights);
		config_liberer(&c);
	}
	static const char droits[] = ECOUTE "near_respect_rights: true\n";
	VERIFIE(config_lire_texte(droits, sizeof droits - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.near_respect_rights);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "near_respect_rights: 1\n", 3, "near_respect_rights");
	// Un même point de montage peut être brut et PPP-RTK (deux réglages indépendants).
	static const char ppp_brut[] = ECOUTE "ppp_rtk_mountpoints: [SSRX]\nraw_mountpoints: [SSRX]\n";
	VERIFIE(config_lire_texte(ppp_brut, sizeof ppp_brut - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_ppp_rtk_mountpoints, 1);
		VERIFIE_ENTIERS(c.nb_raw_mountpoints, 1);
		config_liberer(&c);
	}
	// Casse comprise : « ssrx » et « SSRX » sont deux points de montage.
	static const char brut_casse[] = ECOUTE "raw_mountpoints: [SSRX, ssrx]\n";
	VERIFIE(config_lire_texte(brut_casse, sizeof brut_casse - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_raw_mountpoints, 2);
		config_liberer(&c);
	}
}

// Extensions de ce caster (docs/extensions/acces.md) : clés connues, défauts, bornes.
static void essai_extensions(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(config_lire_texte(ECOUTE, strlen(ECOUTE), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.rover_auth_file == nullptr); // contrôle des rovers désactivé : comme l'actuel
		VERIFIE_ENTIERS(c.ban_failures, 5);
		VERIFIE_ENTIERS(c.ban_window, 60);
		VERIFIE_ENTIERS(c.ban_duration, 60);
		VERIFIE_ENTIERS(c.ban_max_duration, 3600);
		VERIFIE_ENTIERS(c.max_clients, 0);
		VERIFIE_ENTIERS(c.mountpoint_name_min, 3); // noms admis par le joker (auth.md § 3.1)
		VERIFIE_ENTIERS(c.mountpoint_name_max, 5);
		VERIFIE_ENTIERS(c.log_retention_days, 182); // journaux gardés 6 mois (journaux.md § 6)
		VERIFIE_ENTIERS(c.log_max_mb, 1024);
		// API JSON (admin-api.md § 1) : identifiants dans l'adresse admis, en-tête non (actuel).
		VERIFIE(!c.admin_header_auth && c.admin_url_credentials);
		config_liberer(&c);
	}
	static const char t0[] = ECOUTE "log_retention_days: 0\n";
	VERIFIE(config_lire_texte(t0, sizeof t0 - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.log_retention_days, 0);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "log_retention_days: 36501\n", 3, "hors des bornes");
	REFUSE(ECOUTE "log_retention_days: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "log_max_mb: 1048577\n", 3, "hors des bornes");
	REFUSE(ECOUTE "log_max_mb: -1\n", 3, "hors des bornes");
	static const char t3[] = ECOUTE "admin_header_auth: true\nadmin_url_credentials: no\n";
	VERIFIE(config_lire_texte(t3, sizeof t3 - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.admin_header_auth && !c.admin_url_credentials);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "admin_header_auth: 2\n", 3, "admin_header_auth");
	// Ni adresse ni en-tête : plus aucun accès à l'API, refusé au chargement.
	REFUSE(ECOUTE "admin_url_credentials: false\n", 1, "demande « admin_header_auth: true »");
	REFUSE(ECOUTE "admin_url_credentials: false\nadmin_header_auth: false\n", 1, "admin_header_auth");
	static const char t2[] = ECOUTE "mountpoint_name_min: 4\nmountpoint_name_max: 4\n";
	VERIFIE(config_lire_texte(t2, sizeof t2 - 1, &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.mountpoint_name_min, 4);
		VERIFIE_ENTIERS(c.mountpoint_name_max, 4);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "mountpoint_name_min: 0\n", 3, "hors des bornes");
	REFUSE(ECOUTE "mountpoint_name_max: 101\n", 3, "hors des bornes");
	REFUSE(ECOUTE "mountpoint_name_min: 6\n", 1, "plus grand que « mountpoint_name_max »");
	REFUSE(ECOUTE "mountpoint_name_min: 2\nmountpoint_name_max: 1\n", 1, "plus grand que « mountpoint_name_max »");
	const char *t = ECOUTE "rover_auth_file: rover.auth\nban_failures: 0\nban_window: 30\nban_duration: 10\n"
			       "ban_max_duration: 10\nmax_clients: 5000\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.rover_auth_file, "rover.auth");
		VERIFIE_ENTIERS(c.ban_failures, 0);
		VERIFIE_ENTIERS(c.ban_window, 30);
		VERIFIE_ENTIERS(c.ban_duration, 10);
		VERIFIE_ENTIERS(c.ban_max_duration, 10);
		VERIFIE_ENTIERS(c.max_clients, 5000);
		VERIFIE_ENTIERS(c.nb_avertissements, 0); // clés connues : aucun avertissement
		config_liberer(&c);
	}
	REFUSE(ECOUTE "ban_duration: 120\nban_max_duration: 60\n", 1, "plus grand que « ban_max_duration »");
	// Aucune valeur lue dans un message, nombres compris (caster-yaml.md : « ne recopient jamais la
	// valeur lue » ; une valeur mise sous la mauvaise clé peut être un secret). Relecture du 02/12/2026.
	static const char *const sans_valeur[][2] = {
		{"listen:\n  - ip: 1.2.3.4\n    port: 31337421\n", "31337421"},
		{ECOUTE "hysteresis_m: 98765432.5\n", "9.87"},
		{ECOUTE "ban_duration: 86399\nban_max_duration: 77\n", "86399"},
		{ECOUTE "ban_duration: 86399\nban_max_duration: 77\n", "77"},
		{ECOUTE "vbs:\n  - host: v\n    vbs_min_km: 4242.25\n    vbs_max_km: 17.5\n    vbs_mountpoint: V\n", "4242"},
		{ECOUTE "vbs:\n  - host: v\n    vbs_min_km: 4242.25\n    vbs_max_km: 17.5\n    vbs_mountpoint: V\n", "17.5"},
	};
	for (size_t k = 0; k < sizeof sans_valeur / sizeof sans_valeur[0]; k++) {
		struct caster_config refusee;
		struct erreur motif;
		VERIFIE(!config_lire_texte(sans_valeur[k][0], strlen(sans_valeur[k][0]), &refusee, &motif));
		VERIFIE(strstr(motif.texte, sans_valeur[k][1]) == nullptr);
	}
	REFUSE(ECOUTE "ban_failures: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "ban_failures: 1001\n", 3, "hors des bornes");
	REFUSE(ECOUTE "ban_window: 0\n", 3, "hors des bornes");
	REFUSE(ECOUTE "ban_duration: 0\n", 3, "hors des bornes");
	REFUSE(ECOUTE "ban_max_duration: 2592001\n", 3, "hors des bornes");
	REFUSE(ECOUTE "max_clients: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "rover_auth_file: \"\"\n", 3, "non vide");
}

// Relais amont (extension, docs/extensions/relais-amont.md) : éteint sans clé ; défauts ; bornes ;
// GGA complète ou absente ; attentes cohérentes ; nom local unique, autre que VBS ; boucle vers
// une écoute de ce caster refusée ; résumé sans identifiants.
#define RELAIS "relay:\n  - host: amont.essai\n    mountpoint: AMONT1\n    local_mountpoint: LOCAL1\n"
static void essai_relais(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(config_lire_texte(ECOUTE, strlen(ECOUTE), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.nb_relay == 0 && c.relay == nullptr); // éteint par défaut
		config_liberer(&c);
	}
	VERIFIE(config_lire_texte(ECOUTE RELAIS, strlen(ECOUTE RELAIS), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_relay, 1);
		const struct cfg_relay *r = &c.relay[0];
		VERIFIE_CHAINES(r->host, "amont.essai");
		VERIFIE_ENTIERS(r->port, 2101);
		VERIFIE_CHAINES(r->mountpoint, "AMONT1");
		VERIFIE_CHAINES(r->local_mountpoint, "LOCAL1");
		VERIFIE(r->credentials_file == nullptr);
		VERIFIE_ENTIERS(r->ntrip_version, 2);
		VERIFIE(isnan(r->gga_latitude) && isnan(r->gga_longitude));
		VERIFIE_ENTIERS(r->gga_period, 10);
		VERIFIE_ENTIERS(r->retry_delay_min, 2);
		VERIFIE_ENTIERS(r->retry_delay_max, 120);
		VERIFIE_ENTIERS(r->silence_timeout, 60);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	static const char complet[] = ECOUTE RELAIS "    port: 2102\n    credentials_file: relais.id\n    ntrip_version: 1\n"
				      "    gga_latitude: -45.5\n    gga_longitude: 170.25\n    gga_altitude: 12\n"
				      "    gga_period: 5\n    retry_delay_min: 1\n    retry_delay_max: 1\n"
				      "    silence_timeout: 3\n";
	VERIFIE(config_lire_texte(complet, sizeof complet - 1, &c, &err));
	if (c.listen != nullptr) {
		const struct cfg_relay *r = &c.relay[0];
		VERIFIE_ENTIERS(r->port, 2102);
		VERIFIE_CHAINES(r->credentials_file, "relais.id");
		VERIFIE_ENTIERS(r->ntrip_version, 1);
		VERIFIE(r->gga_latitude == -45.5 && r->gga_longitude == 170.25 && r->gga_altitude == 12.0);
		VERIFIE_ENTIERS(r->gga_period, 5);
		VERIFIE_ENTIERS(r->retry_delay_max, 1);
		VERIFIE_ENTIERS(r->silence_timeout, 3);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		// Résumé : le chemin du fichier, jamais d'identifiants (il n'y en a pas dans caster.yaml).
		char *texte = nullptr;
		size_t taille = 0;
		FILE *f = open_memstream(&texte, &taille);
		VERIFIE(f != nullptr);
		if (f != nullptr) {
			config_resumer(&c, f);
			(void)fclose(f);
			VERIFIE(strstr(texte, "Relais amont : « LOCAL1 » depuis amont.essai:2102/AMONT1") != nullptr);
			VERIFIE(strstr(texte, "identifiants dans relais.id") != nullptr);
			free(texte);
		}
		config_liberer(&c);
	}
	REFUSE(ECOUTE "relay:\n  - host: a\n    local_mountpoint: L\n", 4, "« relay.mountpoint »");
	REFUSE(ECOUTE "relay:\n  - host: a\n    mountpoint: M\n", 4, "« relay.local_mountpoint »");
	REFUSE(ECOUTE "relay:\n  - mountpoint: M\n    local_mountpoint: L\n", 4, "« relay.host »");
	REFUSE(ECOUTE RELAIS "    ntrip_version: 3\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    gga_latitude: 91\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    gga_longitude: -181\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    gga_latitude: 45\n", 4, "vont ensemble");
	REFUSE(ECOUTE RELAIS "    gga_longitude: 4\n", 4, "vont ensemble");
	REFUSE(ECOUTE RELAIS "    gga_period: 0\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    retry_delay_min: 0\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    silence_timeout: 0\n", 7, "hors des bornes");
	REFUSE(ECOUTE RELAIS "    retry_delay_min: 10\n    retry_delay_max: 5\n", 4, "« retry_delay_min » plus grand");
	REFUSE(ECOUTE RELAIS "    credentials_file: \"\"\n", 7, "non vide");
	REFUSE(ECOUTE "relay:\n  - host: a\n    mountpoint: A B\n    local_mountpoint: L\n", 5, "point de montage");
	REFUSE(ECOUTE "relay:\n  - host: \"a b\"\n    mountpoint: M\n    local_mountpoint: L\n", 4, "nom d'hôte");
	REFUSE(ECOUTE RELAIS "  - host: b\n    mountpoint: M\n    local_mountpoint: LOCAL1\n", 7, "même « local_mountpoint »");
	REFUSE(ECOUTE "vbs:\n  - host: v\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: LOCAL1\n" RELAIS, 9,
	       "point de montage VBS");
	// Boucle : l'amont est une écoute de ce caster (même port ; même adresse, ou bouclage vers une
	// écoute sur le bouclage ou sur toutes les adresses).
	static const char *const boucles[] = {
		"listen:\n  - ip: 127.0.0.1\n    port: 2101\nrelay:\n  - host: 127.0.0.1\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 127.0.0.1\n    port: 2101\nrelay:\n  - host: localhost\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 0.0.0.0\n    port: 2101\nrelay:\n  - host: 127.0.0.2\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: \"::\"\n    port: 2101\nrelay:\n  - host: \"::1\"\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: \"::\"\n    port: 2101\nrelay:\n  - host: caster.LOCALHOST\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 192.0.2.7\n    port: 2101\nrelay:\n  - host: 192.0.2.7\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 0.0.0.0\n    port: 2101\nrelay:\n  - host: \"::ffff:127.0.0.1\"\n    mountpoint: M\n    local_mountpoint: L\n",
	};
	for (size_t k = 0; k < sizeof boucles / sizeof boucles[0]; k++) {
		REFUSE(boucles[k], 5, "boucle refusée");
	}
	// Pas une boucle : autre port, autre adresse précise, nom quelconque (vu au premier essai par le
	// jeton de la requête).
	static const char *const admis[] = {
		"listen:\n  - ip: 127.0.0.1\n    port: 2101\nrelay:\n  - host: 127.0.0.1\n    port: 2102\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 192.0.2.7\n    port: 2101\nrelay:\n  - host: 127.0.0.1\n    mountpoint: M\n    local_mountpoint: L\n",
		"listen:\n  - ip: 0.0.0.0\n    port: 2101\nrelay:\n  - host: caster.essai\n    mountpoint: M\n    local_mountpoint: L\n",
	};
	for (size_t k = 0; k < sizeof admis / sizeof admis[0]; k++) {
		VERIFIE(config_lire_texte(admis[k], strlen(admis[k]), &c, &err));
		if (c.listen != nullptr) {
			config_liberer(&c);
		}
	}
	// 256 relais au plus.
	size_t place = 300 * 96 + 64;
	char *beaucoup = malloc(place);
	VERIFIE(beaucoup != nullptr);
	if (beaucoup != nullptr) {
		for (int total = 256; total <= 257; total++) {
			size_t l = (size_t)snprintf(beaucoup, place, ECOUTE "relay:\n");
			for (int k = 0; k < total; k++) {
				l += (size_t)snprintf(beaucoup + l, place - l, "  - host: a\n    mountpoint: M\n    local_mountpoint: L%d\n", k);
			}
			bool ok = config_lire_texte(beaucoup, l, &c, &err);
			VERIFIE(ok == (total == 256));
			if (ok) {
				config_liberer(&c);
			} else {
				VERIFIE(strstr(err.texte, "256 éléments au plus") != nullptr);
			}
		}
		free(beaucoup);
	}
}

// Événements (docs/contrats/evenements.md § 1) : éteints sans clé ; trois clés ensemble ; nom
// des sujets NATS borné.
static void essai_evenements(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(config_lire_texte(ECOUTE, strlen(ECOUTE), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.events_socket == nullptr && c.events_key_file == nullptr && c.events_name == nullptr);
		config_liberer(&c);
	}
	const char *t = ECOUTE "events_socket: /run/caster/evt/prise\nevents_key_file: cles\nevents_name: crtk_1-a\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.events_socket, "/run/caster/evt/prise");
		VERIFIE_CHAINES(c.events_key_file, "cles");
		VERIFIE_CHAINES(c.events_name, "crtk_1-a");
		VERIFIE_ENTIERS(c.events_totals_period, 3600); // défaut : l'heure (contrat § 4.7)
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	// Période des totaux : une heure au moins (note § 1 règle 7 : « par heure »), un jour au plus.
	const char *u = ECOUTE "events_totals_period: 86400\n";
	VERIFIE(config_lire_texte(u, strlen(u), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.events_totals_period, 86400);
		VERIFIE_ENTIERS(config_periode_totaux(&c), 86400);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "events_totals_period: 3599\n", 3, "hors des bornes");
	REFUSE(ECOUTE "events_totals_period: 10\n", 3, "hors des bornes");
	REFUSE(ECOUTE "events_totals_period: 86401\n", 3, "hors des bornes");
	REFUSE(ECOUTE "events_totals_period: heure\n", 3, "nombre entier attendu");
#ifdef CASTER_ESSAIS
	// Clé réservée aux binaires d'essai (absente de build/caster : vérifié par make test).
	const char *w = ECOUTE "essai_events_totals_period: 10\n";
	VERIFIE(config_lire_texte(w, strlen(w), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(config_periode_totaux(&c), 10);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "essai_events_totals_period: 9\n", 3, "hors des bornes");
	REFUSE(ECOUTE "essai_events_totals_period: 3600\n", 3, "hors des bornes");
#endif
	REFUSE(ECOUTE "events_socket: p\n", 1, "demande « events_key_file » et « events_name »");
	REFUSE(ECOUTE "events_socket: p\nevents_key_file: k\n", 1, "demande « events_key_file » et « events_name »");
	REFUSE(ECOUTE "events_key_file: k\n", 1, "demandent « events_socket »");
	REFUSE(ECOUTE "events_name: n\n", 1, "demandent « events_socket »");
	REFUSE(ECOUTE "events_socket: p\nevents_key_file: k\nevents_name: Maj\n", 1, "1 à 32 caractères");
	REFUSE(ECOUTE "events_socket: p\nevents_key_file: k\nevents_name: a.b\n", 1, "1 à 32 caractères");
	REFUSE(ECOUTE "events_socket: p\nevents_key_file: k\nevents_name: abcdefghijklmnopqrstuvwxyz0123456\n", 1,
	       "1 à 32 caractères");
	REFUSE(ECOUTE "events_socket: \"\"\nevents_key_file: k\nevents_name: n\n", 3, "non vide");
}

// Historique des connexions et sortie GELF (docs/extensions/historique-gelf.md) : éteints sans
// clé ; GELF avec les clés et le nom des événements, avec ou sans prise ; adresse littérale.
static void essai_historique_gelf(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(config_lire_texte(ECOUTE, strlen(ECOUTE), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.history_csv == nullptr && c.events_gelf == nullptr);
		VERIFIE_ENTIERS(c.history_retention_days, 182);
		VERIFIE_ENTIERS(c.history_max_mb, 1024);
		config_liberer(&c);
	}
	const char *t = ECOUTE "history_csv: connexions.csv\nhistory_retention_days: 0\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.history_csv, "connexions.csv");
		VERIFIE_ENTIERS(c.history_retention_days, 0);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	const char *u = ECOUTE "history_retention_days: 36500\nhistory_max_mb: 0\n";
	VERIFIE(config_lire_texte(u, strlen(u), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.history_retention_days, 36500);
		VERIFIE_ENTIERS(c.history_max_mb, 0);
		config_liberer(&c);
	}
	const char *m = ECOUTE "history_max_mb: 1048576\n";
	VERIFIE(config_lire_texte(m, strlen(m), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.history_max_mb, 1048576);
		config_liberer(&c);
	}
	REFUSE(ECOUTE "history_max_mb: 1048577\n", 3, "hors des bornes");
	REFUSE(ECOUTE "history_max_mb: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "history_retention_days: 36501\n", 3, "hors des bornes");
	REFUSE(ECOUTE "history_retention_days: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "history_csv: \"\"\n", 3, "non vide");
	REFUSE(ECOUTE "history_csv: /var/log/caster/\n", 1, "« history_csv » : hors format");
	REFUSE(ECOUTE "history_csv: /\n", 1, "« history_csv » : hors format");
	// GELF seul : les clés et le nom des événements suffisent, sans prise.
	const char *g = ECOUTE "events_gelf: 127.0.0.1:12201\nevents_key_file: k\nevents_name: n\n";
	VERIFIE(config_lire_texte(g, strlen(g), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.events_gelf, "127.0.0.1:12201");
		VERIFIE(c.events_socket == nullptr);
		config_liberer(&c);
	}
	const char *g6 = ECOUTE "events_gelf: \"[::1]:12201\"\nevents_key_file: k\nevents_name: n\nevents_socket: p\n";
	VERIFIE(config_lire_texte(g6, strlen(g6), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.events_gelf, "[::1]:12201");
		config_liberer(&c);
	}
	REFUSE(ECOUTE "events_gelf: 127.0.0.1:12201\n", 1, "« events_gelf » demande « events_key_file »");
	REFUSE(ECOUTE "events_key_file: k\nevents_name: n\n", 1, "« events_socket », « events_gelf » ou « clickhouse_url »");
	REFUSE(ECOUTE "events_gelf: graylog.invalid:12201\nevents_key_file: k\nevents_name: n\n", 1,
	       "adresse IP littérale et port attendus");
	REFUSE(ECOUTE "events_gelf: 127.0.0.1\nevents_key_file: k\nevents_name: n\n", 1,
	       "adresse IP littérale et port attendus");
	REFUSE(ECOUTE "events_gelf: 127.0.0.1:0\nevents_key_file: k\nevents_name: n\n", 1,
	       "adresse IP littérale et port attendus");
}

// ClickHouse (docs/extensions/clickhouse.md § 2) : éteint sans clickhouse_url ; défauts ; clés des
// événements demandées, sans la prise ; adresse, noms et bornes vérifiés à la lecture.
static void essai_clickhouse(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(config_lire_texte(ECOUTE, strlen(ECOUTE), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.clickhouse_url == nullptr && c.clickhouse_user == nullptr && c.clickhouse_password_file == nullptr);
		VERIFIE_ENTIERS(c.clickhouse_queue_max, 20000);
		VERIFIE_ENTIERS(c.clickhouse_batch_max, 1000);
		VERIFIE_ENTIERS(c.clickhouse_flush_ms, 5000);
		VERIFIE_ENTIERS(c.clickhouse_timeout, 10);
		VERIFIE_ENTIERS(c.clickhouse_ttl_days, 182);
		VERIFIE_ENTIERS(c.clickhouse_max_attempts, 10);
		VERIFIE_ENTIERS(c.clickhouse_max_mb, 1024);
		config_liberer(&c);
	}
	const char *t = ECOUTE "events_key_file: cles\nevents_name: crtk\nclickhouse_url: http://[::1]:8124/ch\n"
			       "clickhouse_database: Base_1\nclickhouse_table: evts\nclickhouse_user: caster\n"
			       "clickhouse_password_file: ch.mdp\nclickhouse_queue_max: 10\nclickhouse_batch_max: 10000\n"
			       "clickhouse_flush_ms: 100\nclickhouse_timeout: 120\nclickhouse_ttl_days: 90\n"
			       "clickhouse_max_attempts: 1000\nclickhouse_max_mb: 0\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE(c.events_socket == nullptr); // la prise n'est pas demandée
		VERIFIE_CHAINES(c.clickhouse_url, "http://[::1]:8124/ch");
		VERIFIE_CHAINES(c.clickhouse_database, "Base_1");
		VERIFIE_CHAINES(c.clickhouse_password_file, "ch.mdp");
		VERIFIE_ENTIERS(c.clickhouse_ttl_days, 90);
		VERIFIE_ENTIERS(c.clickhouse_max_attempts, 1000);
		VERIFIE_ENTIERS(c.clickhouse_max_mb, 0);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
#define EVT "events_key_file: k\nevents_name: n\n"
	REFUSE(ECOUTE "clickhouse_url: http://h\n", 1, "« clickhouse_url » demande « events_key_file » et « events_name »");
	REFUSE(ECOUTE "clickhouse_user: u\n", 1, "demandent « clickhouse_url »");
	REFUSE(ECOUTE EVT "clickhouse_url: https://h\n", 1, "« https » n'est pas encore pris en charge");
	REFUSE(ECOUTE EVT "clickhouse_url: h:8123\n", 1, "« http://hôte:port » attendu");
	REFUSE(ECOUTE EVT "clickhouse_url: http://u:mdp@h\n", 1, "ni identifiants");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h/?x=1\n", 1, "ni identifiants");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h:0\n", 1, "port : 1 à 65 535");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h:65536\n", 1, "port : 1 à 65 535");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h_x\n", 1, "nom d'hôte");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h\nclickhouse_database: 1a\n", 1, "« clickhouse_database »");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h\nclickhouse_table: \"a`b\"\n", 1, "« clickhouse_table »");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h\nclickhouse_user: \"a b\"\n", 1, "« clickhouse_user »");
	REFUSE(ECOUTE EVT "clickhouse_url: http://h\nclickhouse_password_file: f\n", 1, "demande « clickhouse_user »");
	REFUSE(ECOUTE "clickhouse_ttl_days: 36501\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_ttl_days: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_queue_max: 9\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_batch_max: 10001\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_flush_ms: 99\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_timeout: 121\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_max_attempts: 0\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_max_attempts: 1001\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_max_mb: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "clickhouse_max_mb: 1048577\n", 3, "hors des bornes");
	// Bornes admises : durée de vie 0 (aucune) et 36 500 jours, plafond de 1 048 576 Mio.
	const char *bornes[] = {ECOUTE "clickhouse_ttl_days: 0\n", ECOUTE "clickhouse_ttl_days: 36500\n",
				ECOUTE "clickhouse_max_mb: 1048576\n"};
	const int64_t attendus[][2] = {{0, 1024}, {36500, 1024}, {182, 1048576}};
	for (size_t k = 0; k < sizeof bornes / sizeof bornes[0]; k++) {
		VERIFIE(config_lire_texte(bornes[k], strlen(bornes[k]), &c, &err));
		if (c.listen != nullptr) {
			VERIFIE_ENTIERS(c.clickhouse_ttl_days, attendus[k][0]);
			VERIFIE_ENTIERS(c.clickhouse_max_mb, attendus[k][1]);
			config_liberer(&c);
		}
	}
#undef EVT
}

// proxy : port et table_refresh_delay obligatoires (l'actuel les exige) ; vbs : port 2101 par
// défaut (observé).
static void essai_obligations_observees(void)
{
	REFUSE(ECOUTE "proxy:\n  - host: h\n    table_refresh_delay: 30\n", 4, "clé « proxy.port » obligatoire");
	REFUSE(ECOUTE "proxy:\n  - host: h\n    port: 2101\n", 4, "clé « proxy.table_refresh_delay » obligatoire");
	struct caster_config c;
	struct erreur err;
	const char *t = ECOUTE "vbs:\n  - host: h\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.vbs[0].port, 2101);
		config_liberer(&c);
	}
}

// vbs.retry_delay (ntrip.md § 6.1, décision du propriétaire du 10/12/2026) : délai avant un
// nouvel essai du VBS après sa perte ; 60 s par défaut, de 30 s à 1 h, entier.
static void essai_vbs_retry_delay(void)
{
#define VBS_RD "vbs:\n  - host: h\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V\n"
	struct caster_config c;
	struct erreur err;
	const char *t = ECOUTE VBS_RD;
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.vbs[0].retry_delay, 60);
		VERIFIE_ENTIERS(c.nb_avertissements, 0);
		config_liberer(&c);
	}
	const struct {
		const char *texte;
		long long attendu;
	} admis[] = {
		{ECOUTE VBS_RD "    retry_delay: 30\n", 30},
		{ECOUTE VBS_RD "    retry_delay: 3600\n", 3600},
		{ECOUTE VBS_RD "    retry_delay: 300\n", 300},
	};
	for (size_t k = 0; k < sizeof admis / sizeof admis[0]; k++) {
		VERIFIE(config_lire_texte(admis[k].texte, strlen(admis[k].texte), &c, &err));
		if (c.listen != nullptr) {
			VERIFIE_ENTIERS(c.vbs[0].retry_delay, admis[k].attendu);
			VERIFIE_ENTIERS(c.nb_avertissements, 0);
			config_liberer(&c);
		}
	}
	REFUSE(ECOUTE VBS_RD "    retry_delay: 29\n", 8, "« vbs.retry_delay » : valeur hors des bornes (30 à 3600)");
	REFUSE(ECOUTE VBS_RD "    retry_delay: 3601\n", 8, "« vbs.retry_delay » : valeur hors des bornes (30 à 3600)");
	REFUSE(ECOUTE VBS_RD "    retry_delay: 0\n", 8, "« vbs.retry_delay » : valeur hors des bornes (30 à 3600)");
	REFUSE(ECOUTE VBS_RD "    retry_delay: -60\n", 8, "« vbs.retry_delay » : valeur hors des bornes (30 à 3600)");
	REFUSE(ECOUTE VBS_RD "    retry_delay: 60.5\n", 8, "« vbs.retry_delay » : nombre entier attendu");
	REFUSE(ECOUTE VBS_RD "    retry_delay: 1m\n", 8, "« vbs.retry_delay » : nombre entier attendu");
#undef VBS_RD
}

static void essai_cles_inconnues(void)
{
	struct caster_config c;
	struct erreur err;
	const char *t = "listen:\n  - ip: 1.2.3.4\n    zz: 1\ninconnu:\n  - a: b\nlog: x\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(c.nb_avertissements, 2);
	VERIFIE_CHAINES(c.avertissements[0], "ligne 3 : clé inconnue « listen.zz », ignorée");
	VERIFIE_CHAINES(c.avertissements[1], "ligne 4 : clé inconnue « inconnu », ignorée");
	VERIFIE_CHAINES(c.log, "x");
	config_liberer(&c);

	// Au plus CONFIG_AVERTISSEMENTS_MAX, le dernier dit que d'autres sont omis.
	char texte[8192] = ECOUTE;
	for (int k = 0; k < 100; k++) {
		size_t l = strlen(texte);
		snprintf(texte + l, sizeof texte - l, "inconnue%d: %d\n", k, k);
	}
	VERIFIE(config_lire_texte(texte, strlen(texte), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_avertissements, CONFIG_AVERTISSEMENTS_MAX);
		VERIFIE_CHAINES(c.avertissements[CONFIG_AVERTISSEMENTS_MAX - 1], "autres avertissements omis");
		config_liberer(&c);
	}

	// Certificat sans tls: true : avertissement.
	t = "listen:\n  - ip: ::0\n    tls_private_key: k.pem\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_avertissements, 1);
		config_liberer(&c);
	}
}

// Jeux fabriqués pour ce dépôt (tests/donnees/fabriquees/, valeurs factices) : clés que ce
// caster ne connaît pas encore (node, syncer_auth, endpoint, webroots) en avertissement, une par
// clé, le reste lu (ntripcli_* : lues depuis l'étape 6, VBS).
static void essai_fabriquees(void)
{
	static const struct {
		const char *fichier;
		size_t avertissements;
		size_t nb_listen;
	} CAS[] = {
		{ "config-complete.yaml", 2, 2 },     { "config-proxys.yaml", 1, 1 },
		{ "config-une-base.yaml", 0, 1 },     { "config-proches.yaml", 0, 1 },
		{ "config-sans-proche.yaml", 0, 3 },  { "config-crlf.yaml", 0, 1 },
		{ "config-cles-a-venir.yaml", 4, 1 }, { "config-tabulations.yaml", 0, 2 },
		{ "config-journaux.yaml", 0, 1 },     { "config-minimale.yaml", 0, 1 },
		{ "config-fichier-absent.yaml", 0, 1 },
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		char chemin[128];
		snprintf(chemin, sizeof chemin, DONNEES "fabriquees/%s", CAS[k].fichier);
		struct caster_config c;
		bool ok = charger_fichier(chemin, &c);
		VERIFIE(ok);
		// Un seul message nomme le fichier fautif : illisible, ou avertissements en nombre faux.
		if (!ok || c.nb_avertissements != CAS[k].avertissements) {
			fprintf(stderr, "    %s\n", chemin);
		}
		if (!ok) {
			continue;
		}
		VERIFIE_ENTIERS(c.nb_avertissements, CAS[k].avertissements);
		VERIFIE_ENTIERS(c.nb_listen, CAS[k].nb_listen);
		config_liberer(&c);
	}
	struct caster_config c;
	VERIFIE(charger_fichier(DONNEES "fabriquees/config-complete.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_CHAINES(c.listen[0].ip, "127.0.0.1");
		VERIFIE_ENTIERS(c.listen[0].port, 2190);
		VERIFIE_CHAINES(c.listen[1].ip, "::1");
		VERIFIE_ENTIERS(c.listen[1].queue_size, 64);
		VERIFIE_ENTIERS(c.nb_proxy, 1);
		VERIFIE_ENTIERS(c.proxy[0].table_refresh_delay, 120);
		VERIFIE_CHAINES(c.trusted_http_ip_header, "X-Real-IP");
		VERIFIE_ENTIERS(c.http_content_length_max, 250);
		VERIFIE_ENTIERS(c.ntripcli_default_read_timeout, 7);
		VERIFIE_ENTIERS(c.ntripcli_default_write_timeout, 9);
		VERIFIE_ENTIERS(c.log_level, NIVEAU_DEBUG);
		VERIFIE_ENTIERS(c.nb_rtcm_filter, 1);
		VERIFIE_ENTIERS(c.rtcm_filter[0].nb_convert, 1);
		VERIFIE_ENTIERS(c.rtcm_filter[0].convert[0].conversion, CONVERSION_MSM7_4);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "fabriquees/config-proxys.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_proxy, 3);
		VERIFIE_CHAINES(c.proxy[0].filter_file, "filtre-identifiants.json");
		VERIFIE_CHAINES(c.proxy[1].filter_file, "filtre-vide.json");
		VERIFIE_ENTIERS(c.nb_trusted_http_proxy, 3);
		VERIFIE_CHAINES(c.trusted_http_proxy[2], "::1");
		VERIFIE_ENTIERS(c.nb_graylog, 1);
		VERIFIE(c.graylog[0].authorization != nullptr);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "fabriquees/config-tabulations.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.log_level, NIVEAU_EDEBUG);
		VERIFIE_ENTIERS(c.nb_rtcm_filter, 1);
		VERIFIE_ENTIERS(c.rtcm_filter[0].convert[0].conversion, CONVERSION_MSM7_3);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "fabriquees/config-proches.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_vbs, 1);
		VERIFIE(c.vbs[0].vbs_min_km == 8.0 && c.vbs[0].vbs_max_km == 45.0);
		config_liberer(&c);
	}
	VERIFIE(charger_fichier(DONNEES "fabriquees/config-journaux.yaml", &c));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.nb_syslog, 1);
		VERIFIE_CHAINES(c.syslog[0].facility, "local3");
		VERIFIE_ENTIERS(c.nb_graylog, 1);
		config_liberer(&c);
	}
}

// Booléens : true/false, yes/no, on/off, casse indifférente (l'actuel les accepte tous :
// docs/contrats/defauts.md).
static void essai_booleens(void)
{
	static const struct {
		const char *valeur;
		bool attendu;
	} CAS[] = {
		{ "true", true },  { "True", true },  { "TRUE", true },   { "yes", true },  { "Yes", true },
		{ "YES", true },   { "on", true },    { "ON", true },     { "false", false }, { "False", false },
		{ "no", false },   { "NO", false },   { "off", false },   { "Off", false },
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		char texte[128];
		snprintf(texte, sizeof texte, "listen:\n  - ip: ::0\n    no_adm: %s\n", CAS[k].valeur);
		struct caster_config c;
		struct erreur err;
		bool ok = config_lire_texte(texte, strlen(texte), &c, &err);
		VERIFIE(ok);
		if (ok) {
			VERIFIE(c.listen[0].no_adm == CAS[k].attendu);
			config_liberer(&c);
		}
	}
}

static void essai_refus(void)
{
	REFUSE("", 0, "configuration vide");
	REFUSE("# rien\n", 0, "configuration vide");
	REFUSE("- a\n", 1, "suite de lignes « clé: valeur »");
	REFUSE("log: x\n", 1, "aucune écoute");
	REFUSE("listen: 2101\n", 1, "« listen » : liste attendue");
	REFUSE("listen:\n  ip: 1.2.3.4\n", 1, "liste attendue");
	REFUSE("listen:\n  - 2101\n", 2, "« listen » : élément « clé: valeur » attendu");
	REFUSE("listen:\n  - port: 2101\n", 2, "clé « listen.ip » obligatoire");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    port: 0\n", 3, "hors des bornes (1 à 65535)");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    port: 65536\n", 3, "hors des bornes");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    port: 99999999999999999999\n", 3, "nombre hors limites");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    port: 0x10\n", 3, "nombre entier attendu");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    port: [1]\n", 3, "valeur simple attendue");
	REFUSE("listen:\n  - ip: 1.2.3.4\n    queue_size: 0\n", 3, "listen.queue_size");
	REFUSE("listen:\n  - ip: pas-une-ip\n", 2, "adresse IPv4 ou IPv6");
	REFUSE("listen:\n  - ip: 1.2.3.4/8\n", 2, "adresse IPv4 ou IPv6");
	REFUSE("listen:\n  - ip: ''\n", 2, "non vide");
	REFUSE("listen:\n  - ip: ::0\n    tls: y\n", 3, "booléen attendu");
	REFUSE("listen:\n  - ip: ::0\n    tls: 1\n", 3, "booléen attendu");
	REFUSE("listen:\n  - ip: ::0\n    tls: nope\n", 3, "booléen attendu");
	REFUSE("listen:\n  - ip: ::0\n    tls: \"\"\n", 3, "booléen attendu");
	REFUSE("listen:\n  - ip: ::0\n    tls: true\n", 2, "tls_private_key");
	REFUSE("listen:\n  - ip: ::0\n  - ip: ::0\n", 3, "écoute en double");
	REFUSE(ECOUTE "log_level: BAVARD\n", 3, "niveau inconnu");
	REFUSE(ECOUTE "hysteresis_m: nan\n", 3, "nombre attendu");
	REFUSE(ECOUTE "hysteresis_m: inf\n", 3, "nombre attendu");
	REFUSE(ECOUTE "hysteresis_m: 1e400\n", 3, "nombre hors limites");
	REFUSE(ECOUTE "hysteresis_m: 1e-310\n", 3, "nombre hors limites");
	REFUSE(ECOUTE "hysteresis_m: 1e-400\n", 3, "nombre hors limites");
	REFUSE(ECOUTE "hysteresis_m: 1e5e\n", 3, "nombre attendu");
	REFUSE(ECOUTE "hysteresis_m: 0x10\n", 3, "nombre attendu");
	REFUSE(ECOUTE "hysteresis_m: -1\n", 3, "hors des bornes");
	REFUSE(ECOUTE "backlog_socket: -5\n", 3, "hors des bornes");
	REFUSE(ECOUTE "admin_user: a:b\n", 3, "sans « : »");
	REFUSE(ECOUTE "admin_user: 'a:b'\n", 3, "sans « : »");
	REFUSE(ECOUTE "trusted_http_proxy: 127.0.0.1\n", 3, "liste d'adresses attendue");
	REFUSE(ECOUTE "trusted_http_proxy: [10.0.0.0/33]\n", 3, "préfixe");
	REFUSE(ECOUTE "trusted_http_proxy: [10.0.0.0/]\n", 3, "préfixe");
	REFUSE(ECOUTE "trusted_http_proxy: [10.0.0.0/+8]\n", 3, "préfixe");
	REFUSE(ECOUTE "trusted_http_proxy:\n  - ::1/129\n", 4, "préfixe");
	REFUSE(ECOUTE "trusted_http_proxy:\n  - nom.example\n", 4, "préfixe");
	REFUSE(ECOUTE "trusted_http_ip_header: \"X Forwarded\"\n", 3, "en-tête HTTP");
	REFUSE(ECOUTE "hub_addresses: 127.0.0.1\n", 3, "« hub_addresses » : liste d'adresses attendue");
	REFUSE(ECOUTE "hub_addresses: [10.0.0.0/33]\n", 3, "« hub_addresses » : adresse IP ou préfixe");
	REFUSE(ECOUTE "hub_addresses:\n  - nom.example\n", 4, "« hub_addresses » : adresse IP ou préfixe");
	REFUSE(ECOUTE "raw_mountpoints: SSRX\n", 3, "« raw_mountpoints » : liste de points de montage attendue");
	REFUSE(ECOUTE "raw_mountpoints:\n  - SSRX\n  - \"a b\"\n", 5, "« raw_mountpoints » : point de montage");
	REFUSE(ECOUTE "raw_mountpoints: [\"\"]\n", 3, "« raw_mountpoints » : point de montage");
	REFUSE(ECOUTE "raw_mountpoints:\n  - [SSRX]\n", 4, "« raw_mountpoints » : point de montage");
	REFUSE(ECOUTE "raw_mountpoints:\n  - SSRX\n  - SSRX\n", 5, "« raw_mountpoints » : « SSRX » écrit deux fois");
	REFUSE(ECOUTE "ppp_rtk_mountpoints: PPP1\n", 3, "« ppp_rtk_mountpoints » : liste de points de montage attendue");
	REFUSE(ECOUTE "ppp_rtk_mountpoints: [\"P P\"]\n", 3, "« ppp_rtk_mountpoints » : point de montage");
	REFUSE(ECOUTE "ppp_rtk_mountpoints: [PPP1, PPP1]\n", 3, "« ppp_rtk_mountpoints » : « PPP1 » écrit deux fois");
	// Un point de montage VBS est virtuel : il ne peut pas être PPP-RTK.
	REFUSE(ECOUTE "ppp_rtk_mountpoints: [VBS]\nvbs:\n  - host: 127.0.0.1\n    port: 1\n    vbs_min_km: 1\n"
		      "    vbs_max_km: 2\n    vbs_mountpoint: VBS\n",
	       5, "vbs : « VBS » est dans ppp_rtk_mountpoints");
	// Un filtre RTCM ou un module sur un flux brut ne verrait jamais une trame : refusé.
	REFUSE(ECOUTE "raw_mountpoints: [SSRX]\nrtcm_filter:\n  - apply: SSRX\n    pass: 1005\n", 5,
	       "rtcm_filter : « SSRX » est dans raw_mountpoints");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: SSRX\n    pass: 1005\nraw_mountpoints: [BASE1, SSRX]\n", 4,
	       "rtcm_filter : « SSRX » est dans raw_mountpoints");
	REFUSE(ECOUTE "raw_mountpoints: [SSRX]\nwasm_rtcm_filter:\n  - file: f.wasm\n"
		      "    sha256: 0000000000000000000000000000000000000000000000000000000000000000\n    apply: SSRX\n",
	       5, "wasm_rtcm_filter : « SSRX » est dans raw_mountpoints");
	REFUSE(ECOUTE "vbs:\n  - port: 1\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V\n", 4,
	       "vbs.host");
	REFUSE(ECOUTE "vbs:\n  - host: h\n    port: 1\n    vbs_min_km: 3\n    vbs_max_km: 2\n    vbs_mountpoint: V\n",
	       4, "dépasse vbs_max_km");
	REFUSE(ECOUTE "vbs:\n  - host: h\n    port: 1\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V/W\n",
	       8, "point de montage");
	REFUSE(ECOUTE "vbs:\n  - host: h h\n", 4, "nom d'hôte");
	REFUSE(ECOUTE "vbs:\n  - {host: h}\n", 4, "{ }");
	REFUSE(ECOUTE "vbs:\n  - host: h\n    port: 1\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V\n"
		      "  - host: h\n    port: 2\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: V\n",
	       9, "même point de montage que l'élément ligne 4");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: NEAR4\n    pass: 1005\n  - apply: BASE1\n    pass: 1005\n"
		      "  - apply: NEAR4\n    pass: 1006\n",
	       8, "rtcm_filter : même point de montage que l'élément ligne 4");
	REFUSE(ECOUTE "syslog:\n  - facility: nulle\n", 4, "facilité syslog");
	REFUSE(ECOUTE "syslog:\n  - log_level: INFO\n", 4, "syslog.facility");
	REFUSE(ECOUTE "graylog:\n  - host: g\n", 4, "graylog.port");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    pass: 1005,,1006\n", 5, "vide");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    pass: 1005,5000\n", 5, "élément 2 : type RTCM (1 à 4095) attendu");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    pass: abc\n", 5, "type RTCM");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    pass: \"\"\n", 5, "vide");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    pass:\n      - x: 1\n", 6, "type RTCM attendu");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    convert:\n      - types: 1077\n        conversion: msm9\n",
	       7, "msm7_3 ou msm7_4");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    convert:\n      - conversion: msm7_3\n", 6,
	       "rtcm_filter.convert.types");
	REFUSE(ECOUTE "rtcm_filter:\n  - pass: 1\n", 4, "rtcm_filter.apply");
}

static void essai_liste_types_en_sequence(void)
{
	struct caster_config c;
	struct erreur err;
	const char *t = ECOUTE "rtcm_filter:\n  - apply: N\n    pass: [1005, 1006]\n    convert: []\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	if (c.listen != nullptr) {
		VERIFIE_ENTIERS(c.rtcm_filter[0].pass.nb, 2);
		VERIFIE_ENTIERS(c.rtcm_filter[0].pass.types[1], 1006);
		VERIFIE_ENTIERS(c.rtcm_filter[0].nb_convert, 0);
		config_liberer(&c);
	}
}

static void essai_fichiers(void)
{
	struct caster_config c;
	struct erreur err;
	VERIFIE(!config_lire_fichier(DONNEES "absent.yaml", &c, &err));
	VERIFIE(strstr(err.texte, "impossible d'ouvrir") != nullptr);
	// Seuls les fichiers ordinaires sont lus : dossier et flux sans fin refusés sans lecture.
	VERIFIE(!config_lire_fichier(DONNEES, &c, &err));
	VERIFIE(strstr(err.texte, "n'est pas un fichier ordinaire") != nullptr);
	VERIFIE(!config_lire_fichier("/dev/zero", &c, &err));
	VERIFIE(strstr(err.texte, "n'est pas un fichier ordinaire") != nullptr);
	// Lecture bornée : un fichier ordinaire plus gros que la limite est refusé.
	char gros[] = "/tmp/caster-essai-gros-XXXXXX";
	int fd = mkstemp(gros);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		VERIFIE(ftruncate(fd, (off_t)YAML_TAILLE_MAX + 1) == 0);
		close(fd);
		VERIFIE(!config_lire_fichier(gros, &c, &err));
		VERIFIE(strstr(err.texte, "trop gros") != nullptr);
		VERIFIE(unlink(gros) == 0);
	}
}

// Relecture : doublons d'écoute comparés par adresse (et non par texte), liste obligatoire vide.
static void essai_relecture_config(void)
{
	REFUSE("listen:\n  - ip: \"::\"\n  - ip: 0::0\n", 3, "écoute en double");
	REFUSE("listen:\n  - ip: ::1\n    port: 80\n  - ip: 0:0::1\n    port: 80\n", 4, "écoute en double");
	REFUSE("listen:\n  - ip: 0.0.0.0\n  - ip: \"::\"\n  - ip: 127.0.0.1\n  - ip: 0.0.0.0\n", 5,
	       "même adresse et même port que ligne 2");
	REFUSE(ECOUTE "rtcm_filter:\n  - apply: N\n    convert:\n      - types: []\n        conversion: msm7_4\n",
	       6, "liste vide");
	struct caster_config c;
	struct erreur err;
	const char *t = "listen:\n  - ip: \"::\"\n  - ip: 0.0.0.0\n  - ip: \"::\"\n    port: 2102\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err)); // IPv4 et IPv6 différentes, ports différents
	config_liberer(&c);
}

// Relecture : aucune erreur ni aucun avertissement ne recopie une valeur lue dans le fichier.
static const char *const FUITES[] = {
	"listen:\n  - ip: SECRET-SENTINELLE\n",
	"listen:\n  - ip: 127.0.0.1\n    port: SECRET-SENTINELLE\n",
	"listen:\n  - ip: 127.0.0.1\n    port: 9SECRET\n",
	"listen:\n  - ip: 127.0.0.1\n    tls: SECRET-SENTINELLE\n",
	"listen:\n  - ip: 127.0.0.1\n    queue_size: [SECRET-SENTINELLE]\n",
	ECOUTE "log_level: SECRET-SENTINELLE\n",
	ECOUTE "hysteresis_m: 1SECRET\n",
	ECOUTE "hysteresis_m: 1e400\n",
	ECOUTE "admin_user: 'SECRET-SENTINELLE:x'\n",
	ECOUTE "trusted_http_proxy: [SECRET-SENTINELLE]\n",
	ECOUTE "trusted_http_proxy: SECRET-SENTINELLE\n",
	ECOUTE "trusted_http_ip_header: \"SECRET SENTINELLE\"\n",
	ECOUTE "graylog:\n  - host: g\n    port: 1\n    authorization: \"Bearer x\" SECRET-SENTINELLE\n",
	ECOUTE "graylog:\n  - host: g\n    port: 1\n    authorization: 'SECRET-SENTINELLE\n",
	ECOUTE "graylog:\n  - host: g\n    port: 1\n    authorization: \"SECRET-SENTINELLE\\q\"\n",
	ECOUTE "graylog:\n  - host: SECRET-SENTINELLE!\n    port: 1\n",
	ECOUTE "graylog:\n  - authorization: SECRET-SENTINELLE\n",
	ECOUTE "syslog:\n  - facility: SECRET-SENTINELLE\n",
	ECOUTE "rtcm_filter:\n  - apply: N\n    pass: 1005,SECRET\n",
	ECOUTE "rtcm_filter:\n  - apply: N\n    pass: [1005, SECRET]\n",
	ECOUTE "rtcm_filter:\n  - apply: SECRET/SENTINELLE\n",
	ECOUTE "rtcm_filter:\n  - apply: N\n    convert:\n      - types: 1\n        conversion: SECRET\n",
	ECOUTE "vbs:\n  - host: h\n    port: 1\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: SECRET\n"
	       "  - host: h\n    port: 2\n    vbs_min_km: 1\n    vbs_max_km: 2\n    vbs_mountpoint: SECRET\n",
	ECOUTE "vbs:\n  - host: h\n    port: 1\n    vbs_min_km: SECRET\n",
	"listen:\n  - ip: \"::\"\n  - ip: 0::0\n",
	"- SECRET-SENTINELLE\n",
	"SECRET-SENTINELLE\n",
	"listen: SECRET-SENTINELLE\n",
	"listen:\n  - SECRET-SENTINELLE\n",
};

static void essai_pas_de_fuite(void)
{
	for (size_t k = 0; k < sizeof FUITES / sizeof FUITES[0]; k++) {
		struct caster_config c;
		struct erreur err;
		bool ok = config_lire_texte(FUITES[k], strlen(FUITES[k]), &c, &err);
		VERIFIE(!ok);
		bool fuite = strstr(err.texte, "SECRET") != nullptr || strstr(err.texte, "::") != nullptr;
		VERIFIE(!fuite);
		if (ok || fuite) {
			fprintf(stderr, "    cas %zu : %s\n", k, err.texte);
		}
		if (ok) {
			config_liberer(&c);
		}
	}
	// Valeurs inconnues sous une clé inconnue : l'avertissement ne nomme que la clé.
	struct caster_config c;
	struct erreur err;
	const char *t = ECOUTE "inconnue: SECRET-SENTINELLE\nautre:\n  - x: SECRET-SENTINELLE\n";
	VERIFIE(config_lire_texte(t, strlen(t), &c, &err));
	for (size_t k = 0; k < c.nb_avertissements; k++) {
		VERIFIE(strstr(c.avertissements[k], "SECRET") == nullptr);
	}
	config_liberer(&c);
}

// Même adresse, comparée une fois lue : sert au refus des doublons au chargement et aux écoutes
// gardées au rechargement (« ::1 » réécrit « 0:0::1 » : même écoute, pas une nouvelle).
static void essai_meme_adresse(void)
{
	VERIFIE(config_meme_adresse("::1", "0:0::1"));
	VERIFIE(config_meme_adresse("::1", "0000:0000:0000:0000:0000:0000:0000:0001"));
	VERIFIE(config_meme_adresse("::", "0::0"));
	VERIFIE(config_meme_adresse("2001:db8::1", "2001:DB8:0:0::1"));
	VERIFIE(config_meme_adresse("127.0.0.1", "127.0.0.1"));
	VERIFIE(config_meme_adresse("0.0.0.0", "0.0.0.0"));
	VERIFIE(!config_meme_adresse("::1", "::2"));
	VERIFIE(!config_meme_adresse("127.0.0.1", "127.0.0.2"));
	VERIFIE(!config_meme_adresse("127.0.0.1", "::ffff:127.0.0.1")); // familles différentes
	VERIFIE(!config_meme_adresse("0.0.0.0", "::"));
	VERIFIE(config_meme_adresse("localhost", "localhost")); // pas une adresse : texte tel quel
	VERIFIE(!config_meme_adresse("localhost", "127.0.0.1"));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_meme_adresse);
	ESSAI(essai_deploy);
	ESSAI(essai_deploy_avec_vbs);
	ESSAI(essai_banc);
	ESSAI(essai_banc_invalide);
	ESSAI(essai_repetition);
	ESSAI(essai_scripts);
	ESSAI(essai_exemple_complet);
	ESSAI(essai_defauts);
	ESSAI(essai_obligations_observees);
	ESSAI(essai_vbs_retry_delay);
	ESSAI(essai_cles_inconnues);
	ESSAI(essai_fabriquees);
	ESSAI(essai_booleens);
	ESSAI(essai_refus);
	ESSAI(essai_liste_types_en_sequence);
	ESSAI(essai_fichiers);
	ESSAI(essai_extensions);
	ESSAI(essai_evenements);
	ESSAI(essai_historique_gelf);
	ESSAI(essai_relais);
	ESSAI(essai_clickhouse);
	ESSAI(essai_relecture_config);
	ESSAI(essai_pas_de_fuite);
	return harnais_bilan();
}
