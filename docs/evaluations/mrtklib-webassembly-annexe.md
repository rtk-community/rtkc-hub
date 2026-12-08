# Annexe : scripts de l'essai du module WebAssembly de MRTKLIB 0.7.20

Annexe de [`mrtklib-webassembly.md`](mrtklib-webassembly.md). Ces scripts ont servi une fois, le
08/12/2026, hors du dépôt. Ils sont recopiés ici pour qu'on puisse refaire l'essai ; ce ne sont
pas des outils du projet et rien ne les lance. `DOSSIER` remplace le dossier de travail.

Ordre : vérifier la somme de l'archive et l'extraire dans un dossier neuf (`DOSSIER/site`), puis
`essai.sh NOM MODE DOSSIER_DES_ENTRÉES arguments…`. Mode `fourni` : la page `index.html` de
l'archive. Mode `mesure` : la page et l'ouvrier de mesure ci-dessous.

## `essai.sh`

```bash
#!/bin/bash
# essai.sh NOM MODE DOSSIER_ENTREE args...  : lance mandataire + navigateur dans un espace réseau vide (unshare -n).
S=DOSSIER; nom=$1; mode=$2; indir=$3; shift 3
out=$S/res/$nom; rm -rf $out; mkdir -p $out
export S nom mode indir out
unshare -n python3 -I $S/scripts/lo_up.py bash -c '
  cd / ; unset HTTPS_PROXY https_proxy HTTP_PROXY http_proxy ALL_PROXY NO_PROXY no_proxy
  node $S/scripts/proxy.js 18080 $S/site $S/scripts/h $indir $out/reseau.jsonl & pp=$!
  sleep 1
  NODE_PATH=$(npm root -g 2>/dev/null) node $S/scripts/run.js 18080 $mode $indir $out "$@" > $out/resultat.json 2> $out/pilote.err
  kill $pp' bash "$@"
python3 -I - <<PY
import json
r=json.load(open("$out/resultat.json"))
r.pop("journal",None)
print(json.dumps(r,ensure_ascii=False)[:1800])
PY
echo "réseau : $(grep -c SERVI_LOCAL $out/reseau.jsonl) servis en local, $(grep -c REFUSE $out/reseau.jsonl) refusés, $(grep -c ABSENT $out/reseau.jsonl) absents"; grep -E 'REFUSE|ABSENT|SOMME' $out/reseau.jsonl | head -5
```

## `lo_up.py`

```python
import socket,fcntl,struct,os,sys
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
ifr=struct.pack('16sH14s',b'lo',0,b'')
flags=struct.unpack('16sH14s',fcntl.ioctl(s,0x8913,ifr))[1]
fcntl.ioctl(s,0x8914,struct.pack('16sH14s',b'lo',flags|1,b''))
os.execvp(sys.argv[1],sys.argv[1:])
```

## `proxy.js`

```js
// Mandataire local : sert seulement http://mrtk.test/ depuis des dossiers locaux, refuse et journalise tout le reste.
const http=require('http'),fs=require('fs'),path=require('path'),crypto=require('crypto');
const [,, port, site, harness, data, logf]=process.argv;
const PIN={'mrtk.wasm':'dd08ef401f32d6fa312e0df6945ddb6f20c89d469e8316248e8c0b9f5fa6203a','mrtk.js':'ace0c9db6773d65092d160889eb88a591d0bf968ca96ae3e508658d93f12a97a'};
const TYPES={'.wasm':'application/wasm','.js':'text/javascript','.html':'text/html; charset=utf-8'};
const log=(o)=>fs.appendFileSync(logf,JSON.stringify(Object.assign({t:new Date().toISOString()},o))+'\n');
const srv=http.createServer((req,res)=>{
  let u; try{u=new URL(req.url,'http://'+(req.headers.host||'inconnu'));}catch{u=null;}
  if(!u||u.hostname!=='mrtk.test'||req.method!=='GET'||req.headers.upgrade){
    log({verdict:'REFUSE',methode:req.method,url:req.url,upgrade:req.headers.upgrade||null});
    res.writeHead(403);return res.end('refuse');
  }
  let p=decodeURIComponent(u.pathname); if(p==='/')p='/index.html';
  let root=site,rel=p.slice(1);
  if(p.startsWith('/h/')){root=harness;rel=p.slice(3);} else if(p.startsWith('/data/')){root=data;rel=p.slice(6);}
  const f=path.join(root,rel);
  if(rel.includes('..')||rel.includes('/')||!fs.existsSync(f)){log({verdict:'ABSENT',url:req.url});res.writeHead(404);return res.end();}
  const buf=fs.readFileSync(f);
  if(root===site&&PIN[rel]){const h=crypto.createHash('sha256').update(buf).digest('hex');
    if(h!==PIN[rel]){log({verdict:'SOMME_FAUSSE',url:req.url});res.writeHead(500);return res.end();}}
  log({verdict:'SERVI_LOCAL',url:req.url,octets:buf.length});
  res.writeHead(200,{'Content-Type':TYPES[path.extname(f)]||'application/octet-stream','Content-Length':buf.length,'Cache-Control':'no-store'});
  res.end(buf);
});
srv.on('connect',(req,sock)=>{log({verdict:'REFUSE',methode:'CONNECT',url:req.url});sock.end('HTTP/1.1 403 Forbidden\r\n\r\n');});
srv.listen(+port,'127.0.0.1',()=>log({verdict:'DEMARRE',port}));
```

## `run.js`

```js
// Pilote Playwright : Chromium sans tête, tout le trafic passe par le mandataire local.
const {chromium}=require('playwright');const fs=require('fs'),path=require('path'),cp=require('child_process');
const [,, port, mode, inDir, outDir, ...rest]=process.argv;
const rssAll=()=>{let tot=0,max=0;for(const d of fs.readdirSync('/proc')){if(!/^\d+$/.test(d))continue;try{
  const c=fs.readFileSync('/proc/'+d+'/cmdline','utf8');if(!/chrom|headless_shell/i.test(c))continue;
  const m=/VmRSS:\s+(\d+)/.exec(fs.readFileSync('/proc/'+d+'/status','utf8'));if(m){tot+=+m[1];max=Math.max(max,+m[1]);}}catch{}}return{tot,max};};
(async()=>{
  const res={mode,evenements:[]};
  const browser=await chromium.launch({proxy:{server:'http://127.0.0.1:'+port,bypass:'<-loopback>'},
    args:['--disable-background-networking','--disable-component-update','--disable-sync','--no-first-run','--disable-default-apps','--disable-features=OptimizationHints,MediaRouter,Translate']});
  const ctx=await browser.newContext();const page=await ctx.newPage();
  page.on('crash',()=>res.evenements.push('PAGE_PLANTEE'));page.on('pageerror',e=>res.evenements.push('erreur page: '+e.message));
  page.on('requestfailed',r=>res.evenements.push('requete echouee: '+r.url()));
  browser.on('disconnected',()=>{if(typeof ferme==='undefined')res.evenements.push('NAVIGATEUR_FERME')});
  const base=rssAll();let peak={tot:0,max:0};const iv=setInterval(()=>{const r=rssAll();peak.tot=Math.max(peak.tot,r.tot);peak.max=Math.max(peak.max,r.max);},250);
  try{
  if(mode==='fourni'){ // page index.html et worker.js tels que fournis
    const t0=Date.now();await page.goto('http://mrtk.test/',{waitUntil:'load'});res.chargement_page_ms=Date.now()-t0;
    const files=fs.readdirSync(inDir).map(f=>path.join(inDir,f));
    await page.setInputFiles('#files',files);
    await page.fill('#args',rest.join(' '));
    const t1=Date.now();await page.click('#run');
    await page.waitForFunction(()=>!document.getElementById('run').disabled,null,{timeout:+(process.env.DELAI||1800000)});
    res.duree_ms=Date.now()-t1;res.statut=await page.textContent('#status');res.journal=(await page.textContent('#log')).split('\n').slice(0,40);
    const outs=await page.evaluate(async()=>{const o={};for(const a of document.querySelectorAll('#links a')){const b=new Uint8Array(await (await fetch(a.href)).arrayBuffer());let s='';for(let i=0;i<b.length;i+=32768)s+=String.fromCharCode.apply(null,b.subarray(i,i+32768));o[a.download||a.textContent]=btoa(s);}return o;});
    res.sorties={};for(const [k,v] of Object.entries(outs)){const b=Buffer.from(v,'base64');fs.writeFileSync(path.join(outDir,path.basename(k)),b);res.sorties[k]=b.length;}
  }else{ // ouvrier de mesure ; fichiers lus sur /data/ (même origine, servis en local)
    await page.goto('http://mrtk.test/h/h.html');
    const names=JSON.parse(rest[0]),args=JSON.parse(rest[1]);
    const r=await page.evaluate(async({names,args})=>{
      const t0=performance.now();const rw=await fetch('/mrtk.wasm');const bytes=await rw.arrayBuffer();const tFetch=performance.now()-t0;
      const t1=performance.now();await WebAssembly.compile(bytes);const tCompile=performance.now()-t1;
      const files=[];for(const n of names){const b=await (await fetch('/data/'+n)).blob();files.push(new File([b],n));}
      const tw=performance.now();const w=new Worker('/h/hworker.js');
      const out=await new Promise((ok)=>{w.onerror=(e)=>ok({r:{erreur:'worker: '+e.message},outputs:{}});w.onmessage=(e)=>ok(e.data);setTimeout(()=>ok({r:{erreur:'DELAI_DEPASSE_600s'},outputs:{}}),600000);w.postMessage({files,args});});
      w.terminate();const total=performance.now()-tw;const o={};
      for(const [k,v] of Object.entries(out.outputs)){let s='';for(let i=0;i<v.length;i+=32768)s+=String.fromCharCode.apply(null,v.subarray(i,i+32768));o[k]=btoa(s);}
      return {tFetch,tCompile,total,r:out.r,o};},{names,args});
    res.mesures={tFetch_ms:r.tFetch,tCompile_ms:r.tCompile,total_ms:r.total,...r.r};res.sorties={};
    for(const [k,v] of Object.entries(r.o)){const b=Buffer.from(v,'base64');fs.writeFileSync(path.join(outDir,k),b);res.sorties[k]=b.length;}
  }
  res.page_repond=await page.evaluate(()=>6*7)===42;
  }catch(e){res.exception=String(e).slice(0,500);try{res.page_repond=await Promise.race([page.evaluate(()=>6*7).then(v=>v===42),new Promise(r=>setTimeout(()=>r(false),5000))]);}catch{res.page_repond=false;}}
  clearInterval(iv);res.rss_base_Mio=Math.round(base.tot/1024);res.rss_pic_total_Mio=Math.round(peak.tot/1024);res.rss_pic_un_processus_Mio=Math.round(peak.max/1024);
  res.evenements=res.evenements.filter(x=>x!=='NAVIGATEUR_FERME');const ferme=1;await browser.close().catch(()=>{});
  console.log(JSON.stringify(res));process.exit(0);
})();
```

## `h/h.html`

```html
<!doctype html><meta charset="utf-8"><title>banc</title><body>banc</body>
```

## `h/hworker.js`

```js
// Ouvrier de mesure : même déroulé que worker.js fourni, avec chronométrage et taille du tas.
let MEM=null;
for(const k of ['instantiate','instantiateStreaming']){const o=WebAssembly[k];WebAssembly[k]=async function(...a){const r=await o.apply(WebAssembly,a);const inst=r.instance||r;
  for(const v of Object.values(inst.exports)){if(v instanceof WebAssembly.Memory)MEM=v;}return r;};}
const t0=performance.now();
importScripts('/mrtk.js');
const tScript=performance.now()-t0;
onmessage=async(e)=>{
  const {files,args}=e.data; const logs=[]; const r={tScript};
  try{
    let mem=null;
    let t=performance.now();
    const M=await createMrtk({locateFile:(f)=>'/'+f,print:(s)=>{if(!s.startsWith('processing'))logs.push(s)},printErr:(s)=>{if(!s.startsWith('processing'))logs.push(s)},
      instantiateWasm:undefined});
    r.tInit=performance.now()-t;
    const heap=()=>MEM?MEM.buffer.byteLength:null;
    r.heap0=heap();
    t=performance.now(); M.FS.mkdir('/in');
    for(const f of files){M.FS.writeFile('/in/'+f.name,new Uint8Array(await f.arrayBuffer()));}
    r.tCopie=performance.now()-t; M.FS.mkdir('/out'); M.FS.chdir('/out');
    t=performance.now(); let rc;
    try{rc=M.callMain(args);}catch(err){rc=err&&err.status!==undefined?err.status:'exception: '+String(err);}
    r.tMain=performance.now()-t; r.rc=rc; r.heap1=heap();
    const outputs={};
    for(const n of M.FS.readdir('/out')){if(n==='.'||n==='..')continue;const st=M.FS.stat('/out/'+n);if(!M.FS.isDir(st.mode))outputs[n]=M.FS.readFile('/out/'+n);}
    r.logs=logs.slice(0,60); postMessage({r,outputs});
  }catch(err){r.erreur=String(err);r.logs=logs.slice(0,60);postMessage({r,outputs:{}});}
};
```

## `abime.py`

```python
import sys,random,os
mode,src,dst=sys.argv[1:4]
b=bytearray(open(src,'rb').read()) if src!='-' else bytearray()
r=random.Random(20261208)
if mode=='tronque': b=b[:int(len(b)*0.4)+17]
elif mode=='octets':
    for _ in range(max(1,len(b)//200)): b[r.randrange(len(b))]=r.randrange(256)
elif mode=='hasard': b=bytearray(r.randbytes(5*1024*1024))
elif mode=='vide': b=bytearray()
elif mode=='entete': # en-tête gardé, corps remplacé par du hasard
    i=b.find(b'END OF HEADER'); b=b[:i+14]+bytearray(r.randbytes(2*1024*1024))
open(dst,'wb').write(b)
```

## `ecart.py`

```python
import sys,math
def lire(p):
    d={}
    for l in open(p,errors='replace'):
        if l.startswith('%'):continue
        c=l.split()
        d[c[0]+' '+c[1]]=(float(c[2]),float(c[3]),float(c[4]),int(c[5]))
    return d
a,b=lire(sys.argv[1]),lire(sys.argv[2])
k=sorted(set(a)&set(b));m=0;n=0;qd=0
for t in k:
    e=math.dist(a[t][:3],b[t][:3]);m=max(m,e);n+=e>0;qd+=a[t][3]!=b[t][3]
print("époques communes",len(k),"/",len(a),len(b),"; écart 3D max %.4f m ; époques différentes %d ; statuts différents %d"%(m,n,qd))
if len(sys.argv)>3:
    ref=tuple(float(x) for x in sys.argv[3].split(','))
    last=[a[t] for t in k[-120:]]
    moy=[sum(x[i] for x in last)/len(last) for i in range(3)]
    print("moyenne de la dernière heure moins référence SINEX (m) : dX %.4f dY %.4f dZ %.4f ; 3D %.4f"%(moy[0]-ref[0],moy[1]-ref[1],moy[2]-ref[2],math.dist(moy,ref)))
```

## `mesure.py`

```python
import sys,subprocess,resource,time
t=time.time();rc=subprocess.call(sys.argv[1:]);dt=time.time()-t
r=resource.getrusage(resource.RUSAGE_CHILDREN)
sys.stderr.write("MESURE rc=%d duree_s=%.1f cpu_s=%.1f rss_max_Mio=%.0f\n"%(rc,dt,r.ru_utime+r.ru_stime,r.ru_maxrss/1024))
```

## Commande du jour complet

```
post -k /in/mrtk.toml -ts 2026/01/21 00:00:00 -te 2026/01/21 23:59:30 -e -t -o out.pos /in/obs.rnx /in/nav.rnx /in/orb.sp3 /in/clk.clk
```

`mrtk.toml` : `conf/igs/rnx2rtkp_igspppar.toml` de l'étiquette, avec `satellite_atx` et
`receiver_atx` mis à `/in/igs20.atx`, `bias_sinex` à `/in/osb.bia`, et à la fin `[antenna.rover]`
`type = "*"`, comme le fait `bench/mrtklib/ppp.sh`.

## Adresses des données publiques (21/01/2026, jour 021)

- `https://igs.bkg.bund.de/root_ftp/IGS/obs/2026/021/ZIM200CHE_R_20260210000_01D_30S_MO.crx.gz`
- `https://igs.bkg.bund.de/root_ftp/IGS/BRDC/2026/021/BRDC00WRD_S_20260210000_01D_MN.rnx.gz`
- `https://download.aiub.unibe.ch/CODE/2026/COD0OPSFIN_20260210000_01D_05M_ORB.SP3.gz`
- `https://download.aiub.unibe.ch/CODE/2026/COD0OPSFIN_20260210000_01D_30S_CLK.CLK.gz`
- `https://download.aiub.unibe.ch/CODE/2026/COD0OPSFIN_20260210000_01D_01D_OSB.BIA.gz`
- `https://download.aiub.unibe.ch/CODE/2026/COD0OPSFIN_20260210000_01D_01D_SOL.SNX.gz`
- `https://files.igs.org/pub/station/general/igs20.atx`

Ce sont les adresses de `bench/mrtklib/jeux/igs.sh`. Le fichier d'observations a été décompressé
(gzip, puis Hatanaka avec le module Python `hatanaka`) avant d'être donné au module.
