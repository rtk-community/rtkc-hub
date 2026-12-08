//! Page **Aide** : le manuel (`docs/manuel/`) rendu en HTML, avec table des matières cliquable,
//! en français (`/aide`) ou en anglais (`/help`). Public, comme la page de connexion.

use axum::http::header;
use axum::response::{Html, IntoResponse, Response};

const FR: &str = include_str!("../../../../docs/manuel/fr/manuel.md");
const GUIDE_FR: &str = include_str!("../../../../docs/manuel/fr/guide-proprietaire.md");
const EN: &str = include_str!("../../../../docs/manuel/en/manual.md");

static PAGES: std::sync::OnceLock<(String, String)> = std::sync::OnceLock::new();

/// Sections de premier niveau (`<a id="x"></a>` suivi de `## titre`) pour la colonne de gauche.
fn toc(md: &str) -> Vec<(String, String)> {
    let mut out = Vec::new();
    let mut anchor: Option<String> = None;
    for line in md.lines() {
        let l = line.trim();
        if let Some(rest) = l.strip_prefix("<a id=\"") {
            anchor = rest.split('"').next().map(str::to_string);
            continue;
        }
        if let (Some(t), Some(a)) = (l.strip_prefix("## "), anchor.take()) {
            out.push((a, t.to_string()));
        } else if !l.is_empty() {
            anchor = None;
        }
    }
    out
}

fn esc(s: &str) -> String {
    s.replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
        .replace('"', "&quot;")
}

fn render(md: &str, lang: &str) -> String {
    use pulldown_cmark::{html, Options, Parser};
    let mut body = String::new();
    html::push_html(&mut body, Parser::new_ext(md, Options::ENABLE_TABLES));
    let nav: String = toc(md)
        .iter()
        .filter(|(a, _)| a != "sommaire" && a != "contents")
        .map(|(a, t)| format!("<a href=\"#{}\">{}</a>", esc(a), esc(t)))
        .collect();
    let (title, other, other_label, back, search) = if lang == "fr" {
        (
            "Aide — Hub de RTK Community",
            "/help",
            "English",
            "Retour au back-office",
            "Filtrer le sommaire",
        )
    } else {
        (
            "Help — Hub de RTK Community",
            "/aide",
            "Français",
            "Back to the back-office",
            "Filter contents",
        )
    };
    format!(
        r#"<!doctype html><html lang="{lang}"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{title}</title>
<script>try {{ const t = localStorage.getItem('rtkc.theme'); if (t === 'light' || t === 'dark') document.documentElement.dataset.theme = t; }} catch (e) {{}}</script>
<style>
:root {{ --bg:#f4f4f1; --card:#fcfcfb; --ink:#0b0b0b; --muted:#6e6c66; --line:rgba(11,11,11,.13); --link:#1c5cab; --code:#efeee9; }}
@media (prefers-color-scheme: dark) {{ :root:not([data-theme=light]) {{ color-scheme: dark; --bg:#0d0d0d; --card:#1a1a19; --ink:#f0efec; --muted:#9c9a92; --line:rgba(255,255,255,.13); --link:#86b6ef; --code:#262624; }} }}
:root[data-theme=dark] {{ color-scheme: dark; --bg:#0d0d0d; --card:#1a1a19; --ink:#f0efec; --muted:#9c9a92; --line:rgba(255,255,255,.13); --link:#86b6ef; --code:#262624; }}
* {{ box-sizing: border-box; }}
body {{ margin:0; font:15px/1.6 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif; background:var(--bg); color:var(--ink); }}
header {{ position:sticky; top:0; display:flex; gap:12px; align-items:center; padding:10px 18px; background:var(--card); border-bottom:1px solid var(--line); z-index:2; }}
header b {{ flex:1; }} header a {{ color:var(--link); text-decoration:none; }}
.wrap {{ display:grid; grid-template-columns: 270px minmax(0,1fr); gap:28px; max-width:1200px; margin:0 auto; padding:18px; }}
nav {{ position:sticky; top:62px; align-self:start; max-height:calc(100vh - 80px); overflow:auto; display:flex; flex-direction:column; gap:2px; }}
nav a {{ color:var(--ink); text-decoration:none; padding:4px 8px; border-radius:6px; font-size:14px; }}
nav a:hover, nav a.on {{ background:var(--code); }}
nav input {{ margin:0 0 8px; padding:6px 8px; border:1px solid var(--line); border-radius:6px; background:var(--card); color:var(--ink); font:inherit; }}
main {{ min-width:0; }} main a {{ color:var(--link); }}
h1 {{ font-size:1.7rem; margin-top:0; }} h2 {{ margin-top:2.2rem; padding-top:.6rem; border-top:1px solid var(--line); }}
code {{ background:var(--code); padding:1px 5px; border-radius:4px; font-size:.92em; }}
pre {{ background:var(--code); padding:12px; border-radius:8px; overflow:auto; }} pre code {{ padding:0; background:none; }}
table {{ border-collapse:collapse; width:100%; margin:10px 0; font-size:14px; }}
th, td {{ border:1px solid var(--line); padding:6px 8px; text-align:left; vertical-align:top; }}
th {{ background:var(--code); }}
@media (max-width: 800px) {{ .wrap {{ grid-template-columns:1fr; }} nav {{ position:static; max-height:none; }} }}
@media print {{ header, nav {{ display:none; }} .wrap {{ display:block; }} }}
</style></head><body>
<header><b>Hub de RTK Community</b><a href="{other}">{other_label}</a><a href="/">{back}</a></header>
<div class="wrap"><nav><input type="search" placeholder="{search}" oninput="const q=this.value.toLowerCase();document.querySelectorAll('nav a').forEach(a=>a.hidden=q&&!a.textContent.toLowerCase().includes(q))">{nav}</nav>
<main>{body}</main></div>
<script>
const links=[...document.querySelectorAll('nav a')];
const io=new IntersectionObserver((es)=>es.forEach(e=>{{ if(e.isIntersecting){{ links.forEach(l=>l.classList.toggle('on', l.getAttribute('href')==='#'+e.target.id)); }} }}),{{rootMargin:'-20% 0px -70% 0px'}});
links.forEach(l=>{{ const t=document.getElementById(l.getAttribute('href').slice(1)); if(t) io.observe(t); }});
</script></body></html>"#
    )
}

fn page(fr: bool) -> Response {
    let (f, e) = PAGES.get_or_init(|| {
        let fr_md = format!("{GUIDE_FR}\n\n{FR}");
        (render(&fr_md, "fr"), render(EN, "en"))
    });
    (
        [(header::CACHE_CONTROL, "no-cache")],
        Html(if fr { f.clone() } else { e.clone() }),
    )
        .into_response()
}

pub async fn aide() -> Response {
    page(true)
}

pub async fn help() -> Response {
    page(false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sommaire_et_ancres() {
        for (md, lang) in [(FR, "fr"), (EN, "en")] {
            let t = toc(md);
            assert!(t.len() >= 19, "{lang} : {} sections", t.len());
            // Chaque lien interne du manuel vise une ancre existante.
            let ids: Vec<&str> = md
                .match_indices("<a id=\"")
                .map(|(i, _)| {
                    let rest = &md[i + 7..];
                    &rest[..rest.find('"').unwrap()]
                })
                .collect();
            for (i, _) in md.match_indices("](#") {
                let rest = &md[i + 3..];
                let id = &rest[..rest.find(')').unwrap()];
                assert!(ids.contains(&id), "{lang} : lien #{id} sans ancre");
            }
            let html = render(md, lang);
            assert!(html.contains("<table>") && html.contains("<nav>"));
        }
    }

    #[test]
    fn guide_proprietaire_dans_le_sommaire() {
        let t = toc(GUIDE_FR);
        assert!(t.len() >= 8, "{}", t.len());
        assert!(
            t.iter().any(|(id, _)| id == "guide-connexion"),
            "ancre de connexion absente"
        );
        assert!(
            t.iter().any(|(id, _)| id == "guide-rouge"),
            "ancre service rouge absente"
        );
    }
}
