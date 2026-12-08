// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster-nats : lit les événements du caster sur sa prise Unix (SOCK_SEQPACKET) et les publie
// vers un serveur NATS, en TLS seulement (docs/extensions/caster-nats.md,
// docs/contrats/evenements.md § 8). Programme à part : nats.c lance ses propres fils et ne peut
// pas entrer dans le caster (docs/extensions/modules-externes.md § 2).
//
// Deux fils à nous :
// - le fil principal lit la prise et range chaque message accepté dans une file bornée
//   (queue_max, le plus ancien jeté quand elle est pleine). Il n'appelle **jamais** nats.c : un
//   serveur NATS figé (processus arrêté, hôte disparu sans RST) ne peut pas l'arrêter, la prise
//   reste lue et le caster n'est jamais retenu ;
// - le fil de publication vide la file vers NATS. S'il est retenu par une écriture, c'est au plus
//   ECRITURE_MS (délai d'écriture de nats.c) ; un serveur muet est vu en 2 pings au plus.
// Les signaux d'arrêt ne vont qu'au fil principal (bloqués dans tous les autres, ceux de nats.c
// compris). Arrêt : la file est vidée VIDAGE_FINAL_MS au plus (horloge monotone), puis la
// connexion est fermée ; au pire VIDAGE_FINAL_MS + 2 × ECRITURE_MS en tout.
//
// Codes de sortie : 0 arrêt normal (SIGTERM, SIGINT) ou --check réussi ; 1 configuration ou
// démarrage impossibles ; 2 mauvaise utilisation.
//
// Hors POSIX.1-2008, justifié : SO_PEERCRED (Linux), comme src/evt/prise.c.

#define _POSIX_C_SOURCE 200809L

#include <asm/socket.h>
#include <errno.h>
#include <fcntl.h>
#include <nats/nats.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "commun/fichier.h"
#include "commun/version.h"
#include "nats/relais.h"

struct identite_pair {
	int32_t pid;
	uint32_t uid;
	uint32_t gid;
};
static_assert(sizeof(struct identite_pair) == 12, "struct ucred du noyau Linux");

enum {
	ATTENTE_MS = 200,             // pas de la boucle de lecture (signaux, bilan)
	BILAN_S = 60,                 // bilan au journal toutes les minutes s'il a changé
	LUS_PAR_TOUR = 1000,          // messages lus au plus d'une traite
	DELAI_CONNEXION_MS = 2000,
	ATTENTE_RECONNEXION_MS = 1000,
	ECRITURE_MS = 1000,           // délai d'écriture vers NATS (natsOptions_SetWriteDeadline)
	PING_MS = 2000,               // ping vers NATS ; 2 sans réponse : connexion tenue pour perdue
	PINGS_SANS_REPONSE = 2,
	VIDAGE_FINAL_MS = 1000,       // à l'arrêt, temps donné à la file pour partir
	PAUSE_ACCEPT_MS = 1000,       // plus de descripteurs : écoute remise une seconde plus tard
};

static volatile sig_atomic_t arret;

static void sur_signal(int numero)
{
	(void)numero;
	arret = 1;
}

// Ligne de journal sur la sortie d'erreur : « caster-nats: texte ».
[[gnu::format(printf, 1, 2)]] static void dire(const char *format, ...)
{
	char t[512];
	va_list a;
	va_start(a, format);
	int l = vsnprintf(t, sizeof t, format, a);
	va_end(a);
	if (l < 0) {
		return;
	}
	(void)fprintf(stderr, "caster-nats: %s\n", t);
}

[[nodiscard]] static int64_t maintenant_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
		return (int64_t)time(nullptr) * 1000;
	}
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

struct compteurs {
	uint64_t recus;
	uint64_t publies;
	uint64_t refuses[RELAIS_NB_VERDICTS];
};

// État partagé par les deux fils, sous `verrou`.
struct partage {
	pthread_mutex_t verrou;
	pthread_cond_t reveil;   // message ajouté, ou arrêt demandé (horloge monotone)
	struct relais_file file;
	struct compteurs c;
	natsConnection *nc;
	bool arreter;            // demandé par le fil principal
	int64_t echeance_ms;     // fin du vidage final
	bool fini;               // le fil de publication est sorti
};

static void deconnecte_cb(natsConnection *nc, void *arg)
{
	(void)nc;
	(void)arg;
	dire("NATS disconnected, events wait in the queue");
}

static void reconnecte_cb(natsConnection *nc, void *arg)
{
	(void)nc;
	(void)arg;
	dire("NATS reconnected");
}

static void connecte_cb(natsConnection *nc, void *arg)
{
	(void)nc;
	(void)arg;
	dire("NATS connected");
}

static void usage(FILE *f)
{
	(void)fprintf(f, "Utilisation : caster-nats -c FICHIER [--check]\n"
			 "  -c FICHIER   configuration (caster-nats.yaml)\n"
			 "  --check      vérifier la configuration et les fichiers qu'elle nomme, puis s'arrêter\n"
			 "  --version    version\n"
			 "Signaux : SIGTERM, SIGINT arrêtent (la file est vidée 1 s au plus).\n");
}

// Chemins de la configuration résolus par rapport à son dossier.
[[nodiscard]] static bool resoudre(const char *config, char **chemin)
{
	if (*chemin == nullptr) {
		return true;
	}
	char *r = fichier_chemin(config, *chemin);
	if (r == nullptr) {
		return false;
	}
	free(*chemin);
	*chemin = r;
	return true;
}

// Dossier de la prise : à l'utilisateur effectif, sans droit pour le groupe ni les autres (seul
// un programme de ce même utilisateur peut s'y connecter ou s'y mettre à notre place).
[[nodiscard]] static bool dossier_sur(const char *prise)
{
	char d[sizeof((struct sockaddr_un){}.sun_path)];
	const char *b = strrchr(prise, '/');
	size_t l = b == nullptr ? 0 : (b == prise ? 1 : (size_t)(b - prise));
	if (l >= sizeof d) {
		return false;
	}
	if (l == 0) {
		d[0] = '.';
		l = 1;
	} else {
		memcpy(d, prise, l);
	}
	d[l] = '\0';
	struct stat st;
	return stat(d, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() && (st.st_mode & 077) == 0;
}

[[nodiscard]] static int ecouter(const char *chemin)
{
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	size_t l = strlen(chemin);
	if (l == 0 || l >= sizeof a.sun_path) {
		dire("socket path empty or longer than %zu bytes", sizeof a.sun_path - 1);
		return -1;
	}
	if (!dossier_sur(chemin)) {
		dire("directory of %s must belong to this user with mode 0700", chemin);
		return -1;
	}
	struct stat st;
	if (lstat(chemin, &st) == 0) {
		if (!S_ISSOCK(st.st_mode)) {
			dire("%s exists and is not a socket, not replaced", chemin);
			return -1;
		}
		(void)unlink(chemin); // prise d'une vie précédente
	}
	memcpy(a.sun_path, chemin, l + 1);
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	// Prise créée directement en 0600 (umask posé le temps du bind) : jamais d'instant où elle
	// serait plus ouverte (le dossier 0700 protège déjà ; ceci en plus).
	mode_t avant = umask(0177); // prise Unix : 0777 moins le umask, soit 0600
	bool lie = fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
		   bind(fd, (const struct sockaddr *)&a, sizeof a) == 0;
	int e = errno;
	(void)umask(avant);
	errno = e;
	if (!lie || listen(fd, 4) != 0) {
		dire("can't listen on %s: %s", chemin, strerror(errno));
		if (fd >= 0) {
			close(fd);
		}
		return -1;
	}
	return fd;
}

// Nouvelle connexion du caster : gardée si elle vient du même utilisateur (SO_PEERCRED). Une
// seule à la fois : la nouvelle remplace l'ancienne (caster redémarré). Faux si accept manque
// de descripteurs ou de mémoire (l'écoute est alors mise en pause : sinon elle serait signalée
// prête sans fin).
[[nodiscard]] static bool accepter(int ecoute, int *client)
{
	int c = accept(ecoute, nullptr, nullptr);
	if (c < 0) {
		return !(errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM);
	}
	struct identite_pair id = {};
	socklen_t l = sizeof id;
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &id, &l) != 0 || l != sizeof id) {
		dire("peer identity unknown, closed");
		close(c);
		return true;
	}
	if (id.uid != (uint32_t)geteuid()) {
		dire("peer runs as uid %lu, not ours, closed", (unsigned long)id.uid);
		close(c);
		return true;
	}
	if (fcntl(c, F_SETFD, FD_CLOEXEC) != 0 || fcntl(c, F_SETFL, O_NONBLOCK) != 0) {
		close(c);
		return true;
	}
	if (*client >= 0) {
		close(*client);
	}
	*client = c;
	dire("caster connected (pid %ld)", (long)id.pid);
	return true;
}

// Lit ce qui attend sur la prise du caster (fil principal ; jamais d'appel à nats.c). Faux si
// la prise est fermée.
[[nodiscard]] static bool lire_messages(int client, const char *nom, struct partage *p)
{
	char m[RELAIS_MESSAGE_MAX + 1];
	for (int k = 0; k < LUS_PAR_TOUR; k++) {
		// MSG_TRUNC : la vraie longueur est rendue même si le message ne tient pas.
		ssize_t n = recv(client, m, sizeof m, MSG_TRUNC);
		if (n < 0) {
			return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
		}
		if (n == 0) {
			return false;
		}
		char sujet[RELAIS_SUJET_MAX];
		enum relais_verdict v = (size_t)n > RELAIS_MESSAGE_MAX ? RELAIS_TROP_GROS
								     : relais_sujet(m, (size_t)n, nom, sujet);
		pthread_mutex_lock(&p->verrou);
		p->c.recus++;
		if (v != RELAIS_OK) {
			p->c.refuses[v]++;
		} else {
			(void)relais_file_ajouter(&p->file, sujet, m, (size_t)n);
			pthread_cond_signal(&p->reveil);
		}
		pthread_mutex_unlock(&p->verrou);
	}
	return true;
}

static void attendre_jusqua(struct partage *p, int64_t ms)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
		return;
	}
	t.tv_sec += ms / 1000;
	t.tv_nsec += (ms % 1000) * 1000000;
	if (t.tv_nsec >= 1000000000) {
		t.tv_sec++;
		t.tv_nsec -= 1000000000;
	}
	(void)pthread_cond_timedwait(&p->reveil, &p->verrou, &t);
}

// Fil de publication : prend le plus ancien message, le publie hors du verrou, le remet en tête
// si la publication échoue. Seul ce fil appelle natsConnection_Publish.
[[nodiscard]] static void *publier(void *arg)
{
	struct partage *p = arg;
	pthread_mutex_lock(&p->verrou);
	for (;;) {
		if (p->arreter && (p->file.nb == 0 || maintenant_ms() >= p->echeance_ms)) {
			break;
		}
		if (p->file.nb == 0) {
			attendre_jusqua(p, ATTENTE_MS); // réveillé par un message ou par l'arrêt
			continue;
		}
		// L'état de la connexion est lu hors de notre verrou : nats.c peut retenir cet appel le
		// temps d'une écriture lente, et le fil principal ne doit jamais attendre notre verrou
		// plus que le temps d'un ajout dans la file.
		pthread_mutex_unlock(&p->verrou);
		bool connecte = natsConnection_Status(p->nc) == NATS_CONN_STATUS_CONNECTED;
		pthread_mutex_lock(&p->verrou);
		if (!connecte) {
			attendre_jusqua(p, ATTENTE_MS);
			continue;
		}
		struct relais_element *e = relais_file_prendre(&p->file);
		if (e == nullptr) {
			continue;
		}
		pthread_mutex_unlock(&p->verrou);
		// Hors du verrou : une écriture retenue par un serveur lent (au plus ECRITURE_MS)
		// n'empêche pas le fil principal de lire la prise et de remplir la file.
		natsStatus s = natsConnection_Publish(p->nc, e->sujet, e->octets, (int)e->n);
		pthread_mutex_lock(&p->verrou);
		if (s == NATS_OK) {
			p->c.publies++;
			free(e);
		} else {
			relais_file_remettre(&p->file, e);
			attendre_jusqua(p, ATTENTE_MS);
		}
	}
	p->fini = true;
	pthread_cond_broadcast(&p->reveil);
	pthread_mutex_unlock(&p->verrou);
	return nullptr;
}

static void bilan(struct partage *p)
{
	pthread_mutex_lock(&p->verrou);
	struct compteurs c = p->c;
	size_t nb = p->file.nb;
	uint64_t jetes = p->file.jetes;
	pthread_mutex_unlock(&p->verrou);
	dire("received %llu, published %llu, waiting %zu, dropped (queue full) %llu, refused: too large %llu, "
	     "not JSON %llu, other name %llu, unknown type %llu",
	     (unsigned long long)c.recus, (unsigned long long)c.publies, nb, (unsigned long long)jetes,
	     (unsigned long long)c.refuses[RELAIS_TROP_GROS], (unsigned long long)c.refuses[RELAIS_ILLISIBLE],
	     (unsigned long long)c.refuses[RELAIS_AUTRE_NOM], (unsigned long long)c.refuses[RELAIS_TYPE]);
}

[[nodiscard]] static natsOptions *options(const struct relais_config *cfg, struct erreur *err)
{
	natsOptions *o = nullptr;
	char *u = nullptr;
	char *p = nullptr;
	if (cfg->credentials_file != nullptr && !relais_identifiants_lire(cfg->credentials_file, &u, &p, err)) {
		return nullptr;
	}
	natsStatus s = natsOptions_Create(&o);
	const char *etape = "options";
	if (s == NATS_OK) {
		etape = "url";
		s = natsOptions_SetURL(o, cfg->url);
	}
	if (s == NATS_OK) {
		// Un seul serveur : ceux qu'une grappe annoncerait ne sont pas suivis.
		s = natsOptions_SetIgnoreDiscoveredServers(o, true);
	}
	if (s == NATS_OK) {
		etape = "tls";
		s = natsOptions_SetSecure(o, true);
	}
	if (s == NATS_OK) {
		etape = "ca_file";
		s = natsOptions_LoadCATrustedCertificates(o, cfg->ca_file);
	}
	if (s == NATS_OK && cfg->cert_file != nullptr) {
		etape = "cert_file/key_file";
		s = natsOptions_LoadCertificatesChain(o, cfg->cert_file, cfg->key_file);
	}
	if (s == NATS_OK && u != nullptr) {
		etape = "credentials";
		// nats.c garde sa propre copie : son effacement n'est pas garanti (note des modules § 2).
		s = natsOptions_SetUserInfo(o, u, p);
	}
	relais_identifiants_liberer(u, p);
	if (s == NATS_OK) {
		etape = "reconnect";
		s = natsOptions_SetTimeout(o, DELAI_CONNEXION_MS);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetMaxReconnect(o, -1);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetReconnectWait(o, ATTENTE_RECONNEXION_MS);
	}
	if (s == NATS_OK) {
		// Par défaut, nats.c cesse pour toujours de se reconnecter après deux refus
		// d'authentification identiques, quel que soit le réglage au-dessus : un mot de passe faux
		// au démarrage, ou un serveur relancé un moment avec un autre mot de passe, et plus aucun
		// événement ne partait jusqu'à un redémarrage à la main (relecture du 02/12/2026). Le
		// contrat dit « sans fin » : un refus se réessaie comme une panne.
		s = natsOptions_SetIgnoreAuthErrorAbort(o, true);
	}
	if (s == NATS_OK) {
		// Serveur figé : une écriture ne retient pas plus d'ECRITURE_MS, un serveur muet est vu
		// en PINGS_SANS_REPONSE pings.
		etape = "deadlines";
		s = natsOptions_SetWriteDeadline(o, ECRITURE_MS);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetPingInterval(o, PING_MS);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetMaxPingsOut(o, PINGS_SANS_REPONSE);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetName(o, "caster-nats");
	}
	if (s == NATS_OK) {
		s = natsOptions_SetDisconnectedCB(o, deconnecte_cb, nullptr);
	}
	if (s == NATS_OK) {
		s = natsOptions_SetReconnectedCB(o, reconnecte_cb, nullptr);
	}
	if (s == NATS_OK) {
		// Premier essai raté : nats.c réessaie dans ses fils, sans bloquer (connecte_cb à la fin).
		s = natsOptions_SetRetryOnFailedConnect(o, true, connecte_cb, nullptr);
	}
	if (s != NATS_OK) {
		erreur_fixer(err, 0, "%s : %s", etape, natsStatus_GetText(s));
		natsOptions_Destroy(o);
		return nullptr;
	}
	return o;
}

// Seules les autorités de ca_file sont crues. nats.c ajoute aussi celles du système
// (SSL_CTX_set_default_verify_paths) : ses emplacements, lus par OpenSSL dans ces variables
// d'environnement, sont tournés vers un chemin qui n'existe pas, avant toute ouverture de TLS ;
// ils remplacent aussi le magasin compilé (OPENSSLDIR), qui n'est lu qu'en leur absence.
// Attention : OpenSSL ignore ces variables dans un programme setuid ou setgid
// (ossl_safe_getenv) ; caster-nats ne doit donc jamais être installé ainsi, sinon les
// autorités du système seraient de nouveau crues.
[[nodiscard]] static bool sans_autorites_du_systeme(void)
{
	static const char RIEN[] = "/caster-nats/aucune-autorite-du-systeme";
	return setenv("SSL_CERT_FILE", RIEN, 1) == 0 && setenv("SSL_CERT_DIR", RIEN, 1) == 0 &&
	       setenv("SSL_CERT_URI", RIEN, 1) == 0;
}

int main(int argc, char **argv) // nodiscard: non, point d'entrée du programme
{
	const char *chemin = nullptr;
	bool verifier = false;
	for (int k = 1; k < argc; k++) {
		if (strcmp(argv[k], "-c") == 0 && k + 1 < argc && chemin == nullptr) {
			chemin = argv[++k];
		} else if (strcmp(argv[k], "--check") == 0) {
			verifier = true;
		} else if (strcmp(argv[k], "--version") == 0) {
			printf("caster-nats %s (nats.c %s)\n", CASTER_VERSION, nats_GetVersion());
			return 0;
		} else if (strcmp(argv[k], "-h") == 0 || strcmp(argv[k], "--help") == 0) {
			usage(stdout);
			return 0;
		} else {
			usage(stderr);
			return 2;
		}
	}
	if (chemin == nullptr) {
		usage(stderr);
		return 2;
	}
	struct relais_config cfg;
	struct erreur err;
	if (!relais_config_lire(chemin, &cfg, &err)) {
		(void)fprintf(stderr, "%s:%lu: erreur : %s\n", chemin, err.ligne, err.texte);
		return 1;
	}
	if (!resoudre(chemin, &cfg.socket) || !resoudre(chemin, &cfg.ca_file) ||
	    !resoudre(chemin, &cfg.credentials_file) || !resoudre(chemin, &cfg.cert_file) ||
	    !resoudre(chemin, &cfg.key_file) || !sans_autorites_du_systeme()) {
		dire("out of memory");
		relais_config_liberer(&cfg);
		return 1;
	}
	// Signaux d'arrêt bloqués avant nats.c et notre second fil : tous les fils créés ensuite en
	// héritent ; seul le fil principal les reçoit (débloqués plus bas, pour lui seul).
	sigset_t arrets;
	sigemptyset(&arrets);
	sigaddset(&arrets, SIGTERM);
	sigaddset(&arrets, SIGINT);
	(void)pthread_sigmask(SIG_BLOCK, &arrets, nullptr);
	struct sigaction a = {.sa_handler = sur_signal};
	sigemptyset(&a.sa_mask);
	(void)sigaction(SIGTERM, &a, nullptr);
	(void)sigaction(SIGINT, &a, nullptr);
	struct sigaction ign = {.sa_handler = SIG_IGN};
	sigemptyset(&ign.sa_mask);
	(void)sigaction(SIGPIPE, &ign, nullptr);

	int code = 1;
	struct partage p = {};
	bool verrous = false;
	pthread_t publieur;
	natsOptions *o = nullptr;
	int ecoute = -1;
	int client = -1;
	bool ouvert = false;
	pthread_condattr_t ca;
	if (pthread_condattr_init(&ca) != 0 || pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) != 0 ||
	    pthread_cond_init(&p.reveil, &ca) != 0 || pthread_mutex_init(&p.verrou, nullptr) != 0) {
		dire("can't create locks");
		goto fin;
	}
	(void)pthread_condattr_destroy(&ca);
	verrous = true;
	if (nats_Open(-1) != NATS_OK) {
		dire("nats.c can't start");
		goto fin;
	}
	ouvert = true;
	o = options(&cfg, &err);
	if (o == nullptr) {
		dire("configuration refused (%s)", err.texte);
		goto fin;
	}
	if (verifier) {
		printf("%s : configuration valide\n", chemin);
		code = 0;
		goto fin;
	}
	if (!relais_file_init(&p.file, (size_t)cfg.queue_max)) {
		dire("out of memory");
		goto fin;
	}
	ecoute = ecouter(cfg.socket);
	if (ecoute < 0) {
		goto fin;
	}
	dire("listening on %s, publishing to %s as caster.%s.*", cfg.socket, cfg.url, cfg.name);
	natsStatus s = natsConnection_Connect(&p.nc, o);
	if (s != NATS_OK && s != NATS_NOT_YET_CONNECTED) {
		dire("NATS connection refused (%s)", natsStatus_GetText(s));
		goto fin;
	}
	if (s == NATS_OK) {
		dire("NATS connected");
	} else {
		dire("NATS not reachable yet, retrying every %d ms; events wait in the queue (max %lld)",
		     ATTENTE_RECONNEXION_MS, (long long)cfg.queue_max);
	}
	if (pthread_create(&publieur, nullptr, publier, &p) != 0) {
		dire("can't start the publishing thread");
		goto fin;
	}
	// Plus aucun saut vers « fin » après ce point : le fil est toujours rejoint ci-dessous.
	(void)pthread_sigmask(SIG_UNBLOCK, &arrets, nullptr);

	struct compteurs vu = {};
	uint64_t jetes_vus = 0;
	time_t dernier_bilan = time(nullptr);
	int64_t pause_accept = 0;
	while (!arret) {
		bool ecouter_aussi = maintenant_ms() >= pause_accept;
		struct pollfd fds[2];
		nfds_t n = 0;
		int i_ecoute = -1;
		int i_client = -1;
		if (ecouter_aussi) {
			i_ecoute = (int)n;
			fds[n++] = (struct pollfd){.fd = ecoute, .events = POLLIN};
		}
		if (client >= 0) {
			i_client = (int)n;
			fds[n++] = (struct pollfd){.fd = client, .events = POLLIN};
		}
		int r = poll(fds, n, ATTENTE_MS);
		if (r < 0 && errno != EINTR) {
			dire("poll: %s", strerror(errno));
			break;
		}
		if (r > 0 && i_ecoute >= 0 && (fds[i_ecoute].revents & POLLIN) != 0 && !accepter(ecoute, &client)) {
			dire("accept: %s, listening paused for 1 second", strerror(errno));
			pause_accept = maintenant_ms() + PAUSE_ACCEPT_MS;
		}
		if (r > 0 && i_client >= 0 && client >= 0 && (fds[i_client].revents & (POLLIN | POLLHUP | POLLERR)) != 0 &&
		    !lire_messages(client, cfg.name, &p)) {
			dire("caster disconnected");
			close(client);
			client = -1;
		}
		time_t t = time(nullptr);
		if (t - dernier_bilan >= BILAN_S) {
			pthread_mutex_lock(&p.verrou);
			bool change = memcmp(&p.c, &vu, sizeof vu) != 0 || p.file.jetes != jetes_vus;
			vu = p.c;
			jetes_vus = p.file.jetes;
			pthread_mutex_unlock(&p.verrou);
			if (change) {
				bilan(&p);
			}
			dernier_bilan = t;
		}
	}
	// Arrêt : la file a VIDAGE_FINAL_MS (horloge monotone) pour partir, puis le fil de
	// publication s'arrête (une écriture en cours finit en ECRITURE_MS au plus).
	pthread_mutex_lock(&p.verrou);
	p.arreter = true;
	p.echeance_ms = maintenant_ms() + VIDAGE_FINAL_MS;
	pthread_cond_broadcast(&p.reveil);
	pthread_mutex_unlock(&p.verrou);
	(void)pthread_join(publieur, nullptr);
	if (natsConnection_Status(p.nc) == NATS_CONN_STATUS_CONNECTED) {
		(void)natsConnection_FlushTimeout(p.nc, ECRITURE_MS);
	}
	bilan(&p);
	dire("stopping");
	code = 0;
fin:
	if (client >= 0) {
		close(client);
	}
	if (ecoute >= 0) {
		close(ecoute);
		(void)unlink(cfg.socket);
	}
	natsConnection_Destroy(p.nc);
	natsOptions_Destroy(o);
	if (ouvert) {
		// Attend la fin des fils de nats.c : rien ne reste en mémoire à la sortie (valgrind).
		(void)nats_CloseAndWait(5000);
	}
	relais_file_liberer(&p.file);
	if (verrous) {
		(void)pthread_cond_destroy(&p.reveil);
		(void)pthread_mutex_destroy(&p.verrou);
	}
	relais_config_liberer(&cfg);
	return code;
}
