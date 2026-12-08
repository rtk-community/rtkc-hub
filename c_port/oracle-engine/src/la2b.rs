//! Algèbre linéaire, lot 2b : `Cholesky::inverse` et `symmetric_eigenvalues` (nalgebra 0.33.3).
//! Une panique de nalgebra est écrite `ERREUR` (C : GC_ERR_ARG).

use crate::la::{put_in, put_out, rand_mat, spd};
use crate::tok::{Corpus, Rng, W};
use nalgebra::DMatrix;
use std::io::Write;

fn sym_case(g: &mut Rng, n: usize, t: u64) -> DMatrix<f64> {
    match t % 12 {
        0 | 1 | 2 => {
            let a = rand_mat(g, n, n, false);
            (&a + a.transpose()) * 0.5
        }
        3 | 4 => spd(g, n),
        5 => DMatrix::from_diagonal(&rand_mat(g, n, 1, false).column(0).into_owned()),
        6 => DMatrix::identity(n, n) * g.f64_in(10.0),
        7 => DMatrix::zeros(n, n),
        8 => {
            // non symétrique : seul le triangle inférieur est lu
            rand_mat(g, n, n, false)
        }
        9 => {
            let a = rand_mat(g, n, n, false);
            (&a + a.transpose()) * *g.pick(&[1e-300, 1e300, 1e-160, 1e160, 5e-324])
        }
        10 => {
            // valeurs propres répétées : blocs identiques
            let mut a = DMatrix::zeros(n, n);
            let v = g.f64_in(3.0);
            for i in 0..n {
                a[(i, i)] = if i % 2 == 0 { v } else { -v };
                if i + 1 < n && g.below(2) == 0 {
                    a[(i + 1, i)] = 1e-9;
                    a[(i, i + 1)] = 1e-9;
                }
            }
            a
        }
        _ => {
            let mut a = rand_mat(g, n, n, true);
            a = (&a + a.transpose()) * 0.5;
            a
        }
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x11A2_B000);
    // Cholesky::inverse
    for n in 0..12usize {
        for t in 0..30 {
            let a = if t % 4 == 3 { rand_mat(&mut g, n, n, true) } else { spd(&mut g, n) };
            let (mut i, mut o) = (W::new(), W::new());
            put_in(&mut i, &a);
            match nalgebra::Cholesky::new(a.clone()) {
                Some(ch) => put_out(&mut o, &ch.inverse()),
                None => {
                    o.none();
                }
            }
            c.case("la_chol_inv", &i, &o);
        }
    }
    // symmetric_eigenvalues
    let prev = std::panic::take_hook();
    std::panic::set_hook(Box::new(|_| {}));
    for n in 0..=14usize {
        let reps = if n <= 4 { 400 } else { 150 };
        for t in 0..reps {
            let a = if n == 0 {
                DMatrix::zeros(0, 0)
            } else if t % 50 == 49 {
                rand_mat(&mut g, n, n + 1, false)
            } else {
                sym_case(&mut g, n, t)
            };
            let (mut i, mut o) = (W::new(), W::new());
            put_in(&mut i, &a);
            let r = std::panic::catch_unwind(|| a.symmetric_eigenvalues());
            match r {
                Ok(v) => put_out(&mut o, &DMatrix::from_column_slice(v.len(), 1, v.as_slice())),
                Err(_) => {
                    o.t("ERREUR");
                }
            }
            c.case("la_symeig", &i, &o);
        }
    }
    std::panic::set_hook(prev);
}
