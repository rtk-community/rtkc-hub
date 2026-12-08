//! Table des scalaires que `<str as Debug>::fmt` échappe en `\u{…}` (Rust de la chaîne d'outils
//! du hub), pour src/str_debug_table.h :
//!     cd tools/debug_str && cargo run -q --release --offline > ../../src/str_debug_table.h
//! Vérifié : l'échappement ne dépend pas de la position du caractère dans la chaîne.
fn main() {
    let esc = |c: char| format!("{:?}", c.to_string()) != format!("\"{c}\"");
    let mut out = Vec::new();
    let mut start: Option<u32> = None;
    for c in 0..=0x11_0000u32 {
        let e = char::from_u32(c).map(|ch| esc(ch) && !matches!(ch, '\0' | '\t' | '\r' | '\n' | '"' | '\\'));
        match (start, e == Some(true)) {
            (None, true) => start = Some(c),
            (Some(s), false) if char::from_u32(c).is_some() || c == 0x11_0000 => {
                out.push((s, c - 1));
                start = None;
            }
            _ => {}
        }
    }
    println!("/* SPDX-License-Identifier: AGPL-3.0-or-later");
    println!(" * Copyright (C) 2024-2026 RTK Community */");
    println!("/* Produit par tools/debug_str : NE PAS MODIFIER À LA MAIN.");
    println!(" * Intervalles de scalaires échappés en \\u{{…}} par <str as Debug>::fmt (hors \\0 \\t \\r \\n \\\" \\\\). */");
    println!("static const uint32_t STR_DEBUG_ESC[][2] = {{");
    for (a, b) in &out {
        println!("\t{{0x{a:X}, 0x{b:X}}},");
    }
    println!("}};");
}
