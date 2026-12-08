//! Outil d'exploitation en ligne de commande (dans le conteneur back-office) :
//!
//!   hubctl migrate                         applique les migrations
//!   hubctl user add <nom> <rôle> [mdp]     crée un compte (rôle : admin, operator, owner, viewer)
//!   hubctl user passwd <nom> <mdp>         change un mot de passe
//!   hubctl user totp-off <nom>             retire la double authentification (téléphone perdu)
//!   hubctl reset-password <nom> [--generer] mot de passe oublié : nouveau mot de passe demandé
//!                                          sans écho (ou généré et affiché une fois), sessions
//!                                          du compte déconnectées
//!   hubctl caster-sync                     régénère sourcetable.dat / source.auth et recharge le caster
//!   hubctl purge                           purge les séries au-delà de la rétention
//!   hubctl check                           vérifie base de données et caster
//!   hubctl failover-status                 lit le rapport local, sans base de données
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use rtkc_hub::{auth, castercfg, config, db, mapi::Mapi};

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    let args: Vec<String> = std::env::args().skip(1).collect();
    let a: Vec<&str> = args.iter().map(|s| s.as_str()).collect();
    match a.as_slice() {
        ["failover", "status"] if std::env::var_os("FAILOVER_CONTROL_SOCKET").is_some() => {
            println!(
                "{}",
                serde_json::to_string_pretty(
                    &rtkc_hub::failover_control::request("status", None).await?
                )?
            );
            return Ok(());
        }
        ["failover", command @ ("promote" | "rejoin"), generation] => {
            println!(
                "{}",
                serde_json::to_string_pretty(
                    &rtkc_hub::failover_control::request(command, Some(generation.parse()?))
                        .await?
                )?
            );
            return Ok(());
        }
        ["failover", "status"] => {}
        ["failover", ..] => anyhow::bail!(
            "usage: hubctl failover status | promote <generation> | rejoin <generation>"
        ),
        _ => {}
    }
    if a.as_slice() == ["failover-status"] || a.as_slice() == ["failover", "status"] {
        println!(
            "{}",
            serde_json::to_string_pretty(&rtkc_hub::redundancy::configured_status())?
        );
        return Ok(());
    }
    let cfg = config::Config::from_env()?;
    let pool = db::connect(&cfg.database_url, 2).await?;
    let mapi = Mapi::new(
        &cfg.caster_host,
        cfg.caster_adm_port,
        &cfg.mapi_user,
        &cfg.mapi_password,
    )?;
    match a.as_slice() {
        ["migrate"] => {
            db::migrate(&pool).await?;
            println!("migrations appliquées");
        }
        ["user", "add", name, role, rest @ ..] => {
            let role = auth::Role::parse(role).ok_or_else(|| anyhow::anyhow!("rôle inconnu"))?;
            let pw = rest
                .first()
                .map(|s| s.to_string())
                .unwrap_or_else(|| auth::random_token(16));
            sqlx::query("INSERT INTO users (username, password_hash, role) VALUES ($1, $2, $3)")
                .bind(name)
                .bind(auth::hash_password(&pw)?)
                .bind(role.as_str())
                .execute(&pool)
                .await?;
            println!(
                "compte {name} ({}) créé, mot de passe : {pw}",
                role.as_str()
            );
        }
        ["user", "passwd", name, pw] => {
            rtkc_hub::securite::reset_password_local(&pool, &cfg, name, pw).await?;
            println!("mot de passe de {name} changé ; ses sessions sont déconnectées");
        }
        ["reset-password", name, rest @ ..] => {
            let generate = rest.contains(&"--generer");
            let (pw, shown) = match (
                generate,
                read_masked("Nouveau mot de passe (10 caractères au moins) : ")?,
            ) {
                (false, Some(p)) => {
                    let again = read_masked("Encore une fois : ")?.unwrap_or_default();
                    anyhow::ensure!(p == again, "les deux saisies diffèrent : rien n'a changé");
                    (p, false)
                }
                _ => (auth::random_token(20), true),
            };
            rtkc_hub::securite::reset_password_local(&pool, &cfg, name, &pw).await?;
            if shown {
                println!("mot de passe de {name} remplacé : {pw}");
                println!(
                    "(affiché une seule fois : notez-le, puis changez-le dans « Mon compte »)"
                );
            } else {
                println!("mot de passe de {name} remplacé");
            }
            println!("toutes les sessions de {name} sont déconnectées ; l'action est journalisée");
        }
        ["user", "totp-off", name] => {
            // Accès à la machine = dernier recours quand le téléphone et les codes de secours sont perdus.
            let id: Option<i64> = sqlx::query_scalar(
                "UPDATE users SET totp_secret = NULL, totp_pending = NULL, totp_enabled_at = NULL, mfa_until = NULL
                  WHERE username = $1 AND kind = 'human' RETURNING id",
            )
            .bind(name)
            .fetch_optional(&pool)
            .await?;
            let id = id.ok_or_else(|| anyhow::anyhow!("compte {name} introuvable"))?;
            sqlx::query("DELETE FROM user_recovery_codes WHERE user_id = $1")
                .bind(id)
                .execute(&pool)
                .await?;
            sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULL, 'totp_reset_hubctl', $1, '{}'::jsonb)")
                .bind(id.to_string())
                .execute(&pool)
                .await?;
            println!("double authentification retirée pour {name}");
        }
        ["caster-sync"] => {
            let changed = castercfg::sync(&pool, &cfg, &mapi).await?;
            if !changed {
                mapi.reload().await?;
            }
            println!("configuration du caster synchronisée (fichiers modifiés : {changed})");
        }
        ["purge"] => println!(
            "{} lignes supprimées",
            db::purge(&pool, cfg.retention_days).await?
        ),
        ["check"] => {
            let users: i64 = sqlx::query_scalar("SELECT count(*) FROM users")
                .fetch_one(&pool)
                .await?;
            println!("base de données : OK ({users} comptes)");
            match mapi.net().await {
                Ok(s) => println!("caster : OK ({} sessions)", s.len()),
                Err(e) => println!("caster : ERREUR {e}"),
            }
        }
        _ => {
            eprintln!("usage : hubctl migrate | user add <nom> <rôle> [mdp] | user passwd <nom> <mdp> | user totp-off <nom> | reset-password <nom> [--generer] | caster-sync | purge | check | failover-status");
            std::process::exit(2);
        }
    }
    Ok(())
}

/// Saisie sans écho sur le terminal ; `None` sans terminal (`docker compose exec -T`, script) :
/// le mot de passe est alors généré.
fn read_masked(prompt: &str) -> anyhow::Result<Option<String>> {
    use std::io::{BufRead, IsTerminal, Write};
    let stdin = std::io::stdin();
    if !stdin.is_terminal() {
        return Ok(None);
    }
    eprint!("{prompt}");
    std::io::stderr().flush()?;
    let fd = libc::STDIN_FILENO;
    // SAFETY : `termios` est une structure C simple, remplie par `tcgetattr` avant tout usage.
    let mut old: libc::termios = unsafe { std::mem::zeroed() };
    // SAFETY : descripteur ouvert (terminal vérifié ci-dessus), pointeur valide.
    let saved = unsafe { libc::tcgetattr(fd, &mut old) } == 0;
    if saved {
        let mut quiet = old;
        quiet.c_lflag &= !libc::ECHO;
        // SAFETY : mêmes arguments, structure copiée.
        unsafe { libc::tcsetattr(fd, libc::TCSANOW, &quiet) };
    }
    let mut line = String::new();
    let r = stdin.lock().read_line(&mut line);
    if saved {
        // SAFETY : rétablit l'état lu plus haut.
        unsafe { libc::tcsetattr(fd, libc::TCSANOW, &old) };
    }
    eprintln!();
    r?;
    let p = line.trim_end_matches(['\r', '\n']).to_string();
    Ok((!p.is_empty()).then_some(p))
}
