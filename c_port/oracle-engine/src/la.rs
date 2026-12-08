//! Algèbre linéaire : cas de parité pour c_port/include/c_port/linalg.h (nalgebra 0.33.3).
//! Matrice : `r c` puis r × c flottants par colonnes. Sorties en `fc` (seul le caractère NaN
//! d'un NaN calculé compte, tolérance documentée).

use crate::tok::{Corpus, Rng, W};
use nalgebra::{DMatrix, DVector, Matrix2, Matrix3, Matrix4, Vector2, Vector3, Vector4};
use std::io::Write;

pub fn put_in(w: &mut W, m: &DMatrix<f64>) {
    w.t(m.nrows()).t(m.ncols());
    for v in m.iter() {
        w.f(*v);
    }
}
pub fn put_out(w: &mut W, m: &DMatrix<f64>) {
    w.t(m.nrows()).t(m.ncols());
    for v in m.iter() {
        w.fc(*v);
    }
}

/// Valeur « ordinaire » (échelles variées) ou, rarement, spéciale.
fn val(g: &mut Rng, special: bool) -> f64 {
    if special && g.below(40) == 0 {
        *g.pick(&[0.0, -0.0, f64::INFINITY, f64::NEG_INFINITY, f64::NAN, 1e300, -1e-300, 5e-324])
    } else {
        match g.below(6) {
            0 => g.range_i(-5, 5) as f64,
            1 => 0.0,
            2 => g.f64_in(1.0) * 10f64.powi(g.range_i(-8, 8) as i32),
            _ => g.f64_in(10.0),
        }
    }
}

pub fn rand_mat(g: &mut Rng, r: usize, c: usize, special: bool) -> DMatrix<f64> {
    DMatrix::from_fn(r, c, |_, _| val(g, special))
}

/// Matrice symétrique définie positive B Bᵀ s + d I.
pub fn spd(g: &mut Rng, n: usize) -> DMatrix<f64> {
    let b = DMatrix::from_fn(n, n, |_, _| g.f64_in(1.0));
    let s = 10f64.powi(g.range_i(-4, 4) as i32);
    &b * b.transpose() * s + DMatrix::identity(n, n) * (s * 0.01)
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x11A1_6E00);
    // Produits (dont les grands, noyau matrixmultiply, et k > 256 : plusieurs blocs KC).
    let mut shapes: Vec<(usize, usize, usize)> = Vec::new();
    for m in 0..9 {
        for k in 0..9 {
            for n in 0..9 {
                shapes.push((m, k, n));
            }
        }
    }
    for _ in 0..300 {
        shapes.push((g.range_i(1, 40) as usize, g.range_i(1, 40) as usize, g.range_i(1, 40) as usize));
    }
    shapes.extend([(6, 6, 6), (7, 300, 9), (9, 513, 6), (20, 256, 20), (6, 257, 6), (64, 70, 65)]);
    for (m, k, n) in shapes {
        let special = g.below(4) == 0;
        let a = rand_mat(&mut g, m, k, special);
        let b = rand_mat(&mut g, k, n, special);
        let (mut i, mut o) = (W::new(), W::new());
        put_in(&mut i, &a);
        put_in(&mut i, &b);
        put_out(&mut o, &(&a * &b));
        c.case("la_mul", &i, &o);
        // aᵀ b (tr_mul) avec a de même nombre de lignes que b
        let a2 = rand_mat(&mut g, k, m, special);
        let (mut i, mut o) = (W::new(), W::new());
        put_in(&mut i, &a2);
        put_in(&mut i, &b);
        put_out(&mut o, &a2.tr_mul(&b));
        c.case("la_tr_mul", &i, &o);
    }
    // Produit scalaire dynamique et statique.
    for n in 0..60usize {
        for _ in 0..20 {
            let x = DVector::from_fn(n, |_, _| val(&mut g, true));
            let y = DVector::from_fn(n, |_, _| val(&mut g, true));
            let (mut i, mut o) = (W::new(), W::new());
            i.t(n);
            x.iter().for_each(|v| {
                i.f(*v);
            });
            y.iter().for_each(|v| {
                i.f(*v);
            });
            o.fc(x.dot(&y));
            c.case("la_dot", &i, &o);
        }
    }
    for _ in 0..300 {
        let v: Vec<f64> = (0..8).map(|_| val(&mut g, true)).collect();
        let (mut i, mut o) = (W::new(), W::new());
        v.iter().for_each(|x| {
            i.f(*x);
        });
        o.fc(Vector2::new(v[0], v[1]).dot(&Vector2::new(v[4], v[5])));
        o.fc(Vector3::new(v[0], v[1], v[2]).dot(&Vector3::new(v[4], v[5], v[6])));
        o.fc(Vector4::new(v[0], v[1], v[2], v[3]).dot(&Vector4::new(v[4], v[5], v[6], v[7])));
        c.case("la_dot_static", &i, &o);
    }
    // Terme à terme et construction.
    for _ in 0..300 {
        let (r, cc) = (g.below(7) as usize, g.below(7) as usize);
        let a = rand_mat(&mut g, r, cc, true);
        let b = rand_mat(&mut g, r, cc, true);
        let s = val(&mut g, true);
        let (mut i, mut o) = (W::new(), W::new());
        put_in(&mut i, &a);
        put_in(&mut i, &b);
        i.f(s);
        put_out(&mut o, &a.transpose());
        put_out(&mut o, &(&a + &b));
        put_out(&mut o, &(&a - &b));
        put_out(&mut o, &(&a * s));
        put_out(&mut o, &(&a / s));
        put_out(&mut o, &(-&a));
        put_out(&mut o, &DMatrix::<f64>::identity(r, cc));
        let rs: Vec<f64> = a.iter().copied().collect();
        put_out(&mut o, &DMatrix::from_row_slice(cc, r, &rs));
        let d = DVector::from_fn(r, |k, _| rs.get(k).copied().unwrap_or(1.5));
        put_out(&mut o, &DMatrix::from_diagonal(&d));
        c.case("la_elem", &i, &o);
    }
    // Inverse.
    for n in 0..10usize {
        for t in 0..60 {
            let a = match t % 6 {
                0 => spd(&mut g, n),
                1 => {
                    // singulière : deux colonnes égales
                    let mut a = rand_mat(&mut g, n, n, false);
                    if n >= 2 {
                        let c0 = a.column(0).clone_owned();
                        a.set_column(n - 1, &c0);
                    }
                    a
                }
                2 => rand_mat(&mut g, n, n, true),
                3 => DMatrix::from_fn(n, n, |i, j| if i == j { val(&mut g, false) } else { 0.0 }),
                _ => rand_mat(&mut g, n, n, false),
            };
            let (mut i, mut o) = (W::new(), W::new());
            put_in(&mut i, &a);
            match a.clone().try_inverse() {
                Some(inv) => put_out(&mut o, &inv),
                None => {
                    o.none();
                }
            }
            c.case("la_inverse", &i, &o);
        }
    }
    // Cholesky.
    for n in 0..12usize {
        for t in 0..40 {
            let a = match t % 5 {
                0 | 1 | 2 => spd(&mut g, n),
                3 => rand_mat(&mut g, n, n, true),
                _ => {
                    let mut a = spd(&mut g, n);
                    if n > 0 {
                        let k = g.below(n as u64) as usize;
                        a[(k, k)] = -a[(k, k)];
                    }
                    a
                }
            };
            let nb = g.below(4) as usize;
            let b = rand_mat(&mut g, n, nb, false);
            let (mut i, mut o) = (W::new(), W::new());
            put_in(&mut i, &a);
            put_in(&mut i, &b);
            match nalgebra::Cholesky::new(a.clone()) {
                Some(ch) => {
                    put_out(&mut o, &ch.l_dirty().clone_owned());
                    put_out(&mut o, &ch.l());
                    put_out(&mut o, &ch.solve(&b));
                }
                None => {
                    o.none();
                }
            }
            c.case("la_cholesky", &i, &o);
        }
    }
    // LU.
    for _ in 0..1500 {
        let (r, cc) = if g.below(3) == 0 {
            (g.range_i(0, 8) as usize, g.range_i(0, 8) as usize)
        } else {
            let n = g.range_i(1, 12) as usize;
            (n, n)
        };
        let sp = g.below(5) == 0;
        let mut a = rand_mat(&mut g, r, cc, sp);
        if r == cc && r >= 2 && g.below(5) == 0 {
            let c0 = a.column(0).clone_owned();
            a.set_column(1, &(c0 * 2.0));
        }
        let nb = g.range_i(1, 3) as usize;
        let b = rand_mat(&mut g, r, nb, false);
        let (mut i, mut o) = (W::new(), W::new());
        put_in(&mut i, &a);
        put_in(&mut i, &b);
        let lu = a.clone().lu();
        let (l, u) = (lu.l(), lu.u());
        put_out(&mut o, &l);
        put_out(&mut o, &u);
        let mut pm = DMatrix::<f64>::identity(r, r);
        lu.p().permute_rows(&mut pm);
        put_out(&mut o, &pm);
        if r == cc && r > 0 {
            match lu.solve(&b) {
                Some(x) => put_out(&mut o, &x),
                None => {
                    o.none();
                }
            }
        }
        c.case("la_lu", &i, &o);
    }
    // SVD (svd(true, true) puis solve).
    for t in 0..2500 {
        let (r, cc) = (g.range_i(1, 12) as usize, g.range_i(1, 12) as usize);
        let mut a = rand_mat(&mut g, r, cc, false);
        if t % 7 == 0 && cc >= 2 {
            let c0 = a.column(0).clone_owned();
            a.set_column(cc - 1, &(c0 * 3.0));
        }
        if t % 11 == 0 {
            a = a * 1e-12;
        }
        if t % 13 == 0 {
            // forme d'une matrice de conception SPP : vecteurs unitaires et colonne d'horloge
            a = DMatrix::from_fn(r, cc, |i, j| {
                if j + 1 == cc {
                    1.0
                } else {
                    ((i * 7 + j * 3) as f64 * 0.37).sin()
                }
            });
        }
        let b = rand_mat(&mut g, r, 1, false);
        let (mut i, mut o) = (W::new(), W::new());
        put_in(&mut i, &a);
        put_in(&mut i, &b);
        let svd = a.clone().svd(true, true);
        let svals = svd.singular_values.clone();
        let distinct = (1..svals.len()).all(|k| svals[k] != svals[k - 1]);
        if !distinct {
            continue; // ordre des valeurs égales : écart documenté
        }
        put_out(&mut o, &svd.u.clone().unwrap());
        put_out(&mut o, &svd.v_t.clone().unwrap());
        for v in svals.iter() {
            o.fc(*v);
        }
        match svd.solve(&b, 1e-8) {
            Ok(x) => put_out(&mut o, &x),
            Err(_) => {
                o.none();
            }
        }
        c.case("la_svd", &i, &o);
    }
    // Statiques (hybrid) : Matrix3::try_inverse et produits 3×3 par la même voie que DMatrix.
    for _ in 0..500 {
        let m = Matrix3::from_fn(|_, _| val(&mut g, true));
        let (mut i, mut o) = (W::new(), W::new());
        m.iter().for_each(|v| {
            i.f(*v);
        });
        match m.try_inverse() {
            Some(x) => x.iter().for_each(|v| {
                o.fc(*v);
            }),
            None => {
                o.none();
            }
        }
        let v = Vector3::new(m[(0, 0)], m[(1, 1)], m[(2, 2)]);
        (m * v).iter().for_each(|x| {
            o.fc(*x);
        });
        (m * m).iter().for_each(|x| {
            o.fc(*x);
        });
        c.case("la_m3", &i, &o);
        let m2 = Matrix2::new(m[(0, 0)], m[(0, 1)], m[(1, 0)], m[(1, 1)]);
        let m4 = Matrix4::from_fn(|r, cc| m[(r % 3, cc % 3)] + (r * 4 + cc) as f64);
        let (mut i, mut o) = (W::new(), W::new());
        m2.iter().for_each(|v| {
            i.f(*v);
        });
        m4.iter().for_each(|v| {
            i.f(*v);
        });
        match m2.try_inverse() {
            Some(x) => x.iter().for_each(|v| {
                o.fc(*v);
            }),
            None => {
                o.none();
            }
        }
        match m4.try_inverse() {
            Some(x) => x.iter().for_each(|v| {
                o.fc(*v);
            }),
            None => {
                o.none();
            }
        }
        c.case("la_m24", &i, &o);
    }
    // powi
    for _ in 0..3000 {
        let x = g.f64_any();
        let n = g.range_i(-6, 6) as i32;
        let (mut i, mut o) = (W::new(), W::new());
        i.f(x).t(n);
        o.fc(x.powi(n));
        c.case("powi", &i, &o);
    }
}
