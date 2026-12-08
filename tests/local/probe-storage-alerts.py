"""Disposable local Hub/PG with synthetic host-agent reports, no devices queried."""
import hashlib,json,os,urllib.request
from pathlib import Path
from hub_fixture import HubFixture
class Fixture(HubFixture):
    def spawn(self,args,env,name):
        if name=='hub':env={**env,'HOST_AGENT_TOKEN':'synthetic-host-agent-only'}
        return super().spawn(args,env,name)
checks=[]
def check(name,value):checks.append({'name':name,'passed':bool(value)});assert value,name
with Fixture() as h:
    def report(storage):
        req=urllib.request.Request(f'http://127.0.0.1:{h.http_port}/api/v1/host/report',data=json.dumps({'data':{'storage':storage}}).encode(),headers={'Content-Type':'application/json','X-Host-Token':'synthetic-host-agent-only','Authorization':'Bearer '+h.token})
        with urllib.request.urlopen(req,timeout=10) as r:assert r.status==200
    def active():return h.sql("SELECT count(*) FROM alerts WHERE key LIKE 'host:storage:%' AND resolved_at IS NULL")
    storage={'available':True,'disks':[{'device':'/dev/synthetic','smart':'failed','volumes':[{'total_bytes':100,'free_bytes':3}]}],'placements':[{'data':'archives','kind':'SD','sd_with_ssd_available':True}]}
    report(storage);check('three_storage_alerts',active()=='3')
    code,d=h.request('/host',token=h.token);check('no_false_green_summary',code==200 and any(x['level']=='crit' for x in d['suggestions']) and not any(x['title']=='Rien à signaler' for x in d['suggestions']))
    report(storage);check('repeat_no_duplicate_alert',active()=='3')
    report({'available':False});check('missing_inventory_does_not_resolve',active()=='3')
    report({'available':True,'disks':[],'placements':[]});check('empty_inventory_does_not_resolve',active()=='3')
    storage['disks'][0]['smart']='passed';storage['disks'][0]['volumes'][0]['free_bytes']=80;storage['placements'][0].update(kind='SSD',sd_with_ssd_available=False)
    report(storage);check('explicit_healthy_report_resolves',active()=='0')
    result={'result':'PASS','checks':checks,'hub_sha256':hashlib.sha256(h.binary.read_bytes()).hexdigest(),'scope':'Synthetic host reports through actual local Hub/PostgreSQL; no hardware test'}
Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps({'result':'PASS','checks':len(checks)}))
