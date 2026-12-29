/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Contrat 20. Les requêtes communes aux deux implémentations restent dans sql_rust.h. */
#ifndef MH_LIAISON_SQL_H
#define MH_LIAISON_SQL_H

/* Compter les nouvelles bases, y compris les demandes à plusieurs récepteurs.
 * Pour les anciens accords à un seul récepteur, seul created_base était écrit. */
#define SQL_LIAISON_CREATIONS \
	" FROM pairing_requests p LEFT JOIN LATERAL jsonb_array_elements(p.links) l ON true " \
	" WHERE p.decided_how='auto' AND p.decided_at>now()-interval '1 day' " \
	" AND coalesce((l->>'created')::boolean,p.created_base) "
#define SQL_LIAISON_JOUR "SELECT count(*)" SQL_LIAISON_CREATIONS
#define SQL_LIAISON_JOUR_IP "SELECT coalesce(peer_ip,''), count(*)" SQL_LIAISON_CREATIONS " GROUP BY 1"

#define SQL_LIAISON_OUVERTES \
	"SELECT coalesce(peer_ip,''), count(*) FROM pairing_requests " \
	"WHERE state='opened' AND reveal_before>clock_timestamp() AND expires_at>clock_timestamp() GROUP BY 1"

#define SQL_LIAISON_FIN_OUVERTURE \
	"UPDATE pairing_requests SET state='expired', updated_at=now() " \
	"WHERE state='opened' AND attente_longue AND reveal_before<=clock_timestamp() "

#define SQL_LIAISON_REMPLACER \
	"UPDATE pairing_requests SET state='cancelled', decided_by='station', updated_at=now() " \
	"WHERE station_pub=$2 AND state='pending' AND id<>$1 RETURNING id "

#define SQL_LIAISON_FILE \
	"SELECT coalesce(peer_ip,''), count(*) FROM pairing_requests " \
	"WHERE state='pending' AND expires_at>clock_timestamp() GROUP BY 1"

/* Station déjà reliée à ce hub et dont l'accès n'a pas été retiré ; ses demandes ouvertes, pas encore révélées. */
#define SQL_LIAISON_CONNUE \
	"SELECT EXISTS (SELECT FROM station_cles WHERE station_pub=$1 AND revoked_at IS NULL), " \
	"(SELECT count(*) FROM pairing_requests WHERE station_pub=$1 AND state='opened' " \
	"AND reveal_before>clock_timestamp() AND expires_at>clock_timestamp())"

#define SQL_LIAISON_PROLONGER \
	"WITH demande AS (SELECT id, updated_at<=now()-interval '10 minutes' AS revoir " \
	" FROM pairing_requests WHERE id=$1 AND attente_longue AND state='pending' AND expires_at>clock_timestamp() " \
	" FOR UPDATE) " \
	"UPDATE pairing_requests p SET expires_at=now()+interval '7 days', " \
	" updated_at=CASE WHEN d.revoir THEN now() ELSE p.updated_at END FROM demande d " \
	" WHERE p.id=d.id RETURNING d.revoir "

#define SQL_LIAISON_HEURE \
	"UPDATE pairing_requests SET expires_at=now()+interval '1 hour',created_base=$2::boolean, " \
	" decided_by=CASE WHEN decided_how='auto' AND NOT $2::boolean THEN 'reconnexion' ELSE decided_by END, " \
	" decided_how=CASE WHEN decided_how='auto' AND NOT $2::boolean THEN NULL ELSE decided_how END " \
	"WHERE id=$1 AND state='accepted' "

/* Les anciennes remises à un seul récepteur précèdent le tableau links. */
#define SQL_LIAISON_BASES \
	"jsonb_array_elements(coalesce(p.links,jsonb_build_array(jsonb_build_object(" \
	"'mountpoint',p.mountpoint,'token_id',p.token_id))))"

/* Seule la clé de la demande annulée est retirée : une autre Station a pu reprendre la base. */
#define SQL_LIAISON_RETIRER_CLES \
	"UPDATE station_cles c SET revoked_at=now() FROM pairing_requests p CROSS JOIN LATERAL " SQL_LIAISON_BASES " l " \
	"WHERE p.id=$1 AND c.revoked_at IS NULL AND c.station_pub=p.station_pub " \
	" AND c.pipeline=coalesce(l->>'pipeline','') AND c.mountpoint=l->>'mountpoint' "

/* Un retrait d'accès arrête aussi les liaisons acceptées mais pas encore confirmées de la base.
 * À lancer sous le verrou des acceptations. */
#define SQL_LIAISON_ARRETER(CHOIX) \
	"WITH arretees AS (UPDATE pairing_requests p SET state='cancelled',token=NULL, " \
	" links=(SELECT jsonb_agg(l-'token') FROM jsonb_array_elements(p.links) l),updated_at=now() " \
	" WHERE p.state='accepted' AND " CHOIX " RETURNING p.links,p.mountpoint,p.token_id) " \
	"UPDATE station_tokens SET revoked_at=now() WHERE revoked_at IS NULL AND token_id IN (" \
	" SELECT l->>'token_id' FROM arretees p CROSS JOIN LATERAL " SQL_LIAISON_BASES " l) "

#define SQL_LIAISON_ARRETER_BASE \
	SQL_LIAISON_ARRETER("EXISTS (SELECT FROM " SQL_LIAISON_BASES " l WHERE l->>'mountpoint'=$1)")

/* Reprises de la même Station sur les bases de la demande annulée. */
#define SQL_LIAISON_ARRETER_REPRISES \
	SQL_LIAISON_ARRETER("p.id<>$1 AND EXISTS (SELECT FROM pairing_requests d WHERE d.id=$1 " \
			    " AND d.station_pub=p.station_pub AND EXISTS (SELECT FROM " SQL_LIAISON_BASES " l " \
			    " WHERE l->>'mountpoint' IN (SELECT m->>'mountpoint' FROM jsonb_array_elements(" \
			    " coalesce(d.links,jsonb_build_array(jsonb_build_object('mountpoint',d.mountpoint)))) m)))")

/* Les remises conservées avant 0196 peuvent encore documenter la clé.
 * Un jeton renouvelé est suivi jusqu'à son remplaçant valable.
 * Ne jamais transformer cette information en droit de reconnexion. La clé
 * est mémorisée comme déliée seulement si un seul titulaire est attesté. */
#define SQL_LIAISON_MEMOIRE \
	"WITH RECURSIVE suite AS (" \
	" SELECT token_id origine,token_id,rotated_to,revoked_at,expires_at FROM station_tokens WHERE mountpoint=$1" \
	" UNION SELECT s.origine,t.token_id,t.rotated_to,t.revoked_at,t.expires_at FROM suite s" \
	" JOIN station_tokens t ON t.token_id=s.rotated_to AND t.mountpoint=$1)," \
	" valables AS (SELECT DISTINCT origine FROM suite" \
	" WHERE revoked_at IS NULL AND (expires_at IS NULL OR expires_at>now()))," \
	" accords AS (" \
	" SELECT p.station_pub,coalesce(l->>'pipeline',p.pipelines[1],'') pipeline,p.name,p.updated_at" \
	" FROM pairing_requests p CROSS JOIN LATERAL " SQL_LIAISON_BASES " l" \
	" JOIN valables t ON t.origine=l->>'token_id'" \
	" WHERE p.state='done' AND l->>'mountpoint'=$1" \
	" UNION ALL SELECT i.station_pub,''::text,i.station_id,i.created_at FROM station_invitations i" \
	" JOIN valables t ON t.origine=i.token_id" \
	" WHERE i.mountpoint=$1 AND i.state='confirmed' AND i.station_pub IS NOT NULL)" \
	" INSERT INTO station_cles(station_pub,pipeline,mountpoint,station_name,revoked_at,deliee)" \
	" SELECT station_pub,pipeline,$1,name,now(),true FROM accords" \
	" WHERE (SELECT count(DISTINCT station_pub) FROM accords)=1 ORDER BY updated_at DESC LIMIT 1" \
	" ON CONFLICT(station_pub,pipeline) DO UPDATE SET deliee=true" \
	" WHERE station_cles.revoked_at IS NOT NULL AND station_cles.mountpoint=excluded.mountpoint"

/* Base `b` déliée et toujours sans accès. Le journal couvre les anciennes Stations sans clé mémorisée. */
#define SQL_LIAISON_DELIEE \
	"b.source_password IS NULL AND (EXISTS (SELECT FROM station_cles c" \
	" WHERE c.mountpoint=b.mountpoint AND c.deliee) OR EXISTS (SELECT FROM moderation_log m" \
	" WHERE m.action='station_unlinked' AND m.target=b.mountpoint))"

/* La liste et la décision utilisent la même règle. Un récepteur renommé
 * retrouve une base déliée de la même clé par son nom. Une liaison active du
 * récepteur, vers une base ni archivée ni en quarantaine, reste prioritaire.
 * Ensuite vient la base du nom demandé (déliée, archivée ou en quarantaine),
 * même si la ligne du récepteur désigne une autre base arrêtée. */
#define SQL_LIAISON_CLE(CLE, PIPE, NOM) \
	"SELECT x.mountpoint,x.revoked_at,x.deliee,k.source_password IS NULL AS sans_acces,k.state" \
	" FROM station_cles x JOIN bases k USING(mountpoint)" \
	" WHERE x.station_pub=" CLE " AND (x.pipeline=" PIPE " OR (lower(x.mountpoint)=lower(" NOM ")" \
	" AND ((x.deliee AND k.source_password IS NULL) OR k.state IN ('archived','quarantine'))))" \
	" ORDER BY (x.pipeline=" PIPE " AND x.revoked_at IS NULL AND k.state NOT IN ('archived','quarantine')) DESC," \
	" (lower(x.mountpoint)=lower(" NOM ")" \
	" AND ((x.deliee AND k.source_password IS NULL) OR k.state IN ('archived','quarantine'))) DESC," \
	" (x.pipeline=" PIPE ") DESC,x.last_at DESC,x.pipeline LIMIT 1"

/* Une base déliée, archivée ou en quarantaine n'est retenue que pour le même nom, le nom
 * d'avant le suffixe du Hub ou un nom vide. La clé reste reconnue comme retirée : un autre
 * nom crée une base, toujours sur accord humain. */
#define SQL_LIAISON_MEME_NOM(BASE, NOM) \
	"(coalesce(" NOM ",'')='' OR lower(" BASE ")=lower(" NOM ")" \
	" OR lower(regexp_replace(" BASE ",'-[0-9]+$',''))=lower(" NOM "))"

#define SQL_LIAISON_IDENTITE \
	"WITH cle AS (SELECT station_pub FROM pairing_requests WHERE id=$1), " \
	" connue AS (SELECT c.mountpoint,c.revoked_at IS NOT NULL AS retiree,c.deliee FROM cle CROSS JOIN LATERAL (" \
	SQL_LIAISON_CLE("cle.station_pub", "$2", "$3") ") c), " \
	" accord AS (SELECT l->>'mountpoint' AS mountpoint,false AS retiree,false AS deliee FROM pairing_requests p " \
	" JOIN cle USING(station_pub) CROSS JOIN LATERAL " SQL_LIAISON_BASES " l " \
	" JOIN station_tokens t ON t.token_id=l->>'token_id' AND t.mountpoint=l->>'mountpoint' " \
	" WHERE p.state IN ('accepted','expired') AND p.decided_at IS NOT NULL AND COALESCE(l->>'pipeline','')=$2 " \
	" AND t.revoked_at IS NULL AND (t.expires_at IS NULL OR t.expires_at>now()) " \
	" ORDER BY p.decided_at DESC LIMIT 1) " \
	"SELECT m.mountpoint, m.retiree OR b.state NOT IN ('active','degraded','validation') OR b.origin<>'local',m.deliee AND b.origin='local' " \
	" AND b.state IN ('active','degraded','validation') AND b.source_password IS NULL" \
	" AND " SQL_LIAISON_MEME_NOM("m.mountpoint", "$3") "," \
	" b.state IN ('archived','quarantine') AND " SQL_LIAISON_MEME_NOM("m.mountpoint", "$3") " " \
	"FROM (SELECT * FROM connue UNION ALL SELECT * FROM accord WHERE NOT EXISTS (SELECT FROM connue)) m " \
	"JOIN bases b USING(mountpoint) "

/* Demandes en attente. La dernière colonne suit l'ordre des noms proposés : null pour un nom
 * libre, sinon la base du même nom (sans distinction de casse) ou celle que la clé du
 * récepteur retrouvera sans remplacement (linked). available : remplacement possible. */
#define SQL_LIAISON_DEMANDES \
	"WITH noms AS (SELECT p.id,n.ord,n.nom,c.mountpoint connue,c.deliee FROM pairing_requests p " \
	" CROSS JOIN LATERAL unnest(CASE WHEN cardinality(p.proposed)=0 AND EXISTS (SELECT FROM station_cles x " \
	" WHERE x.station_pub=p.station_pub AND (x.deliee OR x.revoked_at IS NULL))" \
	" THEN array_fill(''::text,ARRAY[greatest(1,cardinality(p.pipelines))]) " \
	" ELSE p.proposed END) WITH ORDINALITY n(nom,ord) " \
	" LEFT JOIN LATERAL (" SQL_LIAISON_CLE("p.station_pub", "coalesce(p.pipelines[n.ord],'')", "n.nom") \
	" ) c ON (c.revoked_at IS NULL AND c.state NOT IN ('archived','quarantine')) OR" \
	" (((c.deliee AND c.sans_acces) OR c.state IN ('archived','quarantine')) AND " \
	SQL_LIAISON_MEME_NOM("c.mountpoint", "n.nom") ")" \
	" WHERE p.state='pending'), " \
	" etats AS (SELECT n.id,n.ord,CASE WHEN count(b.mountpoint)>0 THEN jsonb_build_object( " \
	" 'mountpoint',(array_agg(b.mountpoint ORDER BY (b.mountpoint=coalesce(n.connue,n.nom)) DESC))[1], " \
	" 'state',(array_agg(b.state ORDER BY (b.mountpoint=coalesce(n.connue,n.nom)) DESC))[1], " \
	" 'available',count(*)=1 AND bool_and(b.origin='local' AND b.state IN ('active','degraded','validation')), " \
	" 'linked',n.connue IS NOT NULL) || CASE WHEN n.deliee THEN '{\"unlinked\":true}'::jsonb ELSE '{}'::jsonb END END base " \
	" FROM noms n LEFT JOIN bases b ON lower(b.mountpoint)=lower(coalesce(n.connue,n.nom)) " \
	" GROUP BY n.id,n.ord,n.nom,n.connue,n.deliee), " \
	" listes AS (SELECT id,json_agg(base ORDER BY ord) bases FROM etats GROUP BY id) " \
	"SELECT p.id,p.attente_longue,b.mountpoint,b.state,coalesce(l.bases,'[]'::json) FROM pairing_requests p " \
	" LEFT JOIN bases b ON lower(b.mountpoint)=lower(p.proposed[1]) LEFT JOIN listes l ON l.id=p.id " \
	" WHERE p.state='pending'"

#define SQL_LIAISON_RENOUVELER \
	"WITH anciens AS (UPDATE station_tokens SET revoked_at=now() WHERE mountpoint=$1 AND revoked_at IS NULL), " \
	" cles AS (UPDATE station_cles SET revoked_at=now(),deliee=false WHERE mountpoint=$1 AND (revoked_at IS NULL OR deliee)), " \
	" retraits AS (UPDATE pairing_requests p SET state='cancelled',token=NULL, " \
	" links=(SELECT jsonb_agg(l-'token') FROM jsonb_array_elements(p.links) l),updated_at=now() " \
	" WHERE p.state='accepted' AND EXISTS (SELECT FROM " SQL_LIAISON_BASES " l WHERE l->>'mountpoint'=$1)) " \
	"UPDATE bases SET source_user=mountpoint, source_password=$2, api_token_hash=NULL, updated_at=now() " \
	"WHERE mountpoint=$1 AND origin='local' "

#define SQL_LIAISON_LIENS \
	"SELECT count(*)>0 AND bool_and(t.token_id IS NOT NULL AND t.revoked_at IS NULL AND " \
	" (t.expires_at IS NULL OR t.expires_at>now()) AND b.state IN ('active','degraded','validation')) " \
	"FROM pairing_requests p CROSS JOIN LATERAL " SQL_LIAISON_BASES " l " \
	"LEFT JOIN station_tokens t ON t.token_id=l->>'token_id' AND t.mountpoint=l->>'mountpoint' " \
	"LEFT JOIN bases b ON b.mountpoint=t.mountpoint WHERE p.id=$1 "

#define SQL_LIAISON_CONFIRMER \
	"WITH attribues AS (SELECT p.station_pub,p.name,coalesce(l->>'pipeline','') pipeline, " \
	" l->>'mountpoint' mountpoint,l->>'token_id' token_id FROM pairing_requests p, " \
	" " SQL_LIAISON_BASES " l WHERE p.id=$1), " \
	" precedents AS (SELECT DISTINCT ancien->>'token_id' token_id, a.mountpoint FROM attribues a " \
	" JOIN pairing_requests p USING(station_pub) CROSS JOIN LATERAL " SQL_LIAISON_BASES " ancien " \
	" WHERE p.id<>$1 AND ancien->>'mountpoint'=a.mountpoint AND coalesce(ancien->>'pipeline','')=a.pipeline " \
	" AND ancien->>'token_id'<>a.token_id), " \
	" retrait AS (UPDATE station_tokens t SET revoked_at=now() FROM precedents p " \
	" WHERE t.token_id=p.token_id AND t.mountpoint=p.mountpoint AND t.revoked_at IS NULL)," \
	" renommes AS (UPDATE station_cles c SET deliee=false FROM attribues a" \
	" WHERE c.deliee AND c.station_pub=a.station_pub AND c.mountpoint=a.mountpoint" \
	" AND NOT EXISTS (SELECT FROM attribues n WHERE n.pipeline=c.pipeline)) " \
	"INSERT INTO station_cles (station_pub,pipeline,mountpoint,station_name) " \
	" SELECT station_pub,pipeline,mountpoint,name FROM attribues " \
	" ON CONFLICT(station_pub,pipeline) DO UPDATE SET mountpoint=excluded.mountpoint,station_name=excluded.station_name,last_at=now(),revoked_at=NULL,deliee=false "

#endif
