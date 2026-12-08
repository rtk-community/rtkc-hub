//! Oracle du rendu Markdown du hub C (`src/markdown.c`, routes `/aide` et `/help`).
//!
//! Le hub Rust (`crates/hub/src/api/help.rs`, non modifiable ici) rend le manuel avec
//! `pulldown_cmark::html::push_html(Parser::new_ext(md, Options::ENABLE_TABLES))`. Cet oracle
//! appelle exactement la même bibliothèque, à la même version (Cargo.lock tiré du Cargo.lock
//! racine), avec les mêmes options :
//!
//!   hub-markdown-oracle render < doc.md            → HTML sur la sortie standard
//!   hub-markdown-oracle batch ENTRÉE SORTIE        → lot de documents (voir `batch`)
//!   hub-markdown-oracle pages DOSSIER_MANUEL SORTIE → SORTIE/aide.html et SORTIE/help.html :
//!                                                    pages complètes, gabarit recopié de help.rs
//!   hub-markdown-oracle fold                       → table de repliement de casse d'unicase
//!                                                    (étiquettes de liens), pour src/md_tables.h

use pulldown_cmark::{html, Options, Parser};
use std::io::{Read, Write};

fn md_html(md: &str) -> String {
    let mut body = String::new();
    html::push_html(&mut body, Parser::new_ext(md, Options::ENABLE_TABLES));
    body
}

// ---- Recopie de crates/hub/src/api/help.rs (toc, esc, render, page) : à garder identique. ----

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

// ---- Fin de la recopie. ----

fn read(path: &std::path::Path) -> String {
    std::fs::read_to_string(path).unwrap_or_else(|e| panic!("{} : {e}", path.display()))
}

/// Lot : ENTRÉE est une suite de documents, chacun précédé de sa longueur (u32 petit-boutiste) ;
/// SORTIE reçoit, dans le même ordre et sous la même forme, le HTML de chacun. Un document qui
/// n'est pas de l'UTF-8 valide (inatteignable dans le hub : `&str`) arrête l'oracle.
fn batch(inp: &str, out: &str) {
    let data = std::fs::read(inp).expect("lecture du lot");
    let mut res = Vec::with_capacity(data.len() * 2);
    let mut i = 0;
    while i < data.len() {
        let n = u32::from_le_bytes(data[i..i + 4].try_into().unwrap()) as usize;
        i += 4;
        let doc = std::str::from_utf8(&data[i..i + n]).expect("document en UTF-8 invalide");
        i += n;
        let h = md_html(doc);
        res.extend_from_slice(&(h.len() as u32).to_le_bytes());
        res.extend_from_slice(h.as_bytes());
    }
    std::fs::write(out, res).expect("écriture du lot");
}

/// Table de repliement d'unicase : une ligne « XXXX YYYY [ZZZZ…] » (hexadécimal) par caractère
/// dont le repliement diffère de lui-même. UniCase compare deux étiquettes par l'égalité de leurs
/// suites de caractères repliés (Ascii : minuscules ASCII, qui coïncident avec ce repliement).
fn fold() {
    let mut o = std::io::BufWriter::new(std::io::stdout());
    for cp in 0..=0x10FFFFu32 {
        let Some(c) = char::from_u32(cp) else { continue };
        let s = c.to_string();
        let f = unicase::UniCase::unicode(s.as_str()).to_folded_case();
        if f != s {
            write!(o, "{cp:04X}").unwrap();
            for d in f.chars() {
                write!(o, " {:04X}", d as u32).unwrap();
            }
            writeln!(o).unwrap();
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("render") => {
            let mut md = String::new();
            std::io::stdin().read_to_string(&mut md).expect("entrée en UTF-8");
            std::io::stdout().write_all(md_html(&md).as_bytes()).unwrap();
        }
        Some("batch") if args.len() == 4 => batch(&args[2], &args[3]),
        Some("pages") if args.len() == 4 => {
            let dir = std::path::Path::new(&args[2]);
            let out = std::path::Path::new(&args[3]);
            let fr = read(&dir.join("fr/manuel.md"));
            let guide = read(&dir.join("fr/guide-proprietaire.md"));
            let en = read(&dir.join("en/manual.md"));
            // help.rs : PAGES.get_or_init
            let fr_md = format!("{guide}\n\n{fr}");
            std::fs::write(out.join("aide.html"), render(&fr_md, "fr")).unwrap();
            std::fs::write(out.join("help.html"), render(&en, "en")).unwrap();
            // Corps seuls (diagnostic) : les trois documents réels rendus un à un.
            std::fs::write(out.join("guide-proprietaire.html"), md_html(&guide)).unwrap();
            std::fs::write(out.join("manuel.html"), md_html(&fr)).unwrap();
            std::fs::write(out.join("manual.html"), md_html(&en)).unwrap();
        }
        Some("fold") => fold(),
        _ => {
            eprintln!("usage : hub-markdown-oracle render | batch ENTRÉE SORTIE | pages DOSSIER SORTIE | fold");
            std::process::exit(2);
        }
    }
}
