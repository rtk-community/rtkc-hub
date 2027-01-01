/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Rapport de l'administrateur. Aucun texte de requête ou de configuration n'est recopié.
 */
#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "conservation_db.h"
#include "garde.h"
#include "host.h"
#include "journal.h"
#include "json.h"
#include "outils_routes.h"
#include "rapport_technique.h"
#include "versions_etiquette.h"
#include "versions_hub.h"
#include "mh_common.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))
#define MOT(a,s) rt_connu(a, N(a), s, (s) ? strlen(s) : 0)
#define J json_object_get
#define NB(f,x) rt_nombre(f,x,0,1e15,0)
#define MO(f,x) rt_nombre(f,x,0,1e9,1)

typedef struct {
	mh_db *db;
	time_t maintenant;
	struct timespec depart;
	rt_niveau signes[RT_DIX];
	bool incomplet[RT_DIX];
	int64_t conservation;
	double duree, age;
	int nb;
	bool machine_ok;
	char version[MH_VH_ETIQUETTE_MAX]; /* « 1.0.0 », ou « 1.0.0-rc.1 » d'après l'étiquette installée */
	FILE *f;
} bilan;

static atomic_flag en_cours = ATOMIC_FLAG_INIT;

static void noter(bilan *b, enum rt_signe i, rt_niveau niveau)
{
	if (niveau > b->signes[i])
		b->signes[i] = niveau;
}

/* Deux limites indépendantes. Le délai SQL descend avec le solde de l'enveloppe totale. */
static bool preparer(bilan *b)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	long ms = 20000L - (t.tv_sec - b->depart.tv_sec) * 1000L - (t.tv_nsec - b->depart.tv_nsec) / 1000000L;
	if (ms <= 0 || mh_db_begin(b->db))
		return false;
	char delai[24];
	snprintf(delai, sizeof delai, "%ldms", ms < 3000L ? ms : 3000L);
	const char *vals[] = {delai};
	PGresult *r = mh_q(b->db, "SET TRANSACTION READ ONLY", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok) {
		r = mh_q(b->db, "SELECT set_config('statement_timeout',$1,true)", 1, vals, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok)
		mh_db_rollback(b->db);
	return ok;
}

static PGresult *terminer(bilan *b, PGresult *r)
{
	mh_db_rollback(b->db);
	if (mh_db_ok(r))
		return r;
	PQclear(r);
	return nullptr;
}

#define LIRE(b, sql) (preparer(b) ? terminer(b, mh_q((b)->db, sql, 0, nullptr, nullptr)) : nullptr)

static bool lignes(FILE *f, PGresult *r)
{
	if (r && PQntuples(r))
		return true;
	fputs(r ? "inconnu\n" : "illisible\n", f);
	return false;
}

static double nombre(PGresult *r, int i, int j)
{
	if (PQgetisnull(r,i,j))
		return NAN;
	double x = strtod(PQgetvalue(r,i,j), nullptr);
	return isfinite(x) && fabs(x) <= 1e15 ? x : NAN;
}

static double mesure(const json_t *x, double max)
{
	double v = json_number_value(x);
	return json_is_number(x) && v >= 0 && v <= max ? v : NAN;
}

static json_t *document(PGresult *r, int i, int j)
{
	return PQgetisnull(r,i,j) ? nullptr :
		mh_json_parse_serde(PQgetvalue(r,i,j),(size_t)PQgetlength(r,i,j));
}

static const char *const services[] = {
	"caster","backoffice","db","qc","ppp","ssr","transform","vbsd","ginan","ginan-mongo",
	"frontal","certbot","host","backup","open-meteo","open-meteo-sync","open-meteo-nettoyage"
};
typedef struct {
	const char *nom;
	size_t autre, n, vu;
	rt_point ram[168];
	double limite, pic;
	int cumul;
	unsigned semaine, jour, voulues;
	char debut[64];
} programme;

static void conteneurs(programme *v, size_t cap, json_t *liste, double t, size_t rang, double age)
{
	bool pris[N(services)] = {0};
	size_t autre = 0;
	for (size_t i=0; i<json_array_size(liste); ++i) {
		json_t *o = json_array_get(liste,i);
		json_t *s = J(o,"s");
		const char *mot = rt_connu(services,N(services),json_string_value(s),json_string_length(s));
		size_t k=0;
		while (k < N(services) && mot != services[k])
			++k;
		if (k == N(services) || pris[k]) {
			k = N(services) + autre++;
			if (k >= cap)
				continue;
			v[k].autre = autre;
		} else {
			pris[k] = true;
			v[k].nom = mot;
		}
		programme *p = &v[k];
		const char *debut = json_string_value(J(o,"d"));
		double compteur = mesure(J(o,"r"), 1000000);
		int cumul = isfinite(compteur) ? (int)compteur : -1;
		bool date = debut && *debut && strlen(debut) < sizeof p->debut;
		bool change = date && *p->debut && strcmp(p->debut,debut);
		rt_reprises rep = rt_reprise(p->cumul,cumul,change,0);
		if (p->vu && age >= 0 && age <= 604800) {
			p->semaine += rep.automatiques;
			p->voulues += rep.autres;
			if (age <= 86400)
				p->jour += rep.automatiques;
		}
		if (change || rep.automatiques || p->vu+1 != rang || !date || !*p->debut) {
			p->n=0;
			p->pic=0;
		}
		p->vu=rang;
		p->cumul=cumul;
		if (date)
			memcpy(p->debut,debut,strlen(debut)+1);
		else
			p->debut[0]=0;
		p->limite=mesure(J(o,"l"),1e15)/1048576;
		double y=mesure(J(o,"m"),1e15)/1048576;
		if (isfinite(y) && p->n < N(p->ram)) {
			p->ram[p->n++]=(rt_point){t,y};
			p->pic=fmax(y,p->pic);
		}
	}
}

static void identite(FILE *f, const programme *p)
{
	if (p->nom)
		fputs(p->nom,f);
	else
		fprintf(f,"autre service %zu",p->autre);
}

static void memoire(bilan *b, programme *v, size_t cap)
{
	FILE *f=b->f;
	rt_section(f, RT_MEM);
	rt_texte(f,"programme / début Mo / fin Mo / maximum Mo / limite Mo / période observée\n");
	bool vu=false;
	for (size_t i=0;i<cap;++i) {
		programme *p=&v[i];
		if (!p->vu || p->vu != (size_t)b->nb)
			continue;
		vu=true;
		identite(f,p);
		if (!p->n) {
			rt_texte(f," : inconnu\n");
			continue;
		}
		rt_tendance tr=rt_pente(p->ram,p->n,50,p->limite);
		rt_texte(f," / "); NB(f,p->ram[0].y);
		rt_texte(f," / "); NB(f,p->ram[p->n-1].y);
		rt_texte(f," / "); NB(f,p->pic);
		rt_texte(f," / "); NB(f,p->limite > 0 ? p->limite : NAN);
		rt_texte(f," / "); rt_duree(f,tr.jours*86400);
		rt_texte(f,"\n");
		if (!p->nom || !strcmp(p->nom,"db") || !strcmp(p->nom,"ginan-mongo") || !strncmp(p->nom,"open-meteo",10)) {
			rt_texte(f,"  non jugé (cache compris ou service non reconnu)\n");
			continue;
		}
		if (b->machine_ok && p->ram[p->n-1].t >= (double)b->maintenant-600)
			noter(b,RT_RAM,tr.niveau);
		if (tr.niveau >= RT_VEILLE) {
			rt_texte(f,"  hausse Mo / Mo par jour / jours avant la limite : ");
			MO(f,tr.hausse); rt_texte(f," / "); MO(f,tr.pente); rt_texte(f," / "); MO(f,tr.reste); rt_texte(f,"\n");
		}
	}
	if (!vu)
		fputs(b->nb<0 ? "illisible\n":"inconnu\n",f);
}

static void plateforme(FILE *f, json_t *o)
{
	static const char *const modeles[]={"Raspberry Pi 3","Raspberry Pi 4","Raspberry Pi 5","Orange Pi Zero 3","PC"};
	static const char *const systemes[]={"Raspberry Pi OS","Debian","Ubuntu"};
	static const char *const architectures[]={"x86_64","aarch64","armv7l"};
	const char *modele=json_string_value(J(o,"model")), *os=json_string_value(J(o,"os"));
	const char *arch=json_string_value(J(o,"arch"));
	const char *connu=MOT(architectures,arch);
	rt_texte(f,"modèle : ");
	const char *materiel=modele ? "autre":"inconnu";
	for (size_t i=0;modele && i<N(modeles);++i)
		if (!strncmp(modele,modeles[i],strlen(modeles[i])))
			materiel=modeles[i];
	fputs(materiel,f);
	rt_texte(f," / architecture : ");
	fputs(connu ? connu : arch ? "autre":"inconnu",f);
	rt_texte(f,"\nsystème : ");
	bool trouve=false;
	for (size_t i=0;os && i<N(systemes);++i) {
		if (strncmp(os,systemes[i],strlen(systemes[i])))
			continue;
		fputs(systemes[i],f);
		const char *z=os+strlen(systemes[i]);
		z+=strcspn(z,"0123456789");
		size_t len=strspn(z,"0123456789");
		if (len && len<=3)
			fprintf(f," %lu",strtoul(z,nullptr,10));
		trouve=true;
		break;
	}
	if (!trouve)
		fputs(os ? "autre":"inconnu",f);
	rt_texte(f," / noyau : "); rt_version(f,json_string_value(J(o,"kernel")));
	rt_texte(f," / Docker : "); rt_version(f,json_string_value(J(o,"docker")));
	rt_texte(f,"\nprocesseurs : "); NB(f,mesure(J(o,"cpus"),65536));
	rt_texte(f," / mémoire Mo : "); NB(f,mesure(J(o,"mem_total_bytes"),1e15)/1048576);
	rt_texte(f,"\n");
}

typedef struct {
	programme prog[48];
	rt_point disques[168];
	size_t nd;
	unsigned boots, bridage, mesures_bridage, heures, desaccord, mauvais, verifier, smart;
	int copie;
	double reste;
} historique;

static void machine(bilan *b, historique *h)
{
	FILE *f=b->f;
	rt_section(f, RT_MACHINE);
	PGresult *r=LIRE(b,"SELECT (SELECT inventory FROM host_state LIMIT 1),"
		"(SELECT data->'storage'->'disks' FROM host_metrics ORDER BY at DESC LIMIT 1),"
		"extract(epoch FROM now()-(SELECT at FROM host_metrics ORDER BY at DESC LIMIT 1)),"
		"(SELECT updates->'hub_releases' FROM host_state LIMIT 1)");
	if (!r)
		b->incomplet[RT_TACHE] = b->incomplet[RT_DISK] = true;
	h->copie=MH_HORS_MACHINE_INCONNU;
	b->age=NAN;
	h->reste=NAN;
	if (lignes(f,r)) {
		json_t *o=document(r,0,0), *d=document(r,0,1);
		plateforme(f,o);
		mh_buf buf;
		mh_buf_init(&buf,0);
		h->copie=mh_host_hors_machine(o,(int64_t)b->maintenant*1000000000,&buf);
		mh_buf_free(&buf);
		json_decref(o);
		for (size_t i=0;i<json_array_size(d);i++) {
			const char *etat=json_string_value(J(json_array_get(d,i),"smart"));
			if (etat && (!strcmp(etat,"passed") || !strcmp(etat,"failed") || !strcmp(etat,"warning"))) {
				h->smart++;
				h->mauvais+=!strcmp(etat,"failed");
				h->verifier+=!strcmp(etat,"warning");
			}
		}
		json_decref(d);
		b->age=nombre(r,0,2);
		b->machine_ok=b->age>=0 && b->age<600;
		if (b->machine_ok) {
			json_t *v=document(r,0,3);
			snprintf(b->version,sizeof b->version,"%s",mh_vh_installee(v,MH_VERSION,b->maintenant));
			json_decref(v);
		}
		rt_texte(f,"dernier relevé, il y a : "); rt_duree(f,b->age); rt_texte(f,"\n");
	}
	PQclear(r);
	r=LIRE(b,"SELECT extract(epoch FROM m.at),cpu_pct,mem_used_pct,swap_used_pct,temp_c,disk_used_pct,throttled,"
		"data->'uptime_s',data->'clock'->'synchronized',"
		"(SELECT jsonb_agg(jsonb_build_object('s',c->'service','m',c->'mem_bytes','l',c->'mem_limit_bytes',"
		"'r',c->'restarts','d',c->'started_at')) FROM jsonb_array_elements(CASE WHEN "
		"jsonb_typeof(m.data->'containers')='array' THEN m.data->'containers' ELSE '[]'::jsonb END) c) "
		"FROM generate_series(0,167) k CROSS JOIN LATERAL (SELECT * FROM host_metrics "
		"WHERE at<=now()-k*interval '2 hours' AND at>now()-(k+1)*interval '2 hours' "
		"ORDER BY at DESC LIMIT 1) m ORDER BY 1");
	if (!r) {
		b->incomplet[RT_HOTE] = b->incomplet[RT_NTP] = b->incomplet[RT_DISK] = true;
		b->incomplet[RT_REDEM] = b->incomplet[RT_RAM] = true;
	}
	b->nb=r ? PQntuples(r):-1;
	if (lignes(f,r)) {
		static const char *const noms[]={"processeur %","mémoire %","échange %","température °C","disque %"};
		rt_texte(f,"mesure / minimum / moyenne / maximum\n");
		for (int j=1;j<=5;++j) {
			double min=INFINITY,max=-INFINITY,somme=0,n=0;
			for (int i=0;i<b->nb;i++) {
				double v=nombre(r,i,j);
				if (!(v>=(j==4 ? -60:0) && v<=(j==4 ? 160:100)))
					continue;
				min=fmin(min,v); max=fmax(max,v); somme+=v; n++;
				if (j==5)
					h->disques[h->nd++]=(rt_point){nombre(r,i,0),v};
				if (b->machine_ok && i==b->nb-1 && (j==2 || j==4))
					noter(b,RT_HOTE,j==2 ? rt_seuil(v,80,92):rt_seuil(fmax(0,v),70,80));
			}
			fprintf(f,"%s / ",noms[j-1]);
			rt_nombre(f,min,-60,160,1); rt_texte(f," / ");
			rt_nombre(f,n != 0.0 ? somme/n:NAN,-60,160,1); rt_texte(f," / ");
			rt_nombre(f,max,-60,160,1); rt_texte(f,"\n");
		}
		double precedent=NAN;
		b->duree=nombre(r,b->nb-1,0)-nombre(r,0,0);
		for (int i=0;i<b->nb;i++) {
			double t=nombre(r,i,0), age=(double)b->maintenant-t;
			if (!PQgetisnull(r,i,6)) {
				h->mesures_bridage++;
				if (*PQgetvalue(r,i,6)=='t') {
					h->bridage++;
					if (b->machine_ok && i==b->nb-1)
						noter(b,RT_HOTE,RT_GRAVE);
				}
			}
			json_t *u=document(r,i,7), *ntp=document(r,i,8), *c=document(r,i,9);
			double boot=t-mesure(u,3155760000.0);
			if (age<=604800)
				h->boots+=rt_reprise(0,0,false,boot-precedent).machine;
			precedent=boot;
			if (json_is_boolean(ntp)) {
				h->heures++;
				h->desaccord+=json_is_false(ntp);
				if (b->machine_ok && i==b->nb-1)
					noter(b,RT_NTP,json_is_false(ntp)||10*h->desaccord>h->heures ? RT_VEILLE:RT_RAS);
			}
			conteneurs(h->prog,N(h->prog),c,t,(size_t)i+1,age);
			json_decref(u); json_decref(ntp); json_decref(c);
		}
		rt_texte(f,"relevés avec bridage : "); NB(f,h->mesures_bridage ? (double)h->bridage:NAN);
		rt_texte(f,"\n");
		if (b->machine_ok) {
			if (h->nd && !PQgetisnull(r,b->nb-1,5))
				noter(b,RT_DISK,rt_disque(h->disques,h->nd,&h->reste));
			if (h->mauvais || h->verifier)
				noter(b,RT_DISK,h->mauvais ? RT_GRAVE:RT_VEILLE);
		}
	}
	PQclear(r);
	memoire(b,h->prog,N(h->prog));
}

static void relances(bilan *b, historique *h)
{
	FILE *f=b->f;
	rt_section(f,RT_BOOT);
	if (b->nb<=0) {
		fputs(b->nb<0 ? "illisible\n":"inconnu\n",f);
		return;
	}
	fprintf(f,"machine, 7 jours : au moins %u\n",h->boots);
	unsigned voulues=0, total=0;
	for (size_t i=0;i<N(h->prog);++i) {
		programme *p=&h->prog[i];
		voulues+=p->voulues;
		total+=p->semaine;
		if (p->semaine) {
			identite(f,p);
			fprintf(f," : au moins %u relances automatiques en 7 jours, %u en 24 h\n",p->semaine,p->jour);
		}
		if (b->machine_ok && p->vu && p->cumul>=0)
			noter(b,RT_REDEM,rt_redemarrages(b->duree/3600,h->boots,p->semaine,p->jour));
	}
	fprintf(f,"automatiques : au moins %u / manuelles ou mises à jour : au moins %u\n",total,voulues);
}

#define MED "percentile_cont(0.5) WITHIN GROUP (ORDER BY ms)"
#define RETARDS "SELECT " MED " FILTER(WHERE k<8),count(ms) FILTER(WHERE k<8)," MED \
	" FILTER(WHERE k>=8),count(ms) FILTER(WHERE k>=8) FROM instants"

static void retard(bilan *b, PGresult *r, bool base)
{
	FILE *f=b->f;
	if (!r)
		b->incomplet[RT_MS] = true;
	if (lignes(f,r)) {
		double a=nombre(r,0,0), z=nombre(r,0,2);
		size_t nr=(size_t)mh_db_i64(r,0,1), na=(size_t)mh_db_i64(r,0,3);
		NB(f,a); rt_texte(f," / "); NB(f,z);
		fprintf(f," (%zu et %zu tranches)\n",nr,na);
		noter(b,RT_MS,rt_retard(a,nr,z,na,base));
	}
	PQclear(r);
}

static void retards(bilan *b)
{
	FILE *f=b->f;
	rt_section(f, RT_RETARD);
	rt_texte(f,"médianes en ms, 24 h et 6 jours précédents\ncorrections des bases : ");
	/* Le dernier point de chaque heure survit à la réduction de détail. Une même population
	 * dans les deux fenêtres évite un effet de composition. */
	PGresult *r=LIRE(b,"WITH temps AS (SELECT k,date_trunc('hour',now(),'UTC')-k*interval '3h' t "
		"FROM generate_series(0,55) k), e AS MATERIALIZED (SELECT k,b.mountpoint,q.ms "
		"FROM bases b CROSS JOIN temps CROSS JOIN LATERAL (SELECT latency_ms_avg ms FROM stream_qc "
		"WHERE mountpoint=b.mountpoint AND at>=t-interval '2 minutes' AND at<t ORDER BY at DESC LIMIT 1) q "
		"WHERE b.state<>'archived' AND q.ms BETWEEN 0 AND 86400000), "
		"communes AS (SELECT mountpoint FROM e GROUP BY mountpoint HAVING min(k)<8 AND max(k)>=8), "
		"instants AS (SELECT k," MED " ms FROM e JOIN communes USING(mountpoint) GROUP BY k) "
		RETARDS);
	retard(b,r,true);
	rt_texte(f,"connexion des essais : ");
	r=LIRE(b,"WITH e AS (SELECT floor(extract(epoch FROM now()-r.at)/10800) k,connect_ms ms "
		"FROM service_probe_results r JOIN service_probes p ON p.id=r.probe_id WHERE p.enabled "
		"AND r.at>now()-interval '7 days' AND r.at<=now() AND connect_ms BETWEEN 0 AND 86400000), "
		"instants AS (SELECT k," MED " ms FROM e GROUP BY k) " RETARDS);
	retard(b,r,false);
}

static void connexions(bilan *b)
{
	FILE *f=b->f;
	rt_section(f,RT_RECO);
	PGresult *r=LIRE(b,"WITH e AS (SELECT started_at,mountpoint,caster_id FROM sessions "
		"WHERE kind='source' AND started_at>=now()-interval '7 days' AND started_at<=now()), "
		"j AS (SELECT (started_at AT TIME ZONE 'UTC')::date jour,mountpoint,"
		"count(DISTINCT (caster_id,started_at)) n FROM e GROUP BY 1,2), "
		"dernier AS (SELECT count(DISTINCT (caster_id,started_at)) n FROM e "
		"WHERE started_at>=now()-interval '24 hours' GROUP BY mountpoint) "
		"SELECT extract(epoch FROM jour),sum(n),count(*) FILTER(WHERE n>=10),"
		"(SELECT max(n) FROM dernier) FROM j GROUP BY jour ORDER BY jour DESC");
	if (r && !PQntuples(r)) {
		rt_texte(f,"aucune\n");
		noter(b,RT_CONN,b->duree >= 86400 ? RT_RAS : RT_COURT);
	} else if (lignes(f,r)) {
		rt_texte(f,"jour UTC / connexions de bases / bases à 10 ou plus\n");
		for (int i=0;i<PQntuples(r);++i) {
			rt_date(f,(time_t)nombre(r,i,0),true);
			rt_texte(f," / "); NB(f,nombre(r,i,1)); rt_texte(f," / "); NB(f,nombre(r,i,2)); rt_texte(f,"\n");
		}
		double max=nombre(r,0,3);
		noter(b,RT_CONN,max>=10 ? RT_VEILLE : b->duree>=86400 ? RT_RAS:RT_COURT);
	}
	PQclear(r);
}

static void essais(bilan *b)
{
	FILE *f=b->f;
	rt_section(f,RT_ESSAI);
	PGresult *r=LIRE(b,"WITH t AS (SELECT p.id,count(r.id) n,count(r.id) FILTER(WHERE NOT r.ok) mauvais,"
		"count(r.id) FILTER(WHERE r.at>=now()-interval '24 hours') jour,"
		"count(r.id) FILTER(WHERE r.at>=now()-interval '24 hours' AND NOT r.ok) rate "
		"FROM service_probes p LEFT JOIN service_probe_results r ON r.probe_id=p.id "
		"AND r.at>=now()-interval '7 days' AND r.at<=now() WHERE p.enabled GROUP BY p.id) "
		"SELECT n,mauvais,sum(jour) OVER(),sum(rate) OVER(),count(*) OVER() FROM t ORDER BY id LIMIT 128");
	if (r && !PQntuples(r))
		rt_texte(f,"aucun essai actif\n");
	else if (lignes(f,r)) {
		rt_texte(f,"numéro / résultats sur 7 jours / non réussis\n");
		for (int i=0;i<PQntuples(r);++i)
			fprintf(f,"%d / %" PRId64 " / %" PRId64 "\n",i+1,mh_db_i64(r,i,0),mh_db_i64(r,i,1));
		if (mh_db_i64(r,0,4)>128)
			rt_texte(f,"détail limité aux 128 premiers essais\n");
		rt_texte(f,"24 h, non réussis / résultats : ");
		NB(f,nombre(r,0,3)); rt_texte(f," / "); NB(f,nombre(r,0,2)); rt_texte(f,"\n");
		noter(b,RT_PROBE,rt_essais(nombre(r,0,3),nombre(r,0,2)));
	}
	PQclear(r);
}

#define FILE_SQL(table) "SELECT count(*) FILTER(WHERE state='queued'),count(*) FILTER(WHERE state='running')," \
	"count(*) FILTER(WHERE state='failed' AND finished_at>=now()-interval '7 days')," \
	"extract(epoch FROM now()-min(created_at) FILTER(WHERE state='queued')) FROM " table \
	" WHERE state IN ('queued','running') OR finished_at>=now()-interval '7 days'"

static void file_jobs(bilan *b,PGresult *r)
{
	FILE *f=b->f;
	if (!r)
		b->incomplet[RT_FILE] = true;
	if (lignes(f,r)) {
		fprintf(f,"%" PRId64 " en attente / %" PRId64 " en cours / %" PRId64 " en échec sur 7 jours",
			mh_db_i64(r,0,0),mh_db_i64(r,0,1),mh_db_i64(r,0,2));
		double age=mh_db_i64(r,0,0) ? nombre(r,0,3):0;
		if (mh_db_i64(r,0,0)) {
			rt_texte(f," / attente : ");
			rt_duree(f,age);
		}
		rt_texte(f,"\n");
		noter(b,RT_FILE,rt_seuil(age,3600,21600));
	}
	PQclear(r);
}

static void taches(bilan *b)
{
	FILE *f=b->f;
	rt_section(f, RT_FILES);
	rt_texte(f,"RINEX : "); file_jobs(b,LIRE(b,FILE_SQL("rinex_jobs")));
	rt_texte(f,"PPK : "); file_jobs(b,LIRE(b,FILE_SQL("ppk_jobs")));
	uint64_t pertes=mh_journal_perdus();
	fprintf(f,"messages perdus par le back-office depuis son démarrage : %" PRIu64 "\n",pertes);
	if (pertes)
		noter(b,RT_FILE,RT_VEILLE);
	noter(b,RT_TACHE,rt_seuil(b->age,600,86400));
	rt_texte(f,"contrôle qualité, dernier résultat il y a : ");
	PGresult *r=LIRE(b,"SELECT EXISTS(SELECT 1 FROM bases WHERE state NOT IN ('archived','quarantine') "
		"AND (qc_enabled OR origin='local')) AND EXISTS(SELECT 1 FROM bases WHERE (qc_enabled OR origin='local') "
		"AND last_seen_at>now()-interval '2 minutes'),extract(epoch FROM now()-(SELECT at FROM stream_qc "
		"ORDER BY at DESC LIMIT 1)),EXISTS(SELECT 1 FROM alerts WHERE key='hub:qc_stalled' AND resolved_at IS NULL)");
	if (!r)
		b->incomplet[RT_TACHE] = true;
	if (lignes(f,r)) {
		double age=nombre(r,0,1);
		rt_duree(f,age); rt_texte(f,"\n");
		if (*PQgetvalue(r,0,0)=='t' && (age>300 || (!isfinite(age) && *PQgetvalue(r,0,2)=='t')))
			noter(b,RT_TACHE,RT_VEILLE);
	}
	PQclear(r);
	mh_conservation c={0};
	int32_t reglage=0;
	bool illisible=false;
	char err[256];
	rt_texte(f,"effacement des anciennes mesures : ");
	if (!preparer(b)) {
		b->incomplet[RT_TACHE] = true;
		rt_texte(f,"illisible\n");
		return;
	}
	int rc=mh_db_conservation(b->db,b->conservation,&c,&reglage,&illisible,err,sizeof err);
	mh_db_rollback(b->db);
	if (rc || illisible) {
		b->incomplet[RT_TACHE] = true;
		rt_texte(f,"illisible\n");
	} else if (c.series<=0)
		rt_texte(f,"non jugé\n");
	else {
		r=LIRE(b,"SELECT extract(epoch FROM now()-at) FROM host_metrics ORDER BY at LIMIT 1");
		if (!r)
			b->incomplet[RT_TACHE] = true;
		if (lignes(f,r)) {
			bool retard_purge=nombre(r,0,0)>=((double)c.series+2)*86400;
			fputs(retard_purge ? "en retard\n":"à jour\n",f);
			if (retard_purge)
				noter(b,RT_TACHE,RT_VEILLE);
		}
		PQclear(r);
	}
}

static void stockage(bilan *b,historique *h)
{
	FILE *f=b->f;
	rt_section(f,RT_DISQUE);
	rt_texte(f,"jours avant 95 % à ce rythme : "); MO(f,h->reste);
	rt_texte(f,"\nSMART, à vérifier / en défaut : ");
	if (h->smart)
		fprintf(f,"%u / %u\n",h->verifier,h->mauvais);
	else
		rt_texte(f,"inconnu\n");
	rt_texte(f,"copie hors machine : ");
	fputs(h->copie==MH_HORS_MACHINE_OK ? "à jour\n" : h->copie==MH_HORS_MACHINE_ALERTE ?
		"absente ou trop ancienne\n":"inconnu\n",f);
	if (h->copie==MH_HORS_MACHINE_ALERTE)
		noter(b,RT_TACHE,RT_VEILLE);
	rt_texte(f,"taille de la base en Mo, évolution non suivie : ");
	PGresult *r=LIRE(b,"SELECT pg_database_size(current_database())/1048576.0");
	if (lignes(f,r)) {
		MO(f,nombre(r,0,0)); rt_texte(f,"\n");
	}
	PQclear(r);
	static const char *const tables[]={"host_metrics","stream_qc","sessions","alerts","alert_deliveries",
		"service_probe_results","error_reports","rinex_jobs","ppk_jobs","bases","moderation_log",
		"settings","users","transform_rules","service_probes"};
	r=LIRE(b,"SELECT relname,pg_total_relation_size(oid)/1048576.0 FROM pg_class WHERE relnamespace="
		"'public'::regnamespace AND relname IN ('host_metrics','stream_qc','sessions','alerts','alert_deliveries',"
		"'service_probe_results','error_reports','rinex_jobs','ppk_jobs','bases','moderation_log',"
		"'settings','users','transform_rules','service_probes') ORDER BY 2 DESC,1");
	if (lignes(f,r))
		for (int i=0;i<PQntuples(r);++i) {
			const char *nom=rt_connu(tables,N(tables),PQgetvalue(r,i,0),(size_t)PQgetlength(r,i,0));
			fprintf(f,"%s : ",nom ? nom:"autre"); MO(f,nombre(r,i,1)); rt_texte(f," Mo\n");
		}
	PQclear(r);
	rt_section(f,RT_HEURE);
	rt_texte(f,"relevés non synchronisés / connus : ");
	if (h->heures)
		fprintf(f,"%u / %u\n",h->desaccord,h->heures);
	else
		fputs(b->nb<0 ? "illisible\n":"inconnu\n",f);
}

static void erreurs(bilan *b)
{
	static const char *const alertes[]={"caster:down","caster:fichier_refuse","caster:taille_fichiers","caster:lot_incomplet","host:agent","host:temp","host:disk","host:mem",
		"host:throttled","host:backup:offsite","host:storage:fill","host:storage:smart","host:storage:placement",
		"host:container:","hub:poller","hub:archives","hub:qc_stalled","hub:transform_stalled","frontal:down","base:silent:","base:state:",
		"transform:","ssr:","ginan:silent","frontal:cert:","qc:","service:probe:","ppp:","near:","vbs:","meteo:"};
	static const char *const modules[]={"backoffice","poller","near","db","frontal","host","qc","auth",
		"accounts","caster","ppp","ppk","rinex","ssr","ginan","transform","vbs","meteo","bases","journal","server"};
	FILE *f=b->f;
	rt_section(f,RT_ERREUR);
	static const char *const libelles[] = {
		"Diffusion interrompue",
		"Fichier refusé par le caster",
		"Occupation des fichiers du caster à 80 % ou plus",
		"Synchronisation des fichiers du caster en échec",
		"Relevés du serveur",
		"Température",
		"Occupation du disque",
		"Mémoire du serveur",
		"Processeur bridé",
		"Sauvegarde hors machine",
		"Occupation du stockage",
		"Santé du stockage",
		"Emplacement des données",
		"État des programmes",
		"Tâches de fond arrêtées",
		"Archives fermées en écriture",
		"Contrôle qualité interrompu",
		"Transformation interrompue",
		"Frontal indisponible",
		"Base silencieuse",
		"État des bases",
		"Transformation",
		"Corrections SSR",
		"Calcul GNSS silencieux",
		"Certificat du frontal",
		"Contrôle qualité",
		"Essai de service",
		"Calcul PPP",
		"Base la plus proche",
		"Base virtuelle",
		"Météo"
	};
	static_assert(N(alertes)==N(libelles));
	PGresult *r=LIRE(b,"SELECT left(key,64),count(*) FILTER(WHERE opened_at>=now()-interval '7 days'),"
		"count(*) FILTER(WHERE resolved_at IS NULL) FROM alerts "
		"WHERE opened_at>=now()-interval '7 days' OR resolved_at IS NULL GROUP BY 1");
	uint64_t compte[2][N(alertes)+1]={0}, journal[N(modules)+1][3]={{0}};
	for (int i=0;r && i<PQntuples(r);++i) {
		const char *s=PQgetvalue(r,i,0);
		size_t k=0;
		while (k<N(alertes) && strncmp(s,alertes[k],strlen(alertes[k])))
			k++;
		for (int j=0;j<2;j++)
			compte[j][k]+=(uint64_t)mh_db_i64(r,i,1+j);
	}
	for (size_t j=0;j<2;j++) {
		fputs(j ? "alertes encore ouvertes\n":"alertes ouvertes sur 7 jours\n",f);
		bool rien=true;
		for (size_t i=0;i<N(compte[j]);++i) {
			if (!compte[j][i])
				continue;
			fprintf(f,"%s / %" PRIu64 "\n",i<N(libelles) ? libelles[i]:"autre",compte[j][i]);
			rien=false;
		}
		if (rien)
			fputs(r ? "aucune\n":"illisible\n",f);
	}
	PQclear(r);
	rt_texte(f,"notifications réussies / en échec : ");
	r=LIRE(b,"SELECT count(*) FILTER(WHERE ok),count(*) FILTER(WHERE NOT ok) FROM alert_deliveries "
		"WHERE at>=now()-interval '7 days'");
	if (lignes(f,r))
		fprintf(f,"%" PRId64 " / %" PRId64 "\n",mh_db_i64(r,0,0),mh_db_i64(r,0,1));
	PQclear(r);
	rt_texte(f,"journal du hub, 7 jours / avertissements / erreurs / autre\n");
	r=LIRE(b,"SELECT left(code,64),level,sum(count) FROM error_reports WHERE origin='hub' "
		"AND last_at>=now()-interval '7 days' GROUP BY 1,2");
	if (!r)
		rt_texte(f,"illisible\n");
	else {
		for (int i=0;i<PQntuples(r);++i) {
			const char *s=PQgetvalue(r,i,0),*niv=PQgetvalue(r,i,1);
			if (!strncmp(s,"rtkc_hub::",10))
				s+=10;
			if (!strncmp(s,"api::",5))
				s+=5;
			size_t k=0;
			while (k<N(modules) && strcmp(s,modules[k]))
				++k;
			journal[k][!strcmp(niv,"warning") ? 0:!strcmp(niv,"error") ? 1:2]+=(uint64_t)mh_db_i64(r,i,2);
		}
		if (!PQntuples(r))
			rt_texte(f,"aucune\n");
		for (size_t i=0;i<N(journal);++i)
			if (journal[i][0] || journal[i][1] || journal[i][2])
				fprintf(f,"%s / %" PRIu64 " / %" PRIu64 " / %" PRIu64 "\n",
					i<N(modules) ? modules[i]:"autre",journal[i][0],journal[i][1],journal[i][2]);
	}
	PQclear(r);
}

static bool construire(bilan *b,char **texte,size_t *taille)
{
	char *corps=nullptr;
	size_t n=0;
	historique *h=calloc(1,sizeof *h);
	if (!h)
		return false;
	FILE *f=open_memstream(&corps,&n);
	if (!f) {
		free(h);
		return false;
	}
	b->f=f;
	machine(b,h);
	retards(b);
	connexions(b);
	relances(b,h);
	essais(b);
	taches(b);
	stockage(b,h);
	free(h);
	erreurs(b);
	rt_section(f,RT_LIMITES);
	rt_texte(f,"Les mesures sont échantillonnées. Les seuils sont des repères, sans diagnostic de cause.\n"
		"Les redémarrages entre deux relevés peuvent manquer. Le cache actif compte dans la mémoire.\n"
		"Ni fichiers ouverts, ni fils, ni durées des requêtes ou de boucle, ni cause des coupures.\n"
		"Seule la file du back-office est comptée. Deux rapports peuvent être rapprochés.\n");
	rt_fin(f);
	bool ok=!ferror(f);
	if (fclose(f) || !ok || n>=RT_MAX || !(f=open_memstream(texte,taille))) {
		free(corps);
		return false;
	}
	rt_debut(f,false,b->version,b->maintenant);
	if (b->nb>0) {
		rt_duree(f,b->duree);
		fprintf(f,", %d relevés sur 168 attendus\n",b->nb);
	} else
		fputs(b->nb ? "illisible\n":"inconnu\n",f);
	rt_texte(f,"Ce fichier ne contient ni nom, ni position, ni adresse, ni mot de passe. Il n'a été envoyé à personne.\n");
	rt_section(f,RT_SIGNES);
	for (int i=0;i<RT_DIX;++i)
		rt_signe_ecrire(f,(enum rt_signe)i,b->incomplet[i] && b->signes[i] == RT_RAS ?
				RT_ABSENT : b->signes[i]);
	ok=fwrite(corps,1,n,f)==n && !ferror(f);
	free(corps);
	return !fclose(f) && ok && *taille<=RT_MAX;
}

void mh_h_c_seul_rapport_technique(mh_ctx *c)
{
	mh_db *db=mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c,db,&u))
		goto fin;
	if (!mh_require(c,&u,MH_ROLE_ADMIN))
		goto done;
	if (u.agent) {
		mh_api_error(c,MH_E_FORBIDDEN,nullptr,nullptr,0);
		goto done;
	}
	if (atomic_flag_test_and_set(&en_cours)) {
		mh_api_error(c,MH_E_CONFLICT,nullptr,nullptr,0);
		goto done;
	}
	bilan b={.db=db,.maintenant=time(nullptr),.conservation=c->app->cfg.retention_days,.version=MH_VERSION};
	clock_gettime(CLOCK_MONOTONIC,&b.depart);
	char *texte=nullptr, nom[128];
	size_t taille=0;
	struct tm tm;
	if (construire(&b,&texte,&taille) && gmtime_r(&b.maintenant,&tm) &&
	    strftime(nom,sizeof nom,"attachment; filename=\"rapport-technique-hub-%Y%m%d-%H%M.txt\"",&tm)) {
		mh_resp_text(c,200,"text/plain; charset=utf-8",texte,taille);
		mh_resp_header(&c->resp,"cache-control","no-store");
		mh_resp_header(&c->resp,"content-disposition",nom);
	} else
		mh_api_error(c,MH_E_INTERNAL,nullptr,nullptr,0);
	free(texte);
	atomic_flag_clear(&en_cours);
done:
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db,db);
}
