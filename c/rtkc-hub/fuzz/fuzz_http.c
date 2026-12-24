/*
 * Cible libFuzzer : une requête HTTP complète, octets bruts du réseau, à travers tout le socle
 * sans réseau ni base : lecture de la tête, corps (longueur ou morceaux), routeur, garde du
 * navigateur (Host, Origin, CORS, limite), adresse du client, paramètres de chemin, corps JSON
 * (jansson, comme les routes), répartition et écriture de la réponse.
 */
#include <jansson.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "garde.h"
#include "http.h"
#include "routes.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static mh_app app;
	static bool init;
	if (!init) {
		init = true;
		if (mh_strlist_push(&app.cfg.allowed_hosts, "hub.exemple.fr", 14) ||
		    mh_strlist_push(&app.cfg.allowed_hosts, "*.maison.lan", 12) ||
		    mh_strlist_push(&app.cfg.allowed_origins, "https://outil.exemple.fr", 24) ||
		    mh_netlist_parse("127.0.0.1,172.16.0.0/12", &app.cfg.trusted_proxies) != 2)
			abort();
		app.version = "0.0.0";
	}
	/* Adresse abrégée des journaux et des alertes (audit de conservation, décision D4) : quel
	 * que soit le texte reçu (X-Forwarded-For, adresse annoncée par l'agent de l'hôte), la sortie
	 * est le texte fixe ou une adresse abrégée, jamais un morceau recopié de l'entrée. */
	{
		char abr[MH_IP_TRONQUEE_MAX];
		size_t al = size < 96 ? size : 96;
		mh_ip_tronquee((const char *)data, al, abr);
		size_t n = strnlen(abr, sizeof abr);
		if (n == 0 || n >= sizeof abr)
			abort();
		if (strcmp(abr, "adresse illisible") != 0) {
			bool v4 = n >= 7 && !strcmp(abr + n - 2, ".x");
			bool v6 = n >= 8 && !strcmp(abr + n - 3, "::x");
			if (!v4 && !v6)
				abort();
			for (size_t i = 0; i + (v6 ? 3 : 2) < n; i++) {
				char ch = abr[i];
				bool chiffre = ch >= '0' && ch <= '9';
				if (!(chiffre || ch == (v6 ? ':' : '.') || (v6 && ch >= 'a' && ch <= 'f')))
					abort();
			}
		}
	}
	/* Copie exacte (sans zéro final) : toute lecture au-delà est vue par ASan. */
	char *buf = malloc(size ? size : 1);
	if (!buf)
		return 0;
	memcpy(buf, data, size);
	mh_http_head h;
	long r = mh_http_parse_head(buf, size, &h);
	if (r > 0) {
		size_t head = (size_t)r;
		mh_match m;
		mh_route_find(&h, &m);
		/* Une seule lecture du chemin (audit de décembre 2026, H-04) : la même requête écrite
		 * en forme « origine » (cible = chemin du routeur) trouve la même route et donne la même
		 * portée à un compte IA que la cible reçue (forme absolue comprise). */
		{
			mh_http_head h2 = h;
			h2.path = mh_http_request_path(&h);
			mh_match m2;
			mh_route_find(&h2, &m2);
			if (m2.route != m.route || mh_agent_in_scope(&h2) != mh_agent_in_scope(&h))
				abort();
			if (h2.path.n == 0 || h2.path.p[0] != '/') {
				/* cible « * » (OPTIONS) : seule forme sans barre de tête */
				if (!(h.method == MH_M_OPTIONS && mh_slice_eq(h2.path, "*")))
					abort();
			}
		}
		mh_buf body;
		mh_buf_init(&body, m.max_body);
		size_t used = 0;
		bool have_body = true;
		if (h.chunked) {
			int r1 = mh_http_chunked(buf + head, size - head, 65536, &body, &used);
			have_body = r1 == 1;
			/* Le même corps donné par tranches (taille tirée de l'entrée), comme le serveur le
			 * reçoit : même verdict, mêmes octets décodés, mêmes octets consommés, et jamais
			 * plus de 16 Kio en attente (audit de décembre 2026, H-03). */
			mh_chunked st;
			mh_chunked_init(&st);
			mh_buf fil;
			mh_buf_init(&fil, m.max_body);
			size_t n = size - head, debut = 0, fin = 0, pas = 1 + (size_t)(data[size - 1] % 61);
			int r2 = 0;
			while (fin < n && r2 == 0) {
				fin = fin + pas < n ? fin + pas : n;
				for (;;) {
					size_t u = 0;
					r2 = mh_http_chunked_feed(&st, buf + head + debut, fin - debut, 65536, &fil, &u);
					if (u > fin - debut)
						abort();
					debut += u;
					if (r2 != 0 || u == 0)
						break;
				}
				if (r2 == 0 && fin - debut > MH_CHUNKED_TRAILER_MAX)
					abort();
			}
			if (r1 != r2)
				abort();
			if (r1 == 1 && (debut != used || fil.len != body.len ||
					(body.len && memcmp(fil.data, body.data, body.len) != 0)))
				abort();
			mh_buf_free(&fil);
		} else if (h.has_length) {
			if (h.content_length <= size - head)
				mh_buf_put(&body, buf + head, (size_t)h.content_length);
			else
				have_body = false;
		}
		unsigned char peer[16] = {127, 0, 0, 1}, out[16];
		size_t ol;
		mh_client_ip(peer, 4, &h, &app.cfg.trusted_proxies, out, &ol);
		/* L'adresse annoncée par X-Forwarded-For est choisie par l'attaquant (IPv4, IPv6, IPv4
		 * projetée) : garde du tunnel et texte de l'adresse, relu à l'identique. Le même client
		 * vu par un écouteur « [::] » (pair « ::ffff:127.0.0.1 ») donne la même adresse retenue. */
		(void)mh_peer_vpn_allowed(out, ol, "10.88.0");
		if (ol == 16) {
			char txt[64];
			unsigned char relu[16];
			size_t rl = 0;
			mh_ipv6_text(out, txt);
			if (!mh_ip_parse(txt, strlen(txt), relu, &rl) || rl != 16 || memcmp(relu, out, 16) != 0)
				abort();
		}
		static const unsigned char projete[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1};
		unsigned char out6[16];
		size_t ol6;
		mh_client_ip(projete, 16, &h, &app.cfg.trusted_proxies, out6, &ol6);
		if (ol6 != ol || memcmp(out6, out, ol) != 0)
			abort();
		(void)mh_peer_vpn_allowed(projete, 16, "10.88.0");
		/* Adresse reconstruite depuis Host : jamais un autre caractère que ceux d'un nom, d'une
		 * adresse ou d'un port, et relue à l'identique. */
		const mh_slice *hote = mh_http_get(&h, "host");
		if (hote) {
			mh_buf nom, aut, nom2, aut2;
			mh_buf_init(&nom, 1024);
			mh_buf_init(&aut, 1024);
			mh_buf_init(&nom2, 1024);
			mh_buf_init(&aut2, 1024);
			if (mh_host_autorite(*hote, &nom, &aut)) {
				if (strspn(aut.data, "abcdefghijklmnopqrstuvwxyz0123456789-_.:[]") != aut.len ||
				    !mh_host_autorite((mh_slice){aut.data, aut.len}, &nom2, &aut2) ||
				    strcmp(aut.data, aut2.data) != 0 || strcmp(nom.data, nom2.data) != 0)
					abort();
			}
			mh_buf_free(&nom);
			mh_buf_free(&aut);
			mh_buf_free(&nom2);
			mh_buf_free(&aut2);
		}
		mh_ctx c;
		memset(&c, 0, sizeof c);
		c.app = &app;
		c.req = &h;
		c.body = body.data ? body.data : "";
		c.body_len = body.len;
		memcpy(c.peer_bin, peer, 4);
		c.peer_len = 4;
		mh_resp_init(&c.resp);
		if (!mh_precheck(&c, &m) && have_body) {
			if (body.len) {
				json_error_t e;
				json_t *j = json_loadb(body.data, body.len, JSON_REJECT_DUPLICATES, &e);
				json_decref(j);
			}
			mh_dispatch(&c, &m);
		}
		mh_buf out_buf;
		mh_buf_init(&out_buf, 0);
		if (mh_resp_serialize(&c.resp, h.minor, h.method == MH_M_HEAD, h.keep_alive, false,
				      true, &out_buf) == 0 && out_buf.len < 12)
			abort(); /* une réponse écrite a au moins sa ligne d'état */
		mh_buf_free(&out_buf);
		mh_ctx_free(&c);
		mh_buf_free(&body);
	}
	free(buf);
	return 0;
}
