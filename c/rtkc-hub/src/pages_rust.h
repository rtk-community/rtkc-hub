/* Produit par tools/pages_rust.py depuis le hub Rust : gabarits des pages HTML (format!),
 * coupés à chaque argument. Ne pas modifier à la main. */
#ifndef MH_PAGES_RUST_H
#define MH_PAGES_RUST_H

/* api/privacy.rs : chaîne brute 0, arguments : operator, contact, track_h, days, version */
#define PAGE_PRIVACY_0 /* puis {operator} */ \
	"<!DOCTYPE html>\n" \
	"<html lang=\"fr\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n" \
	"<title>Vie privée — Hub de RTK Community</title>\n" \
	"<style>\n" \
	"body { font: 16px/1.55 system-ui, sans-serif; max-width: 46rem; margin: 2rem auto; padding: 0 1rem; color: #1d1d1b; }\n" \
	"h1 { font-size: 1.6rem; } h2 { font-size: 1.15rem; margin-top: 1.8rem; }\n" \
	"table { border-collapse: collapse; width: 100%; } td, th { border-bottom: 1px solid #ddd; padding: .45rem .3rem; text-align: left; vertical-align: top; }\n" \
	"code { background: #f2f2ee; padding: 0 .25rem; border-radius: 3px; }\n" \
	".mut { color: #666; font-size: .9rem; }\n" \
	"</style></head><body>\n" \
	"<h1>Vie privée des utilisateurs de rovers</h1>\n" \
	"<p>La position d’un rover est celle d’une personne, d’un engin ou d’un chantier. Ce hub n’en garde\n" \
	"que ce qu’il faut pour servir les corrections et protéger le réseau des abus.</p>\n" \
	"<p><b>Responsable du traitement :</b> "

#define PAGE_PRIVACY_1 /* puis {contact} */ \
	""

#define PAGE_PRIVACY_2 /* puis {track_h} */ \
	".</p>\n" \
	"\n" \
	"<h2>Ce que le hub reçoit</h2>\n" \
	"<p>Les phrases GGA que votre logiciel envoie au caster (indispensables au choix automatique de la\n" \
	"base la plus proche) ; pour l’API, la position d’une demande de conseil et l’identité d’un appareil\n" \
	"que vous avez enregistré.</p>\n" \
	"\n" \
	"<h2>Ce qu’il garde, et combien de temps</h2>\n" \
	"<table>\n" \
	"<tr><th>Donnée</th><th>Conservation</th></tr>\n" \
	"<tr><td>Trace des GGA d’une session</td><td>"

#define PAGE_PRIVACY_3 /* puis {days} */ \
	" h, pour la modération par l’équipe, puis effacée</td></tr>\n" \
	"<tr><td>Dernière position d’une session</td><td>le temps de la session ; arrondie à 0,1° (≈ 10 km) à la fin</td></tr>\n" \
	"<tr><td>Session terminée (début, fin, base servie, volume, logiciel)</td><td>"

#define PAGE_PRIVACY_4 /* puis {version} */ \
	" jours, sans position fine</td></tr>\n" \
	"<tr><td>Demande de conseil</td><td>arrondie à 0,1°, sans identifiant</td></tr>\n" \
	"<tr><td>Journal brut déposé pour un calcul PPK (trajectoire)</td><td>24 h avec le résultat, puis effacé ; jamais en base de données</td></tr>\n" \
	"<tr><td>Appareil enregistré</td><td>jusqu’à son effacement</td></tr>\n" \
	"</table>\n" \
	"<p class=\"mut\">Le hub vérifie lui-même, chaque heure, qu’aucune de ces données ne dépasse sa durée ;\n" \
	"un écart déclenche une alerte pour l’opérateur.</p>\n" \
	"\n" \
	"<h2>Ce qu’il montre</h2>\n" \
	"<ul>\n" \
	"<li>À vous : votre propre session, sans votre position.</li>\n" \
	"<li>Au propriétaire d’une base : des statistiques agrégées, jamais une session.</li>\n" \
	"<li>Au public : rien sur les rovers. La carte de densité ne montre que des mailles de 0,1° vues par\n" \
	"au moins trois sessions.</li>\n" \
	"</ul>\n" \
	"\n" \
	"<h2>Effacement</h2>\n" \
	"<p>Un appareil enregistré peut être effacé à tout moment, par lui-même ou par son propriétaire :\n" \
	"<code>POST /api/v1/rover/devices/{id}/erase</code>. L’appareil, ses sessions, ses traces, ses\n" \
	"événements et ses fichiers sont supprimés ; une session en cours est coupée. L’utilisation anonyme\n" \
	"ne laisse rien à effacer au-delà des durées ci-dessus.</p>\n" \
	"\n" \
	"<h2>Ce que le hub ne fait pas</h2>\n" \
	"<p>Aucune donnée de rover n’est vendue, partagée ou utilisée à d’autres fins que le service et sa\n" \
	"sécurité. Les journaux techniques ne contiennent ni GGA ni position.</p>\n" \
	"<p class=\"mut\">Hub de RTK Community "

#define PAGE_PRIVACY_5 \
	" — contrat des rovers R10.</p>\n" \
	"</body></html>"

#define PAGE_PRIVACY_N 6

/* api/help.rs : chaîne brute 0, arguments : lang, title, other, other_label, back, search, nav, body */
#define PAGE_HELP_0 /* puis {lang} */ \
	"<!doctype html><html lang=\""

#define PAGE_HELP_1 /* puis {title} */ \
	"\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n" \
	"<title>"

#define PAGE_HELP_2 /* puis {other} */ \
	"</title>\n" \
	"<script>try { const t = localStorage.getItem('rtkc.theme'); if (t === 'light' || t === 'dark') document.documentElement.dataset.theme = t; } catch (e) {}</script>\n" \
	"<style>\n" \
	":root { --bg:#f4f4f1; --card:#fcfcfb; --ink:#0b0b0b; --muted:#6e6c66; --line:rgba(11,11,11,.13); --link:#1c5cab; --code:#efeee9; }\n" \
	"@media (prefers-color-scheme: dark) { :root:not([data-theme=light]) { color-scheme: dark; --bg:#0d0d0d; --card:#1a1a19; --ink:#f0efec; --muted:#9c9a92; --line:rgba(255,255,255,.13); --link:#86b6ef; --code:#262624; } }\n" \
	":root[data-theme=dark] { color-scheme: dark; --bg:#0d0d0d; --card:#1a1a19; --ink:#f0efec; --muted:#9c9a92; --line:rgba(255,255,255,.13); --link:#86b6ef; --code:#262624; }\n" \
	"* { box-sizing: border-box; }\n" \
	"body { margin:0; font:15px/1.6 system-ui,-apple-system,\"Segoe UI\",Roboto,sans-serif; background:var(--bg); color:var(--ink); }\n" \
	"header { position:sticky; top:0; display:flex; gap:12px; align-items:center; padding:10px 18px; background:var(--card); border-bottom:1px solid var(--line); z-index:2; }\n" \
	"header b { flex:1; } header a { color:var(--link); text-decoration:none; }\n" \
	".wrap { display:grid; grid-template-columns: 270px minmax(0,1fr); gap:28px; max-width:1200px; margin:0 auto; padding:18px; }\n" \
	"nav { position:sticky; top:62px; align-self:start; max-height:calc(100vh - 80px); overflow:auto; display:flex; flex-direction:column; gap:2px; }\n" \
	"nav a { color:var(--ink); text-decoration:none; padding:4px 8px; border-radius:6px; font-size:14px; }\n" \
	"nav a:hover, nav a.on { background:var(--code); }\n" \
	"nav input { margin:0 0 8px; padding:6px 8px; border:1px solid var(--line); border-radius:6px; background:var(--card); color:var(--ink); font:inherit; }\n" \
	"main { min-width:0; } main a { color:var(--link); }\n" \
	"h1 { font-size:1.7rem; margin-top:0; } h2 { margin-top:2.2rem; padding-top:.6rem; border-top:1px solid var(--line); }\n" \
	"code { background:var(--code); padding:1px 5px; border-radius:4px; font-size:.92em; }\n" \
	"pre { background:var(--code); padding:12px; border-radius:8px; overflow:auto; } pre code { padding:0; background:none; }\n" \
	"table { border-collapse:collapse; width:100%; margin:10px 0; font-size:14px; }\n" \
	"th, td { border:1px solid var(--line); padding:6px 8px; text-align:left; vertical-align:top; }\n" \
	"th { background:var(--code); }\n" \
	"@media (max-width: 800px) { .wrap { grid-template-columns:1fr; } nav { position:static; max-height:none; } }\n" \
	"@media print { header, nav { display:none; } .wrap { display:block; } }\n" \
	"</style></head><body>\n" \
	"<header><b>Hub de RTK Community</b><a href=\""

#define PAGE_HELP_3 /* puis {other_label} */ \
	"\">"

#define PAGE_HELP_4 /* puis {back} */ \
	"</a><a href=\"/\">"

#define PAGE_HELP_5 /* puis {search} */ \
	"</a></header>\n" \
	"<div class=\"wrap\"><nav><input type=\"search\" placeholder=\""

#define PAGE_HELP_6 /* puis {nav} */ \
	"\" oninput=\"const q=this.value.toLowerCase();document.querySelectorAll('nav a').forEach(a=>a.hidden=q&&!a.textContent.toLowerCase().includes(q))\">"

#define PAGE_HELP_7 /* puis {body} */ \
	"</nav>\n" \
	"<main>"

#define PAGE_HELP_8 \
	"</main></div>\n" \
	"<script>\n" \
	"const links=[...document.querySelectorAll('nav a')];\n" \
	"const io=new IntersectionObserver((es)=>es.forEach(e=>{ if(e.isIntersecting){ links.forEach(l=>l.classList.toggle('on', l.getAttribute('href')==='#'+e.target.id)); } }),{rootMargin:'-20% 0px -70% 0px'});\n" \
	"links.forEach(l=>{ const t=document.getElementById(l.getAttribute('href').slice(1)); if(t) io.observe(t); });\n" \
	"</script></body></html>"

#define PAGE_HELP_N 9

#endif
