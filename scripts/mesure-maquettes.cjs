// SPDX-License-Identifier: AGPL-3.0-or-later
// Mesures automatiques sur les maquettes (docs/maquettes/…), dans un vrai navigateur sans écran :
// débordement de la page, textes coupés, contraste de chaque texte avec son fond (WCAG 2.1 AA :
// 4,5:1, ou 3:1 pour les gros textes), zones à toucher, libellés des champs, tableaux, zones qui
// défilent. Sert de garde-fou à la revue docs/design/revue-details.md.
// Usage : node scripts/mesure-maquettes.cjs DOSSIER SORTIE.json ['MODES'] ['LARGEURS']
//   MODES    : [{"n":"clair-fr","s":{"light":true}}, …]  (s = réglage du menu « Affichage » :
//              en, light, cb, still) ; par défaut le sombre en français.
//              Pour une page sans script, {"n":"sombre","cs":"dark"} règle le thème demandé par l'appareil.
//   LARGEURS : {"tel":[360],"bur":[1440,360]}  (tel : pages telephone-*.html ; bur : les autres).
// Avec EXIGE=1, le script sort en erreur si un texte est sous le contraste demandé ou si une page
// dépasse de l'écran. Playwright et Chromium doivent être installés ; rien ne sort de la machine.
const {chromium}=require('playwright');const path=require('path');const fs=require('fs');
const [,, dir, outFile, ...rest]=process.argv;
const KEY='vigie-affichage';
const inPage=(opts)=>{
  const res={};
  const vw=document.documentElement.clientWidth;
  res.docOverflow=document.documentElement.scrollWidth-vw;
  // éléments qui dépassent à droite sans être dans une zone à défilement horizontal
  const inScroller=(el)=>{for(let p=el.parentElement;p;p=p.parentElement){const s=getComputedStyle(p);if(/(auto|scroll)/.test(s.overflowX)&&p.scrollWidth>p.clientWidth+1)return true;}return false;};
  const vis=(el)=>{const r=el.getBoundingClientRect();if(r.width<1||r.height<1)return false;const s=getComputedStyle(el);return s.visibility!=='hidden'&&s.display!=='none'&&el.offsetParent!==null;};
  const over=[];document.querySelectorAll('body *').forEach(el=>{if(!vis(el))return;const r=el.getBoundingClientRect();if(r.right>vw+1&&!inScroller(el)&&el.children.length===0)over.push((el.textContent||el.tagName).trim().slice(0,50));});
  res.over=[...new Set(over)].slice(0,8);res.overCount=over.length;
  // zones à défilement horizontal (tableaux, rangées d'onglets) : combien, et ont-elles un nom + tabindex ?
  const scrollers=[];document.querySelectorAll('body *').forEach(el=>{if(!vis(el))return;const s=getComputedStyle(el);if(/(auto|scroll)/.test(s.overflowX)&&el.scrollWidth>el.clientWidth+2)scrollers.push({tab:el.hasAttribute('tabindex'),name:!!(el.getAttribute('aria-label')||el.getAttribute('aria-labelledby')),hidden:s.scrollbarWidth==='none',cls:el.className||el.tagName});});
  res.scrollers=scrollers.length;res.scrollersNoKbd=scrollers.filter(s=>!s.tab).length;res.scrollersHiddenBar=scrollers.filter(s=>s.hidden).length;
  // texte coupé (ellipsis ou overflow hidden)
  const clipped=[];document.querySelectorAll('body *').forEach(el=>{if(!vis(el)||el.children.length>0)return;const s=getComputedStyle(el);if((s.overflowX==='hidden'||s.textOverflow==='ellipsis')&&el.scrollWidth>el.clientWidth+1)clipped.push(el.textContent.trim().slice(0,40));});
  res.clipped=[...new Set(clipped)].slice(0,8);res.clippedCount=clipped.length;
  // contraste
  const cv=document.createElement('canvas');cv.width=cv.height=1;const cx=cv.getContext('2d',{willReadFrequently:true});const cache={};
  const rgba=(c)=>{if(cache[c])return cache[c];cx.clearRect(0,0,1,1);cx.fillStyle='#000';cx.fillStyle=c;cx.fillRect(0,0,1,1);const d=cx.getImageData(0,0,1,1).data;const a=d[3]/255;const v=a?[d[0],d[1],d[2],a]:[0,0,0,0];
    // getImageData rend des valeurs non prémultipliées
    return cache[c]=v;};
  const lum=(r,g,b)=>{const f=(x)=>{x/=255;return x<=0.03928?x/12.92:Math.pow((x+0.055)/1.055,2.4)};return 0.2126*f(r)+0.7152*f(g)+0.0722*f(b)};
  const bgOf=(el)=>{const stack=[];let img=false;for(let p=el;p;p=p.parentElement){const s=getComputedStyle(p);if(s.backgroundImage&&s.backgroundImage!=='none')img=true;const c=rgba(s.backgroundColor);if(c[3]>0){stack.push(c);if(c[3]>=0.999)break;}}
    let base=[255,255,255];if(!stack.length||stack[stack.length-1][3]<0.999){const b=rgba(getComputedStyle(document.body).backgroundColor);base=b[3]?[b[0],b[1],b[2]]:[255,255,255];}
    for(let i=stack.length-1;i>=0;i--){const c=stack[i];base=[0,1,2].map(k=>c[k]*c[3]+base[k]*(1-c[3]));}return {c:base,img};};
  const low=[];let nText=0;const tw=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);let n;
  while((n=tw.nextNode())){const t=n.nodeValue.trim();if(t.length<1)continue;const el=n.parentElement;if(!el||!vis(el)||el.closest('svg'))continue;const s=getComputedStyle(el);if(parseFloat(s.opacity)===0)continue;
    // texte masqué pour lecteur d'écran seulement
    const r=el.getBoundingClientRect();if(r.right<0||r.left<-5000)continue;
    nText++;const fg=rgba(s.color);const b=bgOf(el);let op=1;for(let p=el;p;p=p.parentElement){op*=parseFloat(getComputedStyle(p).opacity);}
    const a=fg[3]*op;const f=[0,1,2].map(k=>fg[k]*a+b.c[k]*(1-a));const L1=lum(...f),L2=lum(...b.c);const ratio=(Math.max(L1,L2)+0.05)/(Math.min(L1,L2)+0.05);
    const px=parseFloat(s.fontSize),bold=parseInt(s.fontWeight)>=700;const large=px>=24||(px>=18.66&&bold);const need=large?3:4.5;
    if(ratio<need)low.push({t:t.slice(0,36),ratio:+ratio.toFixed(2),px,need,fg:s.color.slice(0,40),img:b.img});}
  res.nText=nText;res.lowCount=low.length;const seen={};res.low=low.sort((a,b)=>a.ratio-b.ratio).filter(x=>{const k=x.fg+x.px+x.ratio;if(seen[k])return false;seen[k]=1;return true;}).slice(0,12);
  // contraste des éléments graphiques d'état (pastilles) : non mesuré ici.
  // cibles tactiles
  const inter=[...document.querySelectorAll('a[href],button,input,select,textarea,[role=button],label')].filter(vis).filter(el=>!(el.tagName==='INPUT'&&getComputedStyle(el).opacity==='0'));
  const small=inter.filter(el=>{const r=el.getBoundingClientRect();return r.height<44||r.width<44;}).map(el=>({t:(el.getAttribute('aria-label')||el.textContent||el.tagName).trim().slice(0,30),w:Math.round(el.getBoundingClientRect().width),h:Math.round(el.getBoundingClientRect().height),tag:el.tagName}));
  res.inter=inter.length;res.small44=small.length;res.small24=small.filter(x=>x.h<24||x.w<24).length;res.smallEx=small.sort((a,b)=>a.h-b.h).slice(0,10);
  // noms accessibles et structure
  const noName=[...document.querySelectorAll('a[href],button,[role=button]')].filter(vis).filter(el=>!(el.textContent.trim()||el.getAttribute('aria-label')||el.getAttribute('title')||el.querySelector('[aria-label],title')));
  res.noName=noName.length;
  const fields=[...document.querySelectorAll('input:not([type=hidden]),select,textarea')].filter(el=>el.getBoundingClientRect().width>0||getComputedStyle(el).opacity==='0');
  res.fields=fields.length;res.fieldsNoLabel=fields.filter(el=>!(el.labels&&el.labels.length)&&!el.getAttribute('aria-label')&&!el.getAttribute('aria-labelledby')).length;
  res.deadLinks=[...document.querySelectorAll('a[href="#"]')].filter(vis).length;
  res.h1=[...document.querySelectorAll('h1')].filter(vis).length;res.headings=[...document.querySelectorAll('h1,h2,h3,h4')].filter(vis).map(h=>h.tagName).join('');
  res.main=document.querySelectorAll('main,[role=main]').length;res.navs=[...document.querySelectorAll('nav')].filter(vis).length;res.navsNoLabel=[...document.querySelectorAll('nav')].filter(vis).filter(n=>!n.getAttribute('aria-label')).length;
  res.skip=!![...document.querySelectorAll('a[href^="#"]')].find(a=>/contenu|content|skip/i.test(a.textContent));
  res.live=document.querySelectorAll('[aria-live],[role=status],[role=alert]').length;
  res.tables=[...document.querySelectorAll('table')].filter(vis).length;res.tablesNoCaption=[...document.querySelectorAll('table')].filter(vis).filter(t=>!t.caption&&!t.getAttribute('aria-label')&&!t.getAttribute('aria-labelledby')).length;
  res.thNoScope=[...document.querySelectorAll('th')].filter(vis).filter(t=>!t.getAttribute('scope')).length;
  res.svgNoName=[...document.querySelectorAll('svg')].filter(vis).filter(s=>s.getAttribute('aria-hidden')!=='true'&&!s.getAttribute('aria-label')&&!s.querySelector('title')&&s.getAttribute('role')!=='img').length;
  res.lang=document.documentElement.lang;res.title=document.title;
  return res;};
(async()=>{const b=await chromium.launch();const out=[];
 const files=fs.readdirSync(dir).filter(f=>f.endsWith('.html')&&f!=='index.html');
 const modes=JSON.parse(rest[0]||'[{"n":"sombre-fr","s":{}}]');const widths=JSON.parse(rest[1]||'null');
 for(const f of files){const tel=f.startsWith('telephone');const ws=widths?(tel?widths.tel:widths.bur):[tel?390:1440];
  for(const w of ws){for(const m of modes){const c=await b.newContext({viewport:{width:w,height:900},reducedMotion:'reduce',colorScheme:m.cs||'light'});const p=await c.newPage();
   await p.addInitScript(([k,v])=>localStorage.setItem(k,JSON.stringify(Object.assign({en:false,light:false,cb:false,still:true},v))),[KEY,m.s]);
   await p.goto('file://'+path.resolve(dir,f)+(m.q||''));await p.waitForTimeout(120);
   let r;try{r=await p.evaluate(inPage,{});}catch(e){r={err:String(e)};}
   out.push(Object.assign({f,w,mode:m.n},r));await c.close();}}}
 fs.writeFileSync(outFile,JSON.stringify(out));
 const faibles=out.reduce((a,r)=>a+(r.lowCount||0),0),textes=out.reduce((a,r)=>a+(r.nText||0),0);
 const debord=out.filter(r=>r.docOverflow>1),erreurs=out.filter(r=>r.err);
 console.log(out.length+' mesures ; textes sous le contraste : '+faibles+' sur '+textes+' ; pages qui dépassent : '+debord.length+' ; pages en erreur : '+erreurs.length);
 for(const r of debord.slice(0,10))console.log('  dépasse : '+r.f+' à '+r.w+' px ('+r.mode+'), '+r.docOverflow+' px de trop');
 await b.close();
 if(process.env.EXIGE&&(faibles||debord.length||erreurs.length))process.exit(1);})();
