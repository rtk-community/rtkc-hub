/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster modifiables, partie sans base ni réseau : voir castreg_reglages.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include "castreg_reglages.h"

static const char *const PORTS[] = {"2101", "443", "both"};
static const char *const MDP[] = {"never", "progressive", "block_15min_10"};
static const char *const MFA[] = {"optional", "staff"};
static const char *const ACTION[] = {"signal", "cut"};
static const char *const DETAIL[] = {"off", "24h", MH_DETAIL_PERMANENT_NOM};

static const char *const L2[] = {"off", "on"};

const char *mh_castreg_l2_nom(bool allumee)
{
	return L2[allumee];
}

const char *mh_castreg_action_nom(mh_muette_action a)
{
	return a >= MH_MUETTE_SIGNALER && a <= MH_MUETTE_COUPER ? ACTION[a] : nullptr;
}

const char *mh_castreg_detail_nom(mh_detail d)
{
	return d >= MH_DETAIL_ETEINT && d <= MH_DETAIL_PERMANENT ? DETAIL[d] : nullptr;
}

const char *mh_castreg_ports_nom(mh_ports p)
{
	return p >= MH_PORTS_2101 && p <= MH_PORTS_DEUX ? PORTS[p] : nullptr;
}

const char *mh_castreg_mdp_nom(mh_mdp m)
{
	return m >= MH_MDP_JAMAIS && m <= MH_MDP_15MIN_10 ? MDP[m] : nullptr;
}

const char *mh_castreg_mfa_nom(mh_mfa m)
{
	return m >= MH_MFA_PERMIS && m <= MH_MFA_OPERATEURS ? MFA[m] : nullptr;
}

/* Rang de s dans la liste, ou -1. */
static int rang(const char *s, const char *const *liste, int n)
{
	for (int i = 0; s && i < n; i++)
		if (!strcmp(s, liste[i]))
			return i;
	return -1;
}

static bool date_valide(const char *s)
{
	/* « AAAA-MM-JJTHH:MM:SS.mmmZ » écrit par le hub (castreg.c, mh_castreg_date) */
	if (!s || strlen(s) != 24)
		return false;
	for (size_t i = 0; i < 24; i++) {
		char c = s[i];
		bool chiffre = c >= '0' && c <= '9';
		switch (i) {
		case 4: case 7: if (c != '-') return false; break;
		case 10: if (c != 'T') return false; break;
		case 13: case 16: if (c != ':') return false; break;
		case 19: if (c != '.') return false; break;
		case 23: if (c != 'Z') return false; break;
		default: if (!chiffre) return false;
		}
	}
	return true;
}

bool mh_castreg_reglages_lire(const char *texte, size_t n, mh_castreg_reglages *r)
{
	*r = (mh_castreg_reglages){.mots_de_passe = MH_MDP_DEFAUT, .mfa = MH_MFA_DEFAUT};
	json_error_t e;
	json_t *v = texte ? json_loadb(texte, n, JSON_REJECT_DUPLICATES, &e) : nullptr;
	if (!json_is_object(v)) {
		json_decref(v);
		return false;
	}
	int m = rang(json_string_value(json_object_get(v, "wrong_passwords")), MDP, 3);
	r->mots_de_passe = m < 0 ? MH_MDP_DEFAUT : (mh_mdp)m;
	int f = rang(json_string_value(json_object_get(v, "mfa")), MFA, 2);
	r->mfa = f < 0 ? MH_MFA_DEFAUT : (mh_mfa)f;
	json_t *s = json_object_get(v, "silent_source_s");
	if (json_is_integer(s) && (json_integer_value(s) == 30 || json_integer_value(s) == 60))
		r->muette_s = (int)json_integer_value(s);
	r->muette_action = rang(json_string_value(json_object_get(v, "silent_source_action")), ACTION, 2) == 1
				   ? MH_MUETTE_COUPER
				   : MH_MUETTE_SIGNALER;
	const char *d = json_string_value(json_object_get(v, "ports_written_at"));
	if (date_valide(d))
		memcpy(r->ports_ecrit, d, 25);
	d = json_string_value(json_object_get(v, "log_detail_until"));
	const json_t *forme = json_object_get(v, "log_detail");
	if (forme) {
		if (rang(json_string_value(forme), DETAIL, 3) == MH_DETAIL_PERMANENT)
			r->detail = MH_DETAIL_PERMANENT;
	} else if (date_valide(d)) {
		r->detail = MH_DETAIL_24H;
		memcpy(r->detail_fin, d, 25);
	}
	r->l2 = rang(json_string_value(json_object_get(v, "gps_l2_correction")), L2, 2) == 1;
	json_decref(v);
	return true;
}

json_t *mh_castreg_reglages_json(const mh_castreg_reglages *r)
{
	json_t *v = json_object();
	if (!v)
		return nullptr;
	int rc = 0;
	if (mh_castreg_mdp_nom(r->mots_de_passe))
		rc |= json_object_set_new(v, "wrong_passwords", json_string(mh_castreg_mdp_nom(r->mots_de_passe)));
	if (mh_castreg_mfa_nom(r->mfa))
		rc |= json_object_set_new(v, "mfa", json_string(mh_castreg_mfa_nom(r->mfa)));
	if (r->muette_s == 30 || r->muette_s == 60)
		rc |= json_object_set_new(v, "silent_source_s", json_integer(r->muette_s));
	if (r->muette_action == MH_MUETTE_COUPER)
		rc |= json_object_set_new(v, "silent_source_action", json_string("cut"));
	if (date_valide(r->ports_ecrit))
		rc |= json_object_set_new(v, "ports_written_at", json_string(r->ports_ecrit));
	if (r->detail == MH_DETAIL_PERMANENT)
		rc |= json_object_set_new(v, "log_detail", json_string(MH_DETAIL_PERMANENT_NOM));
	else if (r->detail == MH_DETAIL_24H && date_valide(r->detail_fin))
		rc |= json_object_set_new(v, "log_detail_until", json_string(r->detail_fin));
	if (r->l2)
		rc |= json_object_set_new(v, "gps_l2_correction", json_string("on"));
	if (rc) {
		json_decref(v);
		return nullptr;
	}
	return v;
}

/* Nom de champ montré dans un message : 64 caractères ASCII visibles au plus, « ? » sinon. */
static void nom_sur(const char *k, char out[72])
{
	size_t i = 0;
	for (; k[i] && i < 64; i++)
		out[i] = k[i] > 32 && k[i] < 127 && k[i] != '"' && k[i] != '\\' ? k[i] : '?';
	if (k[i])
		out[i++] = '~';
	out[i] = 0;
}

static int texte_de(const json_t *v, const char *cle, const char *const *liste, int n, int *out, char *err,
		    size_t el)
{
	*out = rang(json_string_value(v), liste, n);
	if (*out >= 0)
		return 0;
	snprintf(err, el, "%s : valeur non permise", cle);
	return -1;
}

int mh_castreg_put_analyser(const json_t *corps, mh_castreg_changement *ch, char *err, size_t el)
{
	*ch = (mh_castreg_changement){0};
	if (!json_is_object(corps)) {
		snprintf(err, el, "le corps doit être un objet JSON");
		return -1;
	}
	if (json_object_size(corps) == 0) {
		snprintf(err, el, "aucun réglage à changer");
		return -1;
	}
	const char *k;
	const json_t *v;
	json_object_foreach((json_t *)corps, k, v)
	{
		int i = -1;
		if (!strcmp(k, "ports")) {
			if (texte_de(v, k, PORTS, 3, &i, err, el) != 0)
				return -1;
			ch->a_ports = true;
			ch->ports = (mh_ports)i;
		} else if (!strcmp(k, "certificate")) {
			static const char *const C[] = {"file", "auto"};
			if (texte_de(v, k, C, 2, &i, err, el) != 0)
				return -1;
			ch->a_certificat = true;
			ch->certificat_auto = i == 1;
		} else if (!strcmp(k, "ntrip_versions")) {
			static const char *const V[] = {"2.0", "all"};
			if (texte_de(v, k, V, 2, &i, err, el) != 0)
				return -1;
			ch->a_versions = true;
			ch->versions_toutes = i == 1;
		} else if (!strcmp(k, "wrong_passwords")) {
			if (texte_de(v, k, MDP, 3, &i, err, el) != 0)
				return -1;
			ch->a_mdp = true;
			ch->mots_de_passe = (mh_mdp)i;
		} else if (!strcmp(k, "mfa")) {
			if (texte_de(v, k, MFA, 2, &i, err, el) != 0)
				return -1;
			ch->a_mfa = true;
			ch->mfa = (mh_mfa)i;
		} else if (!strcmp(k, "silent_source_s")) {
			if (!json_is_integer(v) || (json_integer_value(v) != 30 && json_integer_value(v) != 60)) {
				snprintf(err, el, "silent_source_s : 30 ou 60 (secondes)");
				return -1;
			}
			ch->a_muette = true;
			ch->muette_s = (int)json_integer_value(v);
		} else if (!strcmp(k, "silent_source_action")) {
			if (texte_de(v, k, ACTION, 2, &i, err, el) != 0)
				return -1;
			ch->a_action = true;
			ch->action = (mh_muette_action)i;
		} else if (!strcmp(k, "log_detail")) {
			if (texte_de(v, k, DETAIL, 3, &i, err, el) != 0)
				return -1;
			ch->a_detail = true;
			ch->detail = (mh_detail)i;
		} else if (!strcmp(k, "gps_l2_correction")) {
			if (texte_de(v, k, L2, 2, &i, err, el) != 0)
				return -1;
			ch->a_l2 = true;
			ch->l2 = i == 1;
		} else {
			char nom[72];
			nom_sur(k, nom);
			snprintf(err, el, "réglage inconnu ou non modifiable : %s", nom);
			return -1;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ bloc balisé */

/* La ligne [a, b) (sans le saut de ligne) est-elle la balise m, suivie seulement de blancs ? */
static bool ligne_est(const char *a, const char *b, const char *m)
{
	size_t n = strlen(m);
	if ((size_t)(b - a) < n || memcmp(a, m, n) != 0)
		return false;
	for (const char *p = a + n; p < b; p++)
		if (*p != ' ' && *p != '\t' && *p != '\r')
			return false;
	return true;
}

int mh_castreg_bloc_trouver(const char *texte, size_t n, size_t *debut, size_t *fin)
{
	size_t nd = 0, nf = 0, d = 0, f = 0;
	for (size_t i = 0; i < n;) {
		const char *a = texte + i;
		const char *nl = memchr(a, '\n', n - i);
		const char *b = nl ? nl : texte + n;
		size_t suivant = (size_t)(b - texte) + (nl ? 1 : 0);
		if (ligne_est(a, b, MH_CASTREG_DEBUT)) {
			nd++;
			d = suivant;
		} else if (ligne_est(a, b, MH_CASTREG_FIN)) {
			nf++;
			f = i;
		}
		i = suivant;
	}
	if (nd != 1 || nf != 1 || f < d)
		return -1;
	*debut = d;
	*fin = f;
	return 0;
}

/* Valeur d'une ligne « cle: valeur » ([a, b), blancs de tête déjà retirés) : vrai et [*v, *ve)
 * sans blancs autour, si la ligne commence par `cle` suivi de « : ». */
static bool valeur_de(const char *a, const char *b, const char *cle, const char **v, const char **ve)
{
	size_t n = strlen(cle);
	if ((size_t)(b - a) <= n || memcmp(a, cle, n) != 0 || a[n] != ':')
		return false;
	const char *p = a + n + 1;
	while (p < b && (*p == ' ' || *p == '\t'))
		p++;
	const char *e = b;
	while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		e--;
	*v = p;
	*ve = e;
	return true;
}

mh_ports mh_castreg_bloc_ports(const char *bloc, size_t n)
{
	bool p2101 = false, chiffre = false, dans = false, ce_tls = false;
	long port = -1;
	int nombre = 0;
	for (size_t i = 0;; ) {
		bool fin = i >= n;
		const char *l = bloc + i;
		const char *nl = fin ? nullptr : memchr(l, '\n', n - i);
		const char *b = fin ? l : nl ? nl : bloc + n;
		const char *a = l;
		while (a < b && (*a == ' ' || *a == '\t'))
			a++;
		bool utile = a < b && *a != '#' && *a != '\r';
		bool entree = utile && b - a >= 2 && a[0] == '-' && (a[1] == ' ' || a[1] == '\t');
		/* Fin de l'entrée en cours : nouvelle entrée, ligne sans retrait, ou fin du bloc. */
		if (dans && (fin || entree || (utile && a == l))) {
			if (ce_tls)
				chiffre = true;
			else if (port == 2101)
				p2101 = true;
			dans = false;
		}
		if (fin)
			break;
		if (entree) {
			dans = true;
			ce_tls = false;
			port = -1;
			nombre++;
			a += 2;
			while (a < b && (*a == ' ' || *a == '\t'))
				a++;
		}
		const char *v, *ve;
		if (dans && utile && valeur_de(a, b, "port", &v, &ve)) {
			long x = 0;
			bool ok = v < ve && ve - v <= 5;
			for (const char *p = v; ok && p < ve; p++) {
				ok = *p >= '0' && *p <= '9';
				x = x * 10 + (*p - '0');
			}
			port = ok ? x : -1;
		} else if (dans && utile && valeur_de(a, b, "tls", &v, &ve)) {
			ce_tls = ve - v == 4 && !memcmp(v, "true", 4);
		}
		i = (size_t)(b - bloc) + 1;
	}
	if (nombre == 0)
		return MH_PORTS_INCONNU;
	if (p2101 && chiffre)
		return MH_PORTS_DEUX;
	if (p2101)
		return MH_PORTS_2101;
	if (chiffre)
		return MH_PORTS_443;
	return MH_PORTS_INCONNU;
}

void mh_castreg_bloc_ecrire(mh_ports p, const char *tls_dir, mh_buf *out)
{
	mh_buf_puts(out, "# Bloc réécrit par le hub (Réseau › Caster › Ports d'écoute, variable HUB_CASTER_YAML) :\n"
			 "# ne pas l'éditer à la main ; le caster le lit à son prochain redémarrage.\n"
			 "listen:\n");
	if (p != MH_PORTS_443)
		mh_buf_puts(out, "  # Port public (rovers, bases) : l'API d'administration (/adm/) n'y est pas servie.\n"
				 "  - port:   2101\n"
				 "    ip:     0.0.0.0\n"
				 "    no_adm: true\n");
	mh_buf_puts(out, "  # Écouteur interne pour l'API d'administration (hub, hubctl, mapi) : réseau Docker seulement.\n"
			 "  - port:   2103\n"
			 "    ip:     0.0.0.0\n"
			 "  # NTRIP en TLS par le frontal public (profil compose « public ») : ligne PROXY d'abord.\n"
			 "  - port:   2104\n"
			 "    ip:     0.0.0.0\n"
			 "    no_adm: true\n"
			 "    proxy_protocol: true\n");
	if (p != MH_PORTS_2101)
		mh_buf_putf(out,
			    "  # NTRIP sur TLS côté rovers : publier « 443:2102 » dans docker-compose.yml.\n"
			    "  - port:   2102\n"
			    "    ip:     0.0.0.0\n"
			    "    no_adm: true\n"
			    "    tls:    true\n"
			    "    tls_full_certificate_chain: %s/fullchain.pem\n"
			    "    tls_private_key:            %s/privkey.pem\n",
			    tls_dir, tls_dir);
}

int mh_castreg_bloc_remplacer(const char *texte, size_t n, const char *bloc, size_t bn, mh_buf *out, char *err,
			      size_t el)
{
	size_t d = 0, f = 0;
	if (mh_castreg_bloc_trouver(texte, n, &d, &f) != 0) {
		snprintf(err, el, "balises « %s » et « %s » absentes, en double ou dans le désordre", MH_CASTREG_DEBUT,
			 MH_CASTREG_FIN);
		return -1;
	}
	mh_buf_put(out, texte, d);
	mh_buf_put(out, bloc, bn);
	if (bn > 0 && bloc[bn - 1] != '\n')
		mh_buf_putc(out, '\n');
	mh_buf_put(out, texte + f, n - f);
	if (mh_buf_failed(out)) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ fichiers */

char *mh_castreg_lire_fichier(const char *chemin, size_t *n)
{
	*n = 0;
	int fd = open(chemin, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return nullptr;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (1 << 20)) {
		close(fd);
		return nullptr;
	}
	size_t t = (size_t)st.st_size;
	char *s = malloc(t + 1);
	size_t lu = 0;
	while (s && lu < t) {
		ssize_t r = read(fd, s + lu, t - lu);
		if (r <= 0)
			break;
		lu += (size_t)r;
	}
	close(fd);
	if (!s || lu != t) {
		free(s);
		return nullptr;
	}
	s[t] = 0;
	*n = t;
	return s;
}

/* Écrit `d` dans `chemin` par un fichier temporaire du même dossier, puis rename. */
static int atomique(const char *chemin, const char *d, size_t n, mode_t mode, char *err, size_t el)
{
	static atomic_ulong seq;
	char tmp[PATH_MAX];
	int k = snprintf(tmp, sizeof tmp, "%s.tmp-%ld-%lu", chemin, (long)getpid(), atomic_fetch_add(&seq, 1));
	if (k < 0 || (size_t)k >= sizeof tmp) {
		snprintf(err, el, "chemin trop long");
		return -1;
	}
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) {
		snprintf(err, el, "%s : %s", tmp, strerror(errno));
		return -1;
	}
	bool ok = fchmod(fd, mode) == 0;
	size_t off = 0;
	while (ok && off < n) {
		ssize_t w = write(fd, d + off, n - off);
		ok = w > 0;
		off += w > 0 ? (size_t)w : 0;
	}
	ok = ok && fsync(fd) == 0;
	int e = errno;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, chemin) != 0) {
		e = ok ? errno : e;
		snprintf(err, el, "%s : %s", chemin, strerror(e));
		unlink(tmp);
		return -1;
	}
	return 0;
}

int mh_castreg_ecrire_fichier(const char *chemin, const char *ancien, size_t an, const char *neuf, size_t nn,
			      char *err, size_t el)
{
	struct stat st;
	if (stat(chemin, &st) != 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, el, "%s : fichier absent ou spécial", chemin);
		return -1;
	}
	mode_t mode = st.st_mode & 0777;
	char prec[PATH_MAX];
	int k = snprintf(prec, sizeof prec, "%s.precedent", chemin);
	if (k < 0 || (size_t)k >= sizeof prec) {
		snprintf(err, el, "chemin trop long");
		return -1;
	}
	if (atomique(prec, ancien, an, mode, err, el) != 0 || atomique(chemin, neuf, nn, mode, err, el) != 0)
		return -1;
	/* Le dossier lui-même : les deux noms durent après une coupure de courant. */
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s", chemin);
	char *sl = strrchr(dir, '/');
	if (sl) {
		*(sl == dir ? sl + 1 : sl) = 0;
		int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd >= 0) {
			(void)fsync(dfd);
			close(dfd);
		}
	}
	return 0;
}

bool mh_castreg_inscriptible(const char *chemin)
{
	char dir[PATH_MAX];
	int k = chemin ? snprintf(dir, sizeof dir, "%s", chemin) : -1;
	if (k <= 0 || (size_t)k >= sizeof dir || access(chemin, W_OK) != 0)
		return false;
	char *sl = strrchr(dir, '/');
	if (!sl)
		return access(".", W_OK | X_OK) == 0;
	*(sl == dir ? sl + 1 : sl) = 0;
	return access(dir, W_OK | X_OK) == 0;
}

int mh_castreg_cert_expire(const char *chemin, time_t *quand, char *err, size_t el)
{
	BIO *b = BIO_new_file(chemin, "r");
	if (!b) {
		snprintf(err, el, "fichier illisible");
		return -1;
	}
	X509 *x = PEM_read_bio_X509(b, nullptr, nullptr, nullptr);
	BIO_free(b);
	if (!x) {
		snprintf(err, el, "aucun certificat PEM lisible");
		return -1;
	}
	ASN1_TIME *zero = ASN1_TIME_set(nullptr, 0);
	int jours = 0, secs = 0;
	int ok = zero && ASN1_TIME_diff(&jours, &secs, zero, X509_get0_notAfter(x));
	ASN1_TIME_free(zero);
	X509_free(x);
	if (!ok) {
		snprintf(err, el, "date d'expiration illisible");
		return -1;
	}
	*quand = (time_t)jours * 86400 + (time_t)secs;
	return 0;
}
