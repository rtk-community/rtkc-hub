"""Actual catalogue API/database proof; no public listener, DNS or ACME invoked."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
from hub_fixture import HubFixture

checks=[]
def check(name,value):
    checks.append(dict(name=name,passed=bool(value)))
    assert value,name
report=dict(scope='Actual Hub and PostgreSQL, disposable PC loopback; catalogue only',checks=checks)
try:
    with HubFixture() as hub:
        report['hub_sha256']=hashlib.sha256(hub.binary.read_bytes()).hexdigest()
        def api(path,body=None):return hub.request(path,body,hub.token)
        check('unauthenticated_catalogue_refused',hub.request('/public-casters')[0]==401)
        first=dict(domain='one.example.org',plain_port=2101,tls_port=443,contact_email='test@example.org')
        code,a=api('/public-casters',first)
        check('created_suspended_not_serving',code==200 and a['desired_state']=='suspended' and a['observed_state']=='unconfigured')
        code,b=api('/public-casters',{**first,'domain':'two.example.org','plain_port':2102})
        check('second_domain_shared_tls_distinct_plain',code==200)
        check('plain_port_cannot_use_existing_tls',api('/public-casters',{**first,'domain':'bad.example.org','plain_port':4443,'tls_port':2101})[0]==409)
        check('duplicate_domain_refused',api('/public-casters',{**first,'plain_port':2103})[0]==409)
        hub.sql("INSERT INTO bases(mountpoint,origin) SELECT 'PUBLIC_'||lpad(n::text,4,'0'),'local' FROM generate_series(1,101) n")
        mounts=[f'PUBLIC_{i:04d}' for i in range(1,102)]
        path='/public-casters/'+a['id']
        check('membership_saved',api(path+'/members',dict(expected_revision=1,mountpoints=mounts))[0]==200)
        check('same_base_on_two_casters',api('/public-casters/'+b['id']+'/members',dict(expected_revision=1,mountpoints=[mounts[0]]))[0]==200)
        check('base_destinations_require_auth',hub.request('/bases/'+mounts[0]+'/public-casters')[0]==401)
        code,destinations=api('/bases/'+mounts[0]+'/public-casters')
        check('shared_base_has_two_destinations',code==200 and len(destinations['casters'])==2)
        check('destinations_exclude_contact_and_secrets',all(set(c)=={'id','domain','plain_port','tls_port','desired_state','observed_state','revision','applied_revision'} for c in destinations['casters']))
        check('unshared_base_has_only_one_destination',len(api('/bases/'+mounts[-1]+'/public-casters')[1]['casters'])==1)
        check('absent_base_returns_not_found',api('/bases/ABSENT/public-casters')[0]==404)
        check('anonymous_readiness_refused',hub.request(path+'/readiness')[0]==401)
        ready=api(path+'/readiness')[1]
        check('missing_metadata_blocks_projection',ready['revision']==2 and not ready['eligible'] and ready['members']==101)
        hub.sql("UPDATE bases SET state='active',source_user='fixture',source_password='SYNTHETIC-PRIVATE-PASSWORD',str_line='STR;PUBLIC_0001;Fixture;RTCM 3.3;;2;GPS;TEST;FRA;0;0;0;0;fixture;none;N;N;;' WHERE mountpoint='PUBLIC_0001'")
        ready=api('/public-casters/'+b['id']+'/readiness')[1]
        check('isolated_member_is_eligible',ready['eligible'] and ready['members']==1)
        check('readiness_excludes_credentials','SYNTHETIC' not in json.dumps(ready) and set(ready)=={'revision','members','eligible','problems'})
        check('missing_caster_readiness_not_found',api('/public-casters/absent/readiness')[0]==404)
        code,page=api(path+'/members');check('bounded_first_page',code==200 and len(page['mountpoints'])==100 and page['next'])
        code,last=api(path+'/members?after='+page['next']);check('bounded_second_page',last['mountpoints']==[mounts[-1]] and last['next'] is None)
        check('stale_write_refused',api(path+'/members',dict(expected_revision=1,mountpoints=[]))[0]==409)
        check('unknown_member_rolls_back',api(path+'/members',dict(expected_revision=2,mountpoints=['ABSENT']))[0]==400)
        check('previous_members_preserved',len(api(path+'/members')[1]['mountpoints'])==100)
        code,changed=api(path+'/actions',dict(expected_revision=2,action='enable'))
        check('enable_is_request_not_service_proof',code==200 and changed['accepted'] and not changed['applied'])
        catalogue=api('/public-casters')[1]['casters']
        check('isolated_counts_and_no_false_serving',sorted(c['mountpoint_count'] for c in catalogue)==[1,101] and all(c['observed_state']=='unconfigured' for c in catalogue))
        check('action_replay_refused',api(path+'/actions',dict(expected_revision=2,action='enable'))[0]==409)
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            codes=list(pool.map(lambda name:api('/public-casters',{**first,'domain':name+'.example.org','plain_port':2104})[0],['three','four']))
        check('concurrent_port_claim_has_one_winner',sorted(codes)==[200,409])
        check('successful_mutations_audited',int(hub.sql("SELECT count(*) FROM moderation_log WHERE action LIKE 'public_caster_%'"))==6)
    report['result']='PASS'
finally:
    Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(dict(result=report.get('result','FAIL'),checks=len(checks))))
