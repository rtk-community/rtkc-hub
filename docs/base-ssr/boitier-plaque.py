# Plaque de fond 350 x 260 mm (boîtier intérieur ≥ 400 x 300 x 160 mm), échelle 2 px/mm.
S=2
W,H=350,260
items=[]
def r(x,y,w,h,label,fill,sub=""):
    items.append((x,y,w,h,label,fill,sub))
# Rail DIN 1 (alimentation), y=15
rail1=15
r(10,rail1,18,90,"Disj. 2A","#fde68a","1 mod.")
r(30,rail1,36,90,"Parafoudre","#fde68a","secteur")
r(68,rail1,40,90,"DRC-60A","#fca5a5","13,8 V UPS")
r(110,rail1,35,90,"DDR-30G-5","#fca5a5","5,1 V 6 A")
r(147,rail1,52.5,90,"HDR-60-12","#fecaca","(option A)")
r(201,rail1,40,90,"Borniers","#e5e7eb","13,8/5 V")
r(243,rail1,45,90,"Prise DIN","#e5e7eb","(option A)")
# Rail DIN 2 / zone plaque (calcul), y=120
z2=120
r(10,z2,100,72,"Raspberry Pi 5","#bbf7d0","+ NVMe, ventilé")
r(115,z2,120,45,"Hub USB 12 V","#bfdbfe","alimenté")
r(240,z2,100,60,"Séparateur","#ddd6fe","GNSS actif")
r(115,z2+50,55,70,"Récepteur 1","#bae6fd","UM982")
r(175,z2+50,55,70,"Récepteur 2","#bae6fd","mosaic")
# Bas : batterie et passages
r(240,z2+65,100,65,"Batterie 12 V","#9ca3af","7 Ah AGM")
r(10,z2+80,100,50,"Passe-câbles","#f3f4f6","secteur, RJ45, coax")
svg=[f'<svg xmlns="http://www.w3.org/2000/svg" width="{W*S+40}" height="{H*S+60}" font-family="DejaVu Sans" font-size="13">',
     f'<rect x="20" y="40" width="{W*S}" height="{H*S}" fill="#fafafa" stroke="#111" stroke-width="2"/>',
     f'<text x="20" y="25" font-size="16" font-weight="bold">Plaque de fond 350 × 260 mm — boîtier intérieur ≥ 400 × 300 × 160 mm</text>']
for y in (rail1+45, z2+20):
    svg.append(f'<rect x="{20+5*S}" y="{40+(y-4)*S}" width="{(W-10)*S}" height="{7*S}" fill="#cbd5e1"/>')
for x,y,w,h,l,f,sub in items:
    X,Y=20+x*S,40+y*S
    svg.append(f'<rect x="{X}" y="{Y}" width="{w*S}" height="{h*S}" fill="{f}" stroke="#333"/>')
    svg.append(f'<text x="{X+3}" y="{Y+18}" font-weight="bold" font-size="{10 if w<45 else 13}">{l}</text>')
    if sub: svg.append(f'<text x="{X+4}" y="{Y+34}" font-size="11">{sub}</text>')
svg.append(f'<text x="20" y="{H*S+58}" font-size="11">Rail 1 (haut) : alimentation et secours. Rail 2 : calcul et réception. Batterie en bas (le plus lourd en bas). Entrées par le dessous.</text>')
svg.append('</svg>')
open('/home/user/rtkc-hub/docs/base-ssr/boitier-plaque.svg','w').write('\n'.join(svg))
