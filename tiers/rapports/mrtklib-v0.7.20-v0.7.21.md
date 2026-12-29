# Bac à sable : mrtklib v0.7.20 → v0.7.21 (e71ec9f3f24af38b9817aa965d4efd93d9138c6a)

## Sources

82 fichiers changés, 88 ajoutés, 0 retirés.

Changés :

- `CHANGELOG.md`
- `CMakeLists.txt`
- `CMakePresets.json`
- `README.md`
- `apps/convbin/convbin.c`
- `apps/cssr2rtcm3/cssr2rtcm3.c`
- `apps/dumpcssr/dumpcssr.c`
- `apps/mrtk/mrtk_main.c`
- `apps/recvbias/recvbias.c`
- `apps/rnx2rtkp/rnx2rtkp.c`
- `apps/rtkrcv/rtkrcv.c`
- `apps/rtkrcv/vt.c`
- `apps/rtkrcv/vt.h`
- `apps/ssr2obs/ssr2obs.c`
- `apps/ssr2osr/ssr2osr.c`
- `conf/b2b/ppp_bds_b2b.toml`
- `conf/b2b/run_bds_b2b.toml`
- `conf/has/ppp_gal_has.toml`
- `conf/has/run_gal_has.toml`
- `conf/igs/rnx2rtkp_iflc_fallback.toml`
- `conf/igs/rnx2rtkp_igspppar.toml`
- `conf/igs/rnx2rtkp_igspppar_gps.toml`
- `conf/igs/rnx2rtkp_igspppar_gps_recvbias.toml`
- `conf/igs/rnx2rtkp_igspppar_gps_unbias.toml`
- `conf/igs/rnx2rtkp_igsrts.toml`
- `conf/igs/rnx2rtkp_ppp.toml`
- `conf/pvs/ppp_southpan_pvs.toml`
- `conf/pvs/run_southpan_pvs.toml`
- `docs/getting-started/browser.md`
- `include/mrtklib/mrtk_bias_sinex.h`
- `include/mrtklib/mrtk_const.h`
- `include/mrtklib/mrtk_context.h`
- `include/mrtklib/mrtk_foundation.h`
- `include/mrtklib/mrtk_has.h`
- `include/mrtklib/mrtk_nav.h`
- `include/mrtklib/mrtk_opt.h`
- `include/mrtklib/mrtk_postpos.h`
- `include/mrtklib/mrtk_ppp.h`
- `include/mrtklib/mrtk_rcvraw.h`
- `include/mrtklib/mrtk_rtksvr.h`
- `include/mrtklib/mrtk_sbas.h`
- `include/mrtklib/mrtk_sol.h`
- `include/mrtklib/mrtk_sys.h`
- `include/mrtklib/mrtk_trace.h`
- `packaging/wasm/THIRD_PARTY_NOTICES.txt`
- `src/core/mrtk_context.c`
- `src/core/mrtk_mat.c`
- `src/core/mrtk_sys.c`
- `src/core/mrtk_trace.c`
- `src/data/mrtk_bias_sinex.c`
- `src/data/mrtk_convrnx.c`
- `src/data/mrtk_peph.c`
- `src/data/mrtk_rcvraw.c`
- `src/data/mrtk_rinex.c`
- `src/data/mrtk_sbas.c`
- `src/data/rcv/mrtk_rcv_javad.c`
- `src/data/rcv/mrtk_rcv_rt17.c`
- `src/data/rcv/mrtk_rcv_septentrio.c`
- `src/has/mrtk_has.c`
- `src/madoca/mrtk_madoca.c`
- `src/madoca/mrtk_madoca_local_comb.c`
- `src/models/mrtk_geoid.c`
- `src/pos/mrtk_lambda.c`
- `src/pos/mrtk_opt.c`
- `src/pos/mrtk_postpos.c`
- `src/pos/mrtk_ppp.c`
- `src/pos/mrtk_rtkpos.c`
- `src/pos/mrtk_vrs.c`
- `src/stream/mrtk_rtksvr.c`
- `src/stream/mrtk_stream.c`
- `tests/data/datasets.cmake`
- `tests/data/g5p3_296u/b2b_g5p3.toml.in`
- `tests/data/g5p3_296u/pvs_g5p3.toml.in`
- `tests/data/has/has_g5p3.toml.in`
- `tests/data/southpan/README.md`
- `tests/utest/t_lambda.c`
- `tests/utest/t_matrix.c`
- `tests/utest/t_rinex4.c`
- `tests/utest/t_rinex_glo305.c`
- `tests/utest/t_sigcfg_decode.c`
- `tests/utest/utest_has_mt1.c`
- `tests/utest/utest_pvs.c`

Ajoutés :

- `apps/rtkrcv/rcvcmd.c`
- `apps/rtkrcv/rcvcmd.h`
- `apps/rtkrcv/rcvevent.c`
- `apps/rtkrcv/rcvevent.h`
- `apps/sim/sim.c`
- `apps/sim/sim.h`
- `apps/sim/sim_config.c`
- `apps/sim/sim_events.c`
- `apps/sim/sim_gen.c`
- `apps/sim/sim_gmf.c`
- `apps/sim/sim_model.c`
- `apps/sim/sim_rng.c`
- `apps/sim/sim_series.c`
- `apps/sim/sim_sha256.c`
- `apps/sim/sim_truth.c`
- `cmake/MrtkPackage.cmake`
- `cmake/mrtklibBlas.cmake`
- `cmake/mrtklibConfig.cmake.in`
- `conf/igs/rnx2rtkp_iflc_glonass.toml`
- `include/mrtklib/mrtk_build_config.h.in`
- `src/core/mrtk_cb_settime.c`
- `src/core/mrtk_cb_settspan.c`
- `src/core/mrtk_cb_showmsg.c`
- `src/has/mrtk_has_bnc.c`
- `tests/cmake/igs_3034_antenna.toml`
- `tests/cmake/igs_iflc_zero_baseline.toml`
- `tests/cmake/sim_tests.cmake`
- `tests/consumer/blas_check/CMakeLists.txt`
- `tests/consumer/blas_check/shims/CMakeLists.txt`
- `tests/consumer/blas_check/shims/shim.c`
- `tests/consumer/consumer_targets.cmake`
- `tests/consumer/consumer_tests.cmake`
- `tests/consumer/fetchcontent/CMakeLists.txt`
- `tests/consumer/package/CMakeLists.txt`
- `tests/consumer/package_rules.cmake`
- `tests/consumer/run_consumer.cmake`
- `tests/consumer/src/abi_dump.cpp`
- `tests/consumer/src/abi_layout.h`
- `tests/consumer/src/abi_mismatch.cpp`
- `tests/consumer/src/abi_probe.c`
- `tests/consumer/src/build_config.cpp`
- `tests/consumer/src/callbacks.cpp`
- `tests/consumer/src/link_check.cpp`
- `tests/consumer/src/matrix_check.cpp`
- `tests/consumer/src/satpos_check.cpp`
- `tests/consumer/subdir/CMakeLists.txt`
- `tests/data/igs_iflc/README.md`
- `tests/data/sim/README.md`
- `tests/data/sim/dataset.toml.in`
- `tests/data/sim/reject/fraction.toml`
- `tests/data/sim/reject/interp_missing.toml`
- `tests/data/sim/reject/interp_schedule.toml`
- `tests/data/sim/reject/interp_unused.toml`
- `tests/data/sim/reject/mapping.toml`
- `tests/data/sim/reject/missing_key.toml`
- `tests/data/sim/reject/negative_sigma.toml`
- `tests/data/sim/reject/nul_element.toml`
- `tests/data/sim/reject/nul_key.toml`
- `tests/data/sim/reject/nul_value.toml`
- `tests/data/sim/reject/real_integer.toml`
- `tests/data/sim/reject/scenario_control.toml`
- `tests/data/sim/reject/unknown_key.toml`
- `tests/data/sim/reject/unknown_parameter.toml`
- `tests/data/sim/reject/unsupported_value.toml`
- `tests/data/sim/reject/unused_key.toml`
- `tests/data/sim/reject/zero_length.toml`
- `tests/data/sim/reject/zero_tau.toml`
- `tests/data/sim/spp_brdc.toml`
- `tests/data/sim/spp_precise.toml`
- `tests/utest/t_correction.c`
- `tests/utest/t_peph_status.c`
- `tests/utest/t_postpos_status.c`
- `tests/utest/t_ppp_gfslip.c`
- `tests/utest/t_rinex_glut.c`
- `tests/utest/t_sim_gmf.c`
- `tests/utest/t_sim_rng.c`
- `tests/utest/utest_bias_incoherent.c`
- `tests/utest/utest_gzip_zlib.c`
- `tests/utest/utest_has_bnc.c`
- `tests/utest/utest_ntripc_request.c`
- `tests/utest/utest_ppp_b2i.c`
- `tests/utest/utest_rcvcmd_events.c`
- `tests/utest/utest_rcvevent.c`
- `tests/utest/utest_rtksvr_lifecycle.c`
- `tests/utest/utest_sta_limit.c`
- `tests/utest/utest_stream_ftp_path.c`
- `tests/utest/utest_trace_sink.c`
- `tests/utest/utest_vt.c`

## Jeux d'essai (données publiques de RTKLIB-EX)

| Jeu | Résultat |
|---|---|
| `j1-seul.pos` | identique (120 époques ; Q5 : 120) |
| `j2-cinematique.pos` | identique (120 époques ; Q1 : 120) |
| `j3-statique.pos` | identique (120 époques ; Q1 : 120) |
| `j4-rtcm3.nav` | identique (186 lignes) |
| `j4-rtcm3.obs` | identique (2345 lignes) |
| `j5-rtcm2.obs` | identique (2973 lignes) |
| `j6-ubx.nav` | identique (162 lignes) |
| `j6-ubx.obs` | identique (2862 lignes) |

**Verdict : IDENTIQUE sur tous les jeux**

## Avec `vbsd` (0810713), v0.7.20 contre v0.7.21, le 29/12/2026

Données simulées, Ubuntu 24.04 ; les deux arbres reconstruits en entier. L'image Docker n'a pas été construite.

| Épreuve | v0.7.20 | v0.7.21 |
|---|---|---|
| Recette d'avant, telle quelle | construit | **échoue** à l'édition de liens (`gzclose`) : il faut `-lz` |
| Essais de l'auteur (`make all test`, décodeur RTKLIB-EX 2.5.0) | tous passent | tous passent, mêmes sorties |
| Les mêmes sous ASan et UBSan | 0 rapport | 0 rapport |
| Station virtuelle, 9 couples (5 à 57 km, calme et agité), `vbsd` d'origine et avec le correctif de troposphère | référence | 18 fichiers sur 18 identiques au bit près, hors en-tête |
| Second rover (`mrtk post`), 27 passages de 3 600 époques | référence | 27 sur 27 identiques, hors en-tête |
| `vbsd` en marche, RTCM sur 127.0.0.1, deux passages de 900 s | référence | 1 763 et 1 769 messages MSM, tous identiques |

- Définitions de compilation : celles du Makefile de `vbsd` (`MRTK_DEFS`) sont acceptées par le contrôle
  de l'auteur (`mrtk_build_config.h`) ; ce contrôle ne tourne pas dans la construction de `vbsd`.
- Structures agrandies (octets) : `nav_t` 7 280 360 à 7 280 368, `ssat_t` 736 à 856, `rtk_t` 261 536 à
  288 056, `rtksvr_t` 53 535 640 à 53 562 224, `mrtk_ctx_t` 304 à 312 ; `obsd_t` et `eph_t` inchangées.
  Tout programme lié à MRTKLIB se reconstruit donc en entier.
