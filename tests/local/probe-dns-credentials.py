"""Actual disposable Hub/PostgreSQL vault API; fixture credentials only."""
import hashlib,json,os
from pathlib import Path
from hub_fixture import HubFixture
checks=[]
def check(name,v):
 checks.append(dict(name=name,passed=bool(v)));assert v,name
report=dict(scope='PC loopback Hub/PostgreSQL; no provider requests',checks=checks)
try:
 with HubFixture() as h:
  report['hub_sha256']=hashlib.sha256(h.binary.read_bytes()).hexdigest()
  def api(p,b=None):return h.request(p,b,h.token)
  check('no_anonymous_inventory',h.request('/dns-credentials')[0]==401)
  body=dict(provider='cloudflare',zone='example.org',credentials={'api_token':'SYNTHETIC-SECRET-ONLY'})
  code,created=api('/dns-credentials',body);check('stored_not_verified',code==200 and created['stored'] and not created['access_verified'])
  check('duplicate_zone_refused',api('/dns-credentials',body)[0]==409)
  code,data=api('/dns-credentials');check('inventory_has_no_secrets',code==200 and len(data['credentials'])==1 and 'SECRET' not in json.dumps(data) and all(set(v)=={'id','provider','zone','revision','created_at','access_verified','checked_at','check_result'} for v in data['credentials']))
  sealed=h.sql('SELECT sealed FROM dns_credentials');check('database_ciphertext_only',sealed.startswith('v1:') and 'SYNTHETIC' not in sealed)
  check('secret_free_audit','SYNTHETIC' not in h.sql("SELECT details::text FROM moderation_log WHERE action LIKE 'dns_credentials_%'"))
  check('unknown_secret_fields_refused',api('/dns-credentials',{**body,'zone':'other.org','credentials':{'api_token':'fixture','command':'bad'}})[0]==400)
  h.sql("UPDATE dns_credentials SET sealed='v1:invalid'")
  code,result=api('/dns-credentials/'+created['id']+'/check',{'expected_revision':1})
  check('vault_failure_no_network',code==200 and result['result']=='vault_unavailable' and not result['read_access_verified'] and not result['write_access_verified'])
  check('probe_cooldown',api('/dns-credentials/'+created['id']+'/check',{'expected_revision':1})[0]==409)
  check('stale_check_no_network',api('/dns-credentials/'+created['id']+'/check',{'expected_revision':99})[0]==409)
  path='/dns-credentials/'+created['id']+'/remove'
  code,caster=api('/public-casters',dict(domain='caster.example.org',plain_port=2101,tls_port=443,contact_email='test@example.org'))
  check('caster_created',code==200)
  bind='/public-casters/'+caster['id']+'/dns-access'
  check('bind_existing_zone',api(bind,dict(expected_revision=1,credential_id=created['id']))[0]==200)
  check('used_credential_cannot_be_deleted',api(path,dict(expected_revision=1))[0]==409)
  check('stale_binding_refused',api(bind,dict(expected_revision=1,credential_id=None))[0]==409)
  _,other=api('/public-casters',dict(domain='notexample.org',plain_port=2102,tls_port=443,contact_email='test@example.org'))
  check('suffix_without_label_boundary_refused',api('/public-casters/'+other['id']+'/dns-access',dict(expected_revision=1,credential_id=created['id']))[0]==400)
  check('unknown_credential_refused',api(bind,dict(expected_revision=2,credential_id='absent'))[0]==400)
  check('detach_without_external_effect',api(bind,dict(expected_revision=2,credential_id=None))[1]['applied']==False)
  check('stale_delete_refused',api(path,{'expected_revision':2})[0]==409)
  check('revision_checked_delete',api(path,{'expected_revision':1})[0]==200)
  check('inventory_empty_after_delete',api('/dns-credentials')[1]['credentials']==[])
  check('mutations_and_check_audited',h.sql("SELECT count(*) FROM moderation_log WHERE action LIKE 'dns_credentials_%'").strip()=='4')
 report['result']='PASS'
finally:
 Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(dict(result=report.get('result','FAIL'),checks=len(checks))))
