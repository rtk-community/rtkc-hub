"""Actual disposable Hub/PostgreSQL. No Docker write, Ginan process or remote call."""
import hashlib,json,os
from pathlib import Path
from hub_fixture import HubFixture
checks=[]
def check(name,value):checks.append({'name':name,'passed':bool(value)});assert value,name
with HubFixture() as h:
    sha=hashlib.sha256(h.binary.read_bytes()).hexdigest()
    def api(body=None):return h.request('/host/resources',body,h.token)
    body=dict(expected_revision=0,cpus=3,memory_mib=4096,cpuset=[0,2,4],confirmed=True)
    check('anonymous_denied',h.request('/host/resources')[0]==401)
    check('read_unconfigured',api()[0]==200 and api()[1]['application_available'] is False)
    check('unknown_capacity_refused',api(body)[0]==409)
    data={'capacity':{'online_cpu_ids':[0,2,4,6],'memory_bytes':8*1024**3},'containers':[{'service':'ginan','cpu_pct':10,'mem_bytes':1024}]}
    h.sql("INSERT INTO host_metrics(at,data) VALUES(now(),'"+json.dumps(data)+"'::jsonb)")
    check('reserve_cpu',api({**body,'cpus':4})[0]==400)
    check('reserve_memory',api({**body,'memory_mib':6145})[0]==400)
    check('sparse_cpu_ids',api({**body,'cpuset':[0,1,2]})[0]==400)
    check('duplicate_cpu_ids',api({**body,'cpuset':[0,0,2]})[0]==400)
    check('confirmation_required',api({**body,'confirmed':False})[0]==400)
    check('no_other_service_input',api({**body,'service':'postgres'})[0]==400)
    code,value=api(body);check('accepted_not_applied',code==200 and value['accepted'] and not value['applied'] and value['revision']==1)
    check('old_revision_refused',api(body)[0]==409)
    check('persisted_desired_only',api()[1]['policy']['desired']['service']=='ginan')
    h.sql("UPDATE host_metrics SET at=now()-interval '121 seconds'")
    check('stale_capacity_refused',api({**body,'expected_revision':1})[0]==409)
    h.sql("UPDATE host_metrics SET at=now()+interval '10 seconds'")
    check('future_observation_refused',api({**body,'expected_revision':1})[0]==409)
    check('single_audited_change',h.sql("SELECT count(*) FROM moderation_log WHERE action='resources.desired'")=='1')
report={'result':'PASS','checks':checks,'hub_sha256':sha,'scope':'Actual Hub/PostgreSQL local fixture; desired-state API only, no container recreation'}
Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({'result':'PASS','checks':len(checks)}))
