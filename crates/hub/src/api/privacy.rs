//! Page publique « Vie privée » (contrat des rovers R10) : ce que le hub garde des rovers, combien
//! de temps, ce qu'il montre, comment effacer, et le responsable du traitement (l'opérateur du hub,
//! `HUB_OPERATOR_NAME`, `HUB_OPERATOR_CONTACT`). Les durées sont celles de la configuration en
//! vigueur, pas un texte figé.

use crate::state::AppState;
use axum::extract::State;
use axum::http::header;
use axum::response::{Html, IntoResponse, Response};

fn esc(s: &str) -> String {
    s.replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
        .replace('"', "&quot;")
}

pub async fn page(State(st): State<AppState>) -> Response {
    let operator = std::env::var("HUB_OPERATOR_NAME")
        .ok()
        .filter(|v| !v.trim().is_empty())
        .map(|v| esc(v.trim()))
        .unwrap_or_else(|| {
            "l’opérateur de ce hub (nom non renseigné : <code>HUB_OPERATOR_NAME</code>)".into()
        });
    let contact = std::env::var("HUB_OPERATOR_CONTACT")
        .ok()
        .filter(|v| !v.trim().is_empty())
        .map(|v| format!(" — contact : {}", esc(v.trim())))
        .unwrap_or_default();
    let track_h: i64 = std::env::var("ROVER_TRACK_HOURS")
        .ok()
        .and_then(|v| v.parse().ok())
        .unwrap_or(24);
    let days = st.cfg.retention_days;
    let body = format!(
        r#"<!DOCTYPE html>
<html lang="fr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Vie privée — Hub de RTK Community</title>
<style>
body {{ font: 16px/1.55 system-ui, sans-serif; max-width: 46rem; margin: 2rem auto; padding: 0 1rem; color: #1d1d1b; }}
h1 {{ font-size: 1.6rem; }} h2 {{ font-size: 1.15rem; margin-top: 1.8rem; }}
table {{ border-collapse: collapse; width: 100%; }} td, th {{ border-bottom: 1px solid #ddd; padding: .45rem .3rem; text-align: left; vertical-align: top; }}
code {{ background: #f2f2ee; padding: 0 .25rem; border-radius: 3px; }}
.mut {{ color: #666; font-size: .9rem; }}
</style></head><body>
<h1>Vie privée des utilisateurs de rovers</h1>
<p>La position d’un rover est celle d’une personne, d’un engin ou d’un chantier. Ce hub n’en garde
que ce qu’il faut pour servir les corrections et protéger le réseau des abus.</p>
<p><b>Responsable du traitement :</b> {operator}{contact}.</p>

<h2>Ce que le hub reçoit</h2>
<p>Les phrases GGA que votre logiciel envoie au caster (indispensables au choix automatique de la
base la plus proche) ; pour l’API, la position d’une demande de conseil et l’identité d’un appareil
que vous avez enregistré.</p>

<h2>Ce qu’il garde, et combien de temps</h2>
<table>
<tr><th>Donnée</th><th>Conservation</th></tr>
<tr><td>Trace des GGA d’une session</td><td>{track_h} h, pour la modération par l’équipe, puis effacée</td></tr>
<tr><td>Dernière position d’une session</td><td>le temps de la session ; arrondie à 0,1° (≈ 10 km) à la fin</td></tr>
<tr><td>Session terminée (début, fin, base servie, volume, logiciel)</td><td>{days} jours, sans position fine</td></tr>
<tr><td>Demande de conseil</td><td>arrondie à 0,1°, sans identifiant</td></tr>
<tr><td>Journal brut déposé pour un calcul PPK (trajectoire)</td><td>24 h avec le résultat, puis effacé ; jamais en base de données</td></tr>
<tr><td>Appareil enregistré</td><td>jusqu’à son effacement</td></tr>
</table>
<p class="mut">Le hub vérifie lui-même, chaque heure, qu’aucune de ces données ne dépasse sa durée ;
un écart déclenche une alerte pour l’opérateur.</p>

<h2>Ce qu’il montre</h2>
<ul>
<li>À vous : votre propre session, sans votre position.</li>
<li>Au propriétaire d’une base : des statistiques agrégées, jamais une session.</li>
<li>Au public : rien sur les rovers. La carte de densité ne montre que des mailles de 0,1° vues par
au moins trois sessions.</li>
</ul>

<h2>Effacement</h2>
<p>Un appareil enregistré peut être effacé à tout moment, par lui-même ou par son propriétaire :
<code>POST /api/v1/rover/devices/{{id}}/erase</code>. L’appareil, ses sessions, ses traces, ses
événements et ses fichiers sont supprimés ; une session en cours est coupée. L’utilisation anonyme
ne laisse rien à effacer au-delà des durées ci-dessus.</p>

<h2>Ce que le hub ne fait pas</h2>
<p>Aucune donnée de rover n’est vendue, partagée ou utilisée à d’autres fins que le service et sa
sécurité. Les journaux techniques ne contiennent ni GGA ni position.</p>
<p class="mut">Hub de RTK Community {version} — contrat des rovers R10.</p>
</body></html>"#,
        version = env!("CARGO_PKG_VERSION"),
    );
    ([(header::CACHE_CONTROL, "public, max-age=300")], Html(body)).into_response()
}
