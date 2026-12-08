/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Produit par c_port/tools/rtcm_rs_tables.py depuis rtcm-rs 0.11.0 : NE PAS MODIFIER. */
#ifndef GC_RTCM_TABLES_H
#define GC_RTCM_TABLES_H

/* clang-format off */
static const gc_rr_sig GC_RR_SIGS[] = {
	{2, 1, 'C'}, /* gps */
	{3, 1, 'P'}, /* gps */
	{4, 1, 'W'}, /* gps */
	{8, 2, 'C'}, /* gps */
	{9, 2, 'P'}, /* gps */
	{10, 2, 'W'}, /* gps */
	{15, 2, 'S'}, /* gps */
	{16, 2, 'L'}, /* gps */
	{17, 2, 'X'}, /* gps */
	{22, 5, 'I'}, /* gps */
	{23, 5, 'Q'}, /* gps */
	{24, 5, 'X'}, /* gps */
	{30, 1, 'S'}, /* gps */
	{31, 1, 'L'}, /* gps */
	{32, 1, 'X'}, /* gps */
	{2, 1, 'C'}, /* glo */
	{3, 1, 'P'}, /* glo */
	{8, 2, 'C'}, /* glo */
	{9, 2, 'P'}, /* glo */
	{2, 1, 'C'}, /* gal */
	{3, 1, 'A'}, /* gal */
	{4, 1, 'B'}, /* gal */
	{5, 1, 'X'}, /* gal */
	{6, 1, 'Z'}, /* gal */
	{8, 6, 'C'}, /* gal */
	{9, 6, 'A'}, /* gal */
	{10, 6, 'B'}, /* gal */
	{11, 6, 'X'}, /* gal */
	{12, 6, 'Z'}, /* gal */
	{14, 7, 'I'}, /* gal */
	{15, 7, 'Q'}, /* gal */
	{16, 7, 'X'}, /* gal */
	{18, 8, 'I'}, /* gal */
	{19, 8, 'Q'}, /* gal */
	{20, 8, 'X'}, /* gal */
	{22, 5, 'I'}, /* gal */
	{23, 5, 'Q'}, /* gal */
	{24, 5, 'X'}, /* gal */
	{2, 1, 'C'}, /* sbas */
	{22, 5, 'I'}, /* sbas */
	{23, 5, 'Q'}, /* sbas */
	{24, 5, 'X'}, /* sbas */
	{2, 1, 'C'}, /* qzss */
	{9, 6, 'S'}, /* qzss */
	{10, 6, 'L'}, /* qzss */
	{11, 6, 'X'}, /* qzss */
	{15, 2, 'S'}, /* qzss */
	{16, 2, 'L'}, /* qzss */
	{17, 2, 'X'}, /* qzss */
	{22, 5, 'I'}, /* qzss */
	{23, 5, 'Q'}, /* qzss */
	{24, 5, 'X'}, /* qzss */
	{30, 1, 'S'}, /* qzss */
	{31, 1, 'L'}, /* qzss */
	{32, 1, 'X'}, /* qzss */
	{2, 2, 'I'}, /* bds */
	{3, 2, 'Q'}, /* bds */
	{4, 2, 'X'}, /* bds */
	{8, 6, 'I'}, /* bds */
	{9, 6, 'Q'}, /* bds */
	{10, 6, 'X'}, /* bds */
	{14, 7, 'I'}, /* bds */
	{15, 7, 'Q'}, /* bds */
	{16, 7, 'X'}, /* bds */
	{22, 5, 'D'}, /* bds */
	{23, 5, 'P'}, /* bds */
	{24, 5, 'X'}, /* bds */
	{25, 7, 'D'}, /* bds */
	{30, 1, 'D'}, /* bds */
	{31, 1, 'P'}, /* bds */
	{32, 1, 'X'}, /* bds */
	{8, 9, 'A'}, /* navic */
	{22, 5, 'A'}, /* navic */
};
static const gc_rr_gnss GC_RR_GNSS[] = {
	{"gps", 0, 15},
	{"glo", 15, 4},
	{"gal", 19, 19},
	{"sbas", 38, 4},
	{"qzss", 42, 13},
	{"bds", 55, 16},
	{"navic", 71, 2},
};

static const gc_rr_field GC_RR_FIELDS[] = {
	{"gnss_satellite_rough_range_mod1ms_ms", GC_CH_FIELD, 183},
	{"gnss_satellite_rough_range_integer_ms", GC_CH_FIELD, 182},
	{"gnss_satellite_rough_range_mod1ms_ms", GC_CH_FIELD, 183},
	{"gnss_satellite_rough_range_integer_ms", GC_CH_FIELD, 182},
	{"glonass_satellite_frequency_channel_number", GC_CH_FIELD, 199},
	{"gnss_satellite_rough_range_mod1ms_ms", GC_CH_FIELD, 183},
	{"gnss_satellite_rough_phaserange_rates_m_s", GC_CH_FIELD, 184},
	{"gnss_satellite_rough_range_integer_ms", GC_CH_FIELD, 182},
	{"reserved_8_4", GC_CH_FIELD, 2},
	{"gnss_satellite_rough_range_mod1ms_ms", GC_CH_FIELD, 183},
	{"gnss_satellite_rough_phaserange_rates_m_s", GC_CH_FIELD, 184},
	{"gps_satellite_id", GC_CH_FIELD, 12},
	{"gps_l1_code_ind", GC_CH_FIELD, 13},
	{"l1_pseudorange_m", GC_CH_FIELD, 14},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 16},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 10},
	{"smoothing_interval_index", GC_CH_FIELD, 11},
	{"satellites", GC_CH_VEC, 320},
	{"gps_satellite_id", GC_CH_FIELD, 12},
	{"gps_l1_code_ind", GC_CH_FIELD, 13},
	{"l1_pseudorange_m", GC_CH_FIELD, 14},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 16},
	{"l1_pseudorange_amb_m", GC_CH_FIELD, 17},
	{"l1_cnr_dbhz", GC_CH_FIELD, 18},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 10},
	{"smoothing_interval_index", GC_CH_FIELD, 11},
	{"satellites", GC_CH_VEC, 323},
	{"gps_satellite_id", GC_CH_FIELD, 12},
	{"gps_l1_code_ind", GC_CH_FIELD, 13},
	{"l1_pseudorange_m", GC_CH_FIELD, 14},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 16},
	{"gps_l2_code_ind", GC_CH_FIELD, 294},
	{"l2_l1_pseudorange_diff_m", GC_CH_FIELD, 19},
	{"l2_phase_l1_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l2_lock_time_index", GC_CH_FIELD, 299},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 10},
	{"smoothing_interval_index", GC_CH_FIELD, 11},
	{"satellites", GC_CH_VEC, 326},
	{"gps_satellite_id", GC_CH_FIELD, 12},
	{"gps_l1_code_ind", GC_CH_FIELD, 13},
	{"l1_pseudorange_m", GC_CH_FIELD, 14},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 16},
	{"l1_pseudorange_amb_m", GC_CH_FIELD, 17},
	{"l1_cnr_dbhz", GC_CH_FIELD, 18},
	{"gps_l2_code_ind", GC_CH_FIELD, 294},
	{"l2_l1_pseudorange_diff_m", GC_CH_FIELD, 19},
	{"l2_phase_l1_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l2_lock_time_index", GC_CH_FIELD, 299},
	{"l2_cnr_dbhz", GC_CH_FIELD, 18},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 10},
	{"smoothing_interval_index", GC_CH_FIELD, 11},
	{"satellites", GC_CH_VEC, 329},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"reserved_24_6", GC_CH_FIELD, 3},
	{"gps_flag", GC_CH_FIELD, 20},
	{"glonass_flag", GC_CH_FIELD, 21},
	{"galileo_flag", GC_CH_FIELD, 22},
	{"reference_station_ind", GC_CH_FIELD, 98},
	{"antenna_ref_point_ecef_x_m", GC_CH_FIELD, 23},
	{"single_receiver_osc_ind", GC_CH_FIELD, 99},
	{"reserved_73_1", GC_CH_FIELD, 0},
	{"antenna_ref_point_ecef_y_m", GC_CH_FIELD, 24},
	{"quarter_cycle_ind", GC_CH_FIELD, 169},
	{"antenna_ref_point_ecef_z_m", GC_CH_FIELD, 25},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"reserved_24_6", GC_CH_FIELD, 3},
	{"gps_flag", GC_CH_FIELD, 20},
	{"glonass_flag", GC_CH_FIELD, 21},
	{"galileo_flag", GC_CH_FIELD, 22},
	{"reference_station_ind", GC_CH_FIELD, 98},
	{"antenna_ref_point_ecef_x_m", GC_CH_FIELD, 23},
	{"single_receiver_osc_ind", GC_CH_FIELD, 99},
	{"reserved_73_1", GC_CH_FIELD, 0},
	{"antenna_ref_point_ecef_y_m", GC_CH_FIELD, 24},
	{"quarter_cycle_ind", GC_CH_FIELD, 169},
	{"antenna_ref_point_ecef_z_m", GC_CH_FIELD, 25},
	{"antenna_height_m", GC_CH_FIELD, 26},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"antenna_descriptor_str", GC_CH_FIELD, 310},
	{"antenna_setup_id", GC_CH_FIELD, 27},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"antenna_descriptor_str", GC_CH_FIELD, 310},
	{"antenna_setup_id", GC_CH_FIELD, 27},
	{"antenna_serial_number_str", GC_CH_FIELD, 310},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"glo_l1_code_ind", GC_CH_FIELD, 293},
	{"glo_satellite_freq_chan_number", GC_CH_FIELD, 30},
	{"l1_pseudorange_m", GC_CH_FIELD, 31},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 299},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_epoch_time_ms", GC_CH_FIELD, 306},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 293},
	{"smoothing_interval_index", GC_CH_FIELD, 295},
	{"satellites", GC_CH_VEC, 336},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"glo_l1_code_ind", GC_CH_FIELD, 293},
	{"glo_satellite_freq_chan_number", GC_CH_FIELD, 30},
	{"l1_pseudorange_m", GC_CH_FIELD, 31},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 299},
	{"l1_pseudorange_amb_m", GC_CH_FIELD, 32},
	{"l1_cnr_dbhz", GC_CH_FIELD, 18},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_epoch_time_ms", GC_CH_FIELD, 306},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 293},
	{"smoothing_interval_index", GC_CH_FIELD, 295},
	{"satellites", GC_CH_VEC, 339},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"glo_l1_code_ind", GC_CH_FIELD, 293},
	{"glo_satellite_freq_chan_number", GC_CH_FIELD, 30},
	{"l1_pseudorange_m", GC_CH_FIELD, 31},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 299},
	{"glo_l2_code_ind", GC_CH_FIELD, 294},
	{"l2_l1_pseudorange_diff_m", GC_CH_FIELD, 19},
	{"l2_phase_l1_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l2_lock_time_index", GC_CH_FIELD, 299},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_epoch_time_ms", GC_CH_FIELD, 306},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 293},
	{"smoothing_interval_index", GC_CH_FIELD, 295},
	{"satellites", GC_CH_VEC, 342},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"glo_l1_code_ind", GC_CH_FIELD, 293},
	{"glo_satellite_freq_chan_number", GC_CH_FIELD, 30},
	{"l1_pseudorange_m", GC_CH_FIELD, 31},
	{"l1_phase_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l1_lock_time_index", GC_CH_FIELD, 299},
	{"l1_pseudorange_amb_m", GC_CH_FIELD, 32},
	{"l1_cnr_dbhz", GC_CH_FIELD, 18},
	{"glo_l2_code_ind", GC_CH_FIELD, 294},
	{"l2_l1_pseudorange_diff_m", GC_CH_FIELD, 19},
	{"l2_phase_l1_pseudorange_diff_m", GC_CH_FIELD, 15},
	{"l2_lock_time_index", GC_CH_FIELD, 299},
	{"l2_cnr_dbhz", GC_CH_FIELD, 18},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_epoch_time_ms", GC_CH_FIELD, 306},
	{"synchronous_gnss_msg_flag", GC_CH_FIELD, 9},
	{"", GC_CH_LEN, 308},
	{"divergence_free_smoothing_flag", GC_CH_FIELD, 293},
	{"smoothing_interval_index", GC_CH_FIELD, 295},
	{"satellites", GC_CH_VEC, 345},
	{"message_id", GC_CH_FIELD, 6},
	{"message_sync_flag", GC_CH_FIELD, 37},
	{"message_transmission_interval_s", GC_CH_FIELD, 38},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"modified_julian_day_number", GC_CH_FIELD, 33},
	{"seconds_of_day_s", GC_CH_FIELD, 34},
	{"", GC_CH_LEN, 35},
	{"leap_seconds_gps_utc_s", GC_CH_FIELD, 36},
	{"message_id_announcements", GC_CH_VEC, 348},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"aux_stations_n", GC_CH_FIELD, 297},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"aux_ma_delta_latitude_deg", GC_CH_FIELD, 39},
	{"aux_ma_delta_longitude_deg", GC_CH_FIELD, 40},
	{"aux_ma_delta_heigth_m", GC_CH_FIELD, 41},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"iono_phase_diff_m", GC_CH_FIELD, 43},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"gps_epoch_time_s", GC_CH_FIELD, 42},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 352},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"geom_phase_diff_m", GC_CH_FIELD, 43},
	{"iode", GC_CH_FIELD, 300},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"gps_epoch_time_s", GC_CH_FIELD, 42},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 355},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"geom_phase_diff_m", GC_CH_FIELD, 43},
	{"iode", GC_CH_FIELD, 300},
	{"iono_phase_diff_m", GC_CH_FIELD, 43},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"gps_epoch_time_s", GC_CH_FIELD, 42},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 358},
	{"gps_satellite_id", GC_CH_FIELD, 12},
	{"gps_week_number", GC_CH_FIELD, 45},
	{"ura_index", GC_CH_FIELD, 46},
	{"code_on_l2_ind", GC_CH_FIELD, 47},
	{"idot_sc_s", GC_CH_FIELD, 48},
	{"iode", GC_CH_FIELD, 44},
	{"toc_s", GC_CH_FIELD, 49},
	{"af2_s_s2", GC_CH_FIELD, 50},
	{"af1_s_s", GC_CH_FIELD, 51},
	{"af0_s", GC_CH_FIELD, 52},
	{"iodc", GC_CH_FIELD, 53},
	{"crs_m", GC_CH_FIELD, 54},
	{"delta_n_sc_s", GC_CH_FIELD, 55},
	{"m0_sc", GC_CH_FIELD, 56},
	{"cuc_rad", GC_CH_FIELD, 57},
	{"eccentricity", GC_CH_FIELD, 58},
	{"cus_rad", GC_CH_FIELD, 59},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 60},
	{"toe_s", GC_CH_FIELD, 61},
	{"cic_rad", GC_CH_FIELD, 62},
	{"omega0_sc", GC_CH_FIELD, 63},
	{"cis_rad", GC_CH_FIELD, 64},
	{"i0_sc", GC_CH_FIELD, 65},
	{"crc_m", GC_CH_FIELD, 66},
	{"omega_sc", GC_CH_FIELD, 67},
	{"omegadot_sc_s", GC_CH_FIELD, 68},
	{"tgd_s", GC_CH_FIELD, 69},
	{"sv_health_ind", GC_CH_FIELD, 70},
	{"l2_p_data_flag", GC_CH_FIELD, 71},
	{"fit_interval_ind", GC_CH_FIELD, 293},
	{"glo_satellite_id", GC_CH_FIELD, 29},
	{"glo_satellite_freq_chan_number", GC_CH_FIELD, 30},
	{"glo_alm_health_flag", GC_CH_FIELD, 293},
	{"glo_alm_health_avail_flag", GC_CH_FIELD, 293},
	{"p1_ind", GC_CH_FIELD, 72},
	{"tk_h", GC_CH_FIELD, 73},
	{"tk_min", GC_CH_FIELD, 74},
	{"tk_s", GC_CH_FIELD, 75},
	{"glo_eph_health_flag", GC_CH_FIELD, 293},
	{"p2_flag", GC_CH_FIELD, 293},
	{"tb_min", GC_CH_FIELD, 76},
	{"xn_first_deriv_km_s", GC_CH_FIELD, 77},
	{"xn_km", GC_CH_FIELD, 78},
	{"xn_second_deriv_km_s2", GC_CH_FIELD, 79},
	{"yn_first_deriv_km_s", GC_CH_FIELD, 80},
	{"yn_km", GC_CH_FIELD, 81},
	{"yn_second_deriv_km_s2", GC_CH_FIELD, 82},
	{"zn_first_deriv_km_s", GC_CH_FIELD, 83},
	{"zn_km", GC_CH_FIELD, 84},
	{"zn_second_deriv_km_s2", GC_CH_FIELD, 85},
	{"p3_flag", GC_CH_FIELD, 293},
	{"gamma_n", GC_CH_FIELD, 86},
	{"glo_m_p_ind", GC_CH_FIELD, 87},
	{"glo_m_3str_ln_flag", GC_CH_FIELD, 293},
	{"tau_n_s", GC_CH_FIELD, 88},
	{"glo_m_delta_tau_n_s", GC_CH_FIELD, 89},
	{"en_d", GC_CH_FIELD, 90},
	{"glo_m_p4_flag", GC_CH_FIELD, 293},
	{"glo_m_ft_ind", GC_CH_FIELD, 91},
	{"glo_m_nt_d", GC_CH_FIELD, 92},
	{"glo_m_m_ind", GC_CH_FIELD, 93},
	{"additional_data_flag", GC_CH_FIELD, 293},
	{"na_d", GC_CH_FIELD, 94},
	{"tau_c_s", GC_CH_FIELD, 95},
	{"glo_m_n4_year", GC_CH_FIELD, 96},
	{"glo_m_tau_gps_s", GC_CH_FIELD, 97},
	{"glo_m_5str_ln_flag", GC_CH_FIELD, 293},
	{"reserved_353_7", GC_CH_FIELD, 4},
	{"source_name_str", GC_CH_FIELD, 309},
	{"target_name_str", GC_CH_FIELD, 309},
	{"system_id", GC_CH_FIELD, 300},
	{"utilized_trans_msg_ind", GC_CH_FIELD, 301},
	{"plate_number", GC_CH_FIELD, 297},
	{"computation_ind", GC_CH_FIELD, 296},
	{"height_ind", GC_CH_FIELD, 294},
	{"phi_v_asec", GC_CH_FIELD, 100},
	{"lambda_v_asec", GC_CH_FIELD, 101},
	{"delta_phi_v_asec", GC_CH_FIELD, 102},
	{"delta_lambda_v_asec", GC_CH_FIELD, 102},
	{"dx_m", GC_CH_FIELD, 103},
	{"dy_m", GC_CH_FIELD, 103},
	{"dz_m", GC_CH_FIELD, 103},
	{"r_1_asec", GC_CH_FIELD, 104},
	{"r_2_asec", GC_CH_FIELD, 104},
	{"r_3_asec", GC_CH_FIELD, 104},
	{"ds_ppm", GC_CH_FIELD, 105},
	{"a_s_m", GC_CH_FIELD, 107},
	{"b_s_m", GC_CH_FIELD, 108},
	{"a_t_m", GC_CH_FIELD, 107},
	{"b_t_m", GC_CH_FIELD, 108},
	{"hor_hel_mol_quality_ind", GC_CH_FIELD, 295},
	{"ver_hel_mol_quality_ind", GC_CH_FIELD, 295},
	{"source_name_str", GC_CH_FIELD, 309},
	{"target_name_str", GC_CH_FIELD, 309},
	{"system_id", GC_CH_FIELD, 300},
	{"utilized_trans_msg_ind", GC_CH_FIELD, 301},
	{"plate_number", GC_CH_FIELD, 297},
	{"computation_ind", GC_CH_FIELD, 296},
	{"height_ind", GC_CH_FIELD, 294},
	{"phi_v_asec", GC_CH_FIELD, 100},
	{"lambda_v_asec", GC_CH_FIELD, 101},
	{"delta_phi_v_asec", GC_CH_FIELD, 102},
	{"delta_lambda_v_asec", GC_CH_FIELD, 102},
	{"dx_m", GC_CH_FIELD, 103},
	{"dy_m", GC_CH_FIELD, 103},
	{"dz_m", GC_CH_FIELD, 103},
	{"r_1_asec", GC_CH_FIELD, 104},
	{"r_2_asec", GC_CH_FIELD, 104},
	{"r_3_asec", GC_CH_FIELD, 104},
	{"ds_ppm", GC_CH_FIELD, 105},
	{"x_p_m", GC_CH_FIELD, 106},
	{"y_p_m", GC_CH_FIELD, 106},
	{"z_p_m", GC_CH_FIELD, 106},
	{"a_s_m", GC_CH_FIELD, 107},
	{"b_s_m", GC_CH_FIELD, 108},
	{"a_t_m", GC_CH_FIELD, 107},
	{"b_t_m", GC_CH_FIELD, 108},
	{"hor_hel_mol_quality_ind", GC_CH_FIELD, 295},
	{"ver_hel_mol_quality_ind", GC_CH_FIELD, 295},
	{"delta_phi_asec", GC_CH_FIELD, 122},
	{"delta_lambda_asec", GC_CH_FIELD, 122},
	{"delta_h_m", GC_CH_FIELD, 123},
	{"system_id", GC_CH_FIELD, 300},
	{"hor_shift_flag", GC_CH_FIELD, 293},
	{"ver_shift_flag", GC_CH_FIELD, 293},
	{"phi_0_asec", GC_CH_FIELD, 117},
	{"lambda_0_asec", GC_CH_FIELD, 118},
	{"delta_phi_asec", GC_CH_FIELD, 119},
	{"delta_lambda_asec", GC_CH_FIELD, 119},
	{"mean_delta_phi_asec", GC_CH_FIELD, 120},
	{"mean_delta_lambda_asec", GC_CH_FIELD, 120},
	{"mean_delta_h_m", GC_CH_FIELD, 121},
	{"grid", GC_CH_FIELD, 365},
	{"hor_interp_ind", GC_CH_FIELD, 294},
	{"ver_interp_ind", GC_CH_FIELD, 294},
	{"hor_grid_quality_ind", GC_CH_FIELD, 295},
	{"ver_grid_quality_ind", GC_CH_FIELD, 295},
	{"modified_julian_day_number", GC_CH_FIELD, 33},
	{"delta_n_m", GC_CH_FIELD, 123},
	{"delta_e_m", GC_CH_FIELD, 123},
	{"delta_h_m", GC_CH_FIELD, 123},
	{"system_id", GC_CH_FIELD, 300},
	{"hor_shift_flag", GC_CH_FIELD, 293},
	{"ver_shift_flag", GC_CH_FIELD, 293},
	{"n_0_m", GC_CH_FIELD, 124},
	{"e_0_m", GC_CH_FIELD, 125},
	{"delta_n_m", GC_CH_FIELD, 126},
	{"delta_e_m", GC_CH_FIELD, 126},
	{"mean_delta_n_m", GC_CH_FIELD, 127},
	{"mean_delta_e_m", GC_CH_FIELD, 127},
	{"mean_delta_h_m", GC_CH_FIELD, 121},
	{"grid", GC_CH_FIELD, 368},
	{"hor_interp_ind", GC_CH_FIELD, 294},
	{"ver_interp_ind", GC_CH_FIELD, 294},
	{"hor_grid_quality_ind", GC_CH_FIELD, 295},
	{"ver_grid_quality_ind", GC_CH_FIELD, 295},
	{"modified_julian_day_number", GC_CH_FIELD, 33},
	{"system_id", GC_CH_FIELD, 300},
	{"projection_type_ind", GC_CH_FIELD, 298},
	{"la_no_deg", GC_CH_FIELD, 109},
	{"lo_no_deg", GC_CH_FIELD, 110},
	{"sno_ppm", GC_CH_FIELD, 111},
	{"fe_m", GC_CH_FIELD, 112},
	{"fn_m", GC_CH_FIELD, 113},
	{"system_id", GC_CH_FIELD, 300},
	{"projection_type_ind", GC_CH_FIELD, 298},
	{"la_fo_deg", GC_CH_FIELD, 109},
	{"lo_fo_deg", GC_CH_FIELD, 110},
	{"la_sp1_deg", GC_CH_FIELD, 109},
	{"la_sp2_deg", GC_CH_FIELD, 109},
	{"efo_m", GC_CH_FIELD, 112},
	{"nfo_m", GC_CH_FIELD, 113},
	{"system_id", GC_CH_FIELD, 300},
	{"projection_type_ind", GC_CH_FIELD, 298},
	{"rectification_flag", GC_CH_FIELD, 293},
	{"la_pc_deg", GC_CH_FIELD, 109},
	{"lo_pc_deg", GC_CH_FIELD, 110},
	{"az_il_deg", GC_CH_FIELD, 114},
	{"diff_arsg_deg", GC_CH_FIELD, 115},
	{"sil_ppm", GC_CH_FIELD, 116},
	{"epc_m", GC_CH_FIELD, 112},
	{"npc_m", GC_CH_FIELD, 113},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"modified_julian_day_number", GC_CH_FIELD, 33},
	{"seconds_of_day_s", GC_CH_FIELD, 34},
	{"text_str", GC_CH_FIELD, 311},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"s_oc_mm", GC_CH_FIELD, 128},
	{"s_od_ppm", GC_CH_FIELD, 129},
	{"s_oh_ppm", GC_CH_FIELD, 130},
	{"s_ic_mm", GC_CH_FIELD, 131},
	{"s_id_ppm", GC_CH_FIELD, 132},
	{"gps_resid_epoch_time_s", GC_CH_FIELD, 305},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"refs_n", GC_CH_FIELD, 133},
	{"satellites", GC_CH_FIELD, 375},
	{"glo_satellite_id", GC_CH_FIELD, 29},
	{"s_oc_mm", GC_CH_FIELD, 128},
	{"s_od_ppm", GC_CH_FIELD, 129},
	{"s_oh_ppm", GC_CH_FIELD, 130},
	{"s_ic_mm", GC_CH_FIELD, 131},
	{"s_id_ppm", GC_CH_FIELD, 132},
	{"glo_resid_epoch_time_s", GC_CH_FIELD, 304},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"refs_n", GC_CH_FIELD, 133},
	{"satellites", GC_CH_FIELD, 378},
	{"non_physical_reference_station_id", GC_CH_FIELD, 7},
	{"physical_reference_station_id", GC_CH_FIELD, 7},
	{"reserved_36_6", GC_CH_FIELD, 3},
	{"phys_ref_arp_ecef_x_m", GC_CH_FIELD, 23},
	{"phys_ref_arp_ecef_y_m", GC_CH_FIELD, 24},
	{"phys_ref_arp_ecef_z_m", GC_CH_FIELD, 25},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"antenna_descriptor_str", GC_CH_FIELD, 310},
	{"antenna_setup_id", GC_CH_FIELD, 27},
	{"antenna_serial_number_str", GC_CH_FIELD, 310},
	{"receiver_type_descriptor_str", GC_CH_FIELD, 310},
	{"receiver_firmware_version_str", GC_CH_FIELD, 310},
	{"receiver_serial_number_str", GC_CH_FIELD, 310},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"iode", GC_CH_FIELD, 300},
	{"geom_grad_north_ppm", GC_CH_FIELD, 136},
	{"geom_grad_east_ppm", GC_CH_FIELD, 136},
	{"iono_grad_north_ppm", GC_CH_FIELD, 137},
	{"iono_grad_east_ppm", GC_CH_FIELD, 137},
	{"reference_station_id", GC_CH_FIELD, 302},
	{"gps_fkp_epoch_time_s", GC_CH_FIELD, 305},
	{"satellites", GC_CH_FIELD, 383},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"iod", GC_CH_FIELD, 300},
	{"geom_grad_north_ppm", GC_CH_FIELD, 136},
	{"geom_grad_east_ppm", GC_CH_FIELD, 136},
	{"iono_grad_north_ppm", GC_CH_FIELD, 137},
	{"iono_grad_east_ppm", GC_CH_FIELD, 137},
	{"reference_station_id", GC_CH_FIELD, 302},
	{"glo_fkp_epoch_time_s", GC_CH_FIELD, 304},
	{"satellites", GC_CH_FIELD, 386},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"iono_phase_diff_m", GC_CH_FIELD, 43},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"glo_epoch_time_s", GC_CH_FIELD, 135},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 389},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"geom_phase_diff_m", GC_CH_FIELD, 43},
	{"iod", GC_CH_FIELD, 300},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"glo_epoch_time_s", GC_CH_FIELD, 135},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 392},
	{"glo_satellite_id", GC_CH_FIELD, 298},
	{"amb_status_ind", GC_CH_FIELD, 294},
	{"non_sync_count", GC_CH_FIELD, 295},
	{"geom_phase_diff_m", GC_CH_FIELD, 43},
	{"iod", GC_CH_FIELD, 300},
	{"iono_phase_diff_m", GC_CH_FIELD, 43},
	{"network_id", GC_CH_FIELD, 300},
	{"subnetwork_id", GC_CH_FIELD, 296},
	{"glo_epoch_time_s", GC_CH_FIELD, 135},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"ma_reference_station_id", GC_CH_FIELD, 302},
	{"aux_reference_station_id", GC_CH_FIELD, 302},
	{"satellites", GC_CH_FIELD, 395},
	{"navic_satellite_id", GC_CH_FIELD, 259},
	{"navic_week_number", GC_CH_FIELD, 260},
	{"af0_s", GC_CH_FIELD, 261},
	{"af1_s_s", GC_CH_FIELD, 262},
	{"af2_s_s2", GC_CH_FIELD, 263},
	{"ura_index", GC_CH_FIELD, 264},
	{"toc_s", GC_CH_FIELD, 265},
	{"tgd_s", GC_CH_FIELD, 266},
	{"delta_n_sc_s", GC_CH_FIELD, 267},
	{"iodec", GC_CH_FIELD, 268},
	{"reserved_132_10", GC_CH_FIELD, 5},
	{"l5_flag", GC_CH_FIELD, 293},
	{"s_flag", GC_CH_FIELD, 293},
	{"cuc_rad", GC_CH_FIELD, 269},
	{"cus_rad", GC_CH_FIELD, 270},
	{"cic_rad", GC_CH_FIELD, 271},
	{"cis_rad", GC_CH_FIELD, 272},
	{"crc_m", GC_CH_FIELD, 273},
	{"crs_m", GC_CH_FIELD, 274},
	{"idot_sc_s", GC_CH_FIELD, 275},
	{"m0_sc", GC_CH_FIELD, 276},
	{"toe_s", GC_CH_FIELD, 277},
	{"eccentricity", GC_CH_FIELD, 278},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 279},
	{"omega0_sc", GC_CH_FIELD, 280},
	{"omega_sc", GC_CH_FIELD, 281},
	{"omegadot_sc_s", GC_CH_FIELD, 282},
	{"i0_sc", GC_CH_FIELD, 283},
	{"spare_idot", GC_CH_FIELD, 1},
	{"spare_i0", GC_CH_FIELD, 1},
	{"bds_satellite_id", GC_CH_FIELD, 232},
	{"bds_week_number", GC_CH_FIELD, 233},
	{"ura_index", GC_CH_FIELD, 234},
	{"idot_sc_s", GC_CH_FIELD, 235},
	{"aode", GC_CH_FIELD, 236},
	{"toc_s", GC_CH_FIELD, 237},
	{"a2_s_s2", GC_CH_FIELD, 238},
	{"a1_s_s", GC_CH_FIELD, 239},
	{"a0_s", GC_CH_FIELD, 240},
	{"aodc", GC_CH_FIELD, 241},
	{"crs_m", GC_CH_FIELD, 242},
	{"delta_n_sc_s", GC_CH_FIELD, 243},
	{"m0_sc", GC_CH_FIELD, 244},
	{"cuc_rad", GC_CH_FIELD, 245},
	{"eccentricity", GC_CH_FIELD, 246},
	{"cus_rad", GC_CH_FIELD, 247},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 248},
	{"toe_s", GC_CH_FIELD, 249},
	{"cic_rad", GC_CH_FIELD, 250},
	{"omega0_sc", GC_CH_FIELD, 251},
	{"cis_rad", GC_CH_FIELD, 252},
	{"i0_sc", GC_CH_FIELD, 253},
	{"crc_m", GC_CH_FIELD, 254},
	{"omega_sc", GC_CH_FIELD, 255},
	{"omegadot_sc_s", GC_CH_FIELD, 256},
	{"tgd1_s", GC_CH_FIELD, 257},
	{"tgd2_s", GC_CH_FIELD, 258},
	{"sv_health_flag", GC_CH_FIELD, 293},
	{"qzss_satellite_id", GC_CH_FIELD, 204},
	{"toc_s", GC_CH_FIELD, 205},
	{"af2_s_s2", GC_CH_FIELD, 206},
	{"af1_s_s", GC_CH_FIELD, 207},
	{"af0_s", GC_CH_FIELD, 208},
	{"iode", GC_CH_FIELD, 209},
	{"crs_m", GC_CH_FIELD, 210},
	{"delta_n_sc_s", GC_CH_FIELD, 211},
	{"m0_sc", GC_CH_FIELD, 212},
	{"cuc_rad", GC_CH_FIELD, 213},
	{"eccentricity", GC_CH_FIELD, 214},
	{"cus_rad", GC_CH_FIELD, 215},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 216},
	{"toe_s", GC_CH_FIELD, 217},
	{"cic_rad", GC_CH_FIELD, 218},
	{"omega0_sc", GC_CH_FIELD, 219},
	{"cis_rad", GC_CH_FIELD, 220},
	{"i0_sc", GC_CH_FIELD, 221},
	{"crc_m", GC_CH_FIELD, 222},
	{"omega_sc", GC_CH_FIELD, 223},
	{"omegadot_sc_s", GC_CH_FIELD, 224},
	{"idot_sc_s", GC_CH_FIELD, 225},
	{"code_on_l2_ind", GC_CH_FIELD, 226},
	{"qzss_week_number", GC_CH_FIELD, 227},
	{"ura_index", GC_CH_FIELD, 228},
	{"sv_health_ind", GC_CH_FIELD, 229},
	{"tgd_s", GC_CH_FIELD, 230},
	{"iodc", GC_CH_FIELD, 231},
	{"fit_interval_ind", GC_CH_FIELD, 293},
	{"gal_satellite_id", GC_CH_FIELD, 139},
	{"gal_week_number", GC_CH_FIELD, 142},
	{"iodnav", GC_CH_FIELD, 143},
	{"sisa_e1_e5a_index", GC_CH_FIELD, 144},
	{"idot_sc_s", GC_CH_FIELD, 145},
	{"toc_s", GC_CH_FIELD, 146},
	{"af2_s_s2", GC_CH_FIELD, 147},
	{"af1_s_s", GC_CH_FIELD, 148},
	{"af0_s", GC_CH_FIELD, 149},
	{"crs_m", GC_CH_FIELD, 150},
	{"delta_n_sc_s", GC_CH_FIELD, 151},
	{"m0_sc", GC_CH_FIELD, 152},
	{"cuc_rad", GC_CH_FIELD, 153},
	{"eccentricity", GC_CH_FIELD, 154},
	{"cus_rad", GC_CH_FIELD, 155},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 156},
	{"toe_s", GC_CH_FIELD, 157},
	{"cic_rad", GC_CH_FIELD, 158},
	{"omega0_sc", GC_CH_FIELD, 159},
	{"cis_rad", GC_CH_FIELD, 160},
	{"i0_sc", GC_CH_FIELD, 161},
	{"crc_m", GC_CH_FIELD, 162},
	{"omega_sc", GC_CH_FIELD, 163},
	{"omegadot_sc_s", GC_CH_FIELD, 164},
	{"bgd_e1_e5a_s", GC_CH_FIELD, 165},
	{"e5a_sig_health_ind", GC_CH_FIELD, 167},
	{"e5a_data_validity_flag", GC_CH_FIELD, 293},
	{"reserved_489_7", GC_CH_FIELD, 4},
	{"gal_satellite_id", GC_CH_FIELD, 139},
	{"gal_week_number", GC_CH_FIELD, 142},
	{"iodnav", GC_CH_FIELD, 143},
	{"sisa_e1_e5b_index", GC_CH_FIELD, 140},
	{"idot_sc_s", GC_CH_FIELD, 145},
	{"toc_s", GC_CH_FIELD, 146},
	{"af2_s_s2", GC_CH_FIELD, 147},
	{"af1_s_s", GC_CH_FIELD, 148},
	{"af0_s", GC_CH_FIELD, 149},
	{"crs_m", GC_CH_FIELD, 150},
	{"delta_n_sc_s", GC_CH_FIELD, 151},
	{"m0_sc", GC_CH_FIELD, 152},
	{"cuc_rad", GC_CH_FIELD, 153},
	{"eccentricity", GC_CH_FIELD, 154},
	{"cus_rad", GC_CH_FIELD, 155},
	{"sqrt_a_sqrt_m", GC_CH_FIELD, 156},
	{"toe_s", GC_CH_FIELD, 157},
	{"cic_rad", GC_CH_FIELD, 158},
	{"omega0_sc", GC_CH_FIELD, 159},
	{"cis_rad", GC_CH_FIELD, 160},
	{"i0_sc", GC_CH_FIELD, 161},
	{"crc_m", GC_CH_FIELD, 162},
	{"omega_sc", GC_CH_FIELD, 163},
	{"omegadot_sc_s", GC_CH_FIELD, 164},
	{"bgd_e1_e5a_s", GC_CH_FIELD, 165},
	{"bgd_e1_e5b_s", GC_CH_FIELD, 166},
	{"e5b_sig_health_ind", GC_CH_FIELD, 168},
	{"e5b_data_validity_flag", GC_CH_FIELD, 293},
	{"e1_b_sig_health_ind", GC_CH_FIELD, 141},
	{"e1_b_data_validity_flag", GC_CH_FIELD, 293},
	{"reserved_502_2", GC_CH_FIELD, 1},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"iode", GC_CH_FIELD, 44},
	{"delta_radial_m", GC_CH_FIELD, 170},
	{"delta_along_track_m", GC_CH_FIELD, 171},
	{"delta_cross_track_m", GC_CH_FIELD, 172},
	{"dot_delta_radial_m_s", GC_CH_FIELD, 173},
	{"dot_delta_along_track_m_s", GC_CH_FIELD, 174},
	{"dot_delta_cross_track_m_s", GC_CH_FIELD, 175},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"satellite_reference_datum_ind", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 403},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"delta_clock_c0_m", GC_CH_FIELD, 176},
	{"delta_clock_c1_m_s", GC_CH_FIELD, 177},
	{"delta_clock_c2_m_s2", GC_CH_FIELD, 178},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 406},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"biases", GC_CH_FIELD, 312},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"iode", GC_CH_FIELD, 44},
	{"delta_radial_m", GC_CH_FIELD, 170},
	{"delta_along_track_m", GC_CH_FIELD, 171},
	{"delta_cross_track_m", GC_CH_FIELD, 172},
	{"dot_delta_radial_m_s", GC_CH_FIELD, 173},
	{"dot_delta_along_track_m_s", GC_CH_FIELD, 174},
	{"dot_delta_cross_track_m_s", GC_CH_FIELD, 175},
	{"delta_clock_c0_m", GC_CH_FIELD, 176},
	{"delta_clock_c1_m_s", GC_CH_FIELD, 177},
	{"delta_clock_c2_m_s2", GC_CH_FIELD, 178},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"satellite_reference_datum_ind", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 410},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"ssr_ura_class", GC_CH_FIELD, 295},
	{"ssr_ura_value", GC_CH_FIELD, 295},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 413},
	{"gps_satellite_id", GC_CH_FIELD, 298},
	{"high_rate_clock_correction_m", GC_CH_FIELD, 180},
	{"gps_epoch_time_s", GC_CH_FIELD, 179},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 416},
	{"glo_satellite_id", GC_CH_FIELD, 297},
	{"iod", GC_CH_FIELD, 300},
	{"delta_radial_m", GC_CH_FIELD, 170},
	{"delta_along_track_m", GC_CH_FIELD, 171},
	{"delta_cross_track_m", GC_CH_FIELD, 172},
	{"dot_delta_radial_m_s", GC_CH_FIELD, 173},
	{"dot_delta_along_track_m_s", GC_CH_FIELD, 174},
	{"dot_delta_cross_track_m_s", GC_CH_FIELD, 175},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"satellite_reference_datum_ind", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 419},
	{"glo_satellite_id", GC_CH_FIELD, 297},
	{"delta_clock_c0_m", GC_CH_FIELD, 176},
	{"delta_clock_c1_m_s", GC_CH_FIELD, 177},
	{"delta_clock_c2_m_s2", GC_CH_FIELD, 178},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 422},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"biases", GC_CH_FIELD, 313},
	{"glo_satellite_id", GC_CH_FIELD, 297},
	{"iod", GC_CH_FIELD, 300},
	{"delta_radial_m", GC_CH_FIELD, 170},
	{"delta_along_track_m", GC_CH_FIELD, 171},
	{"delta_cross_track_m", GC_CH_FIELD, 172},
	{"dot_delta_radial_m_s", GC_CH_FIELD, 173},
	{"dot_delta_along_track_m_s", GC_CH_FIELD, 174},
	{"dot_delta_cross_track_m_s", GC_CH_FIELD, 175},
	{"delta_clock_c0_m", GC_CH_FIELD, 176},
	{"delta_clock_c1_m_s", GC_CH_FIELD, 177},
	{"delta_clock_c2_m_s2", GC_CH_FIELD, 178},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"satellite_reference_datum_ind", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 426},
	{"glo_satellite_id", GC_CH_FIELD, 297},
	{"ssr_ura_class", GC_CH_FIELD, 295},
	{"ssr_ura_value", GC_CH_FIELD, 295},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 429},
	{"glo_satellite_id", GC_CH_FIELD, 297},
	{"high_rate_clock_correction_m", GC_CH_FIELD, 180},
	{"glo_epoch_time_s", GC_CH_FIELD, 304},
	{"ssr_update_interval_index", GC_CH_FIELD, 296},
	{"multiple_message_flag", GC_CH_FIELD, 293},
	{"iod_ssr", GC_CH_FIELD, 296},
	{"ssr_provider_id", GC_CH_FIELD, 303},
	{"ssr_solution_id", GC_CH_FIELD, 296},
	{"satellites", GC_CH_FIELD, 432},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 435},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 438},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 441},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 444},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 447},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 450},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 453},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 456},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 459},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 462},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 465},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 468},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 471},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_day_of_week", GC_CH_FIELD, 197},
	{"glo_epoch_time_ms", GC_CH_FIELD, 28},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 474},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 477},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 480},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 483},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 486},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 489},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 492},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gal_epoch_time_ms", GC_CH_FIELD, 138},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 495},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 498},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 501},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 504},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 507},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 510},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 513},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"gps_epoch_time_ms", GC_CH_FIELD, 8},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 516},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 519},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 522},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 525},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 528},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 531},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 534},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"qzss_epoch_time_ms", GC_CH_FIELD, 203},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 537},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 540},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 543},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 546},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 549},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 552},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 555},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"bds_epoch_time_ms", GC_CH_FIELD, 202},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 558},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 561},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 564},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 567},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 570},
	{"gnss_signal_fine_pseudorange_ms", GC_CH_FIELD, 185},
	{"gnss_signal_fine_phaserange_ms", GC_CH_FIELD, 186},
	{"gnss_phaserange_lock_time_ind", GC_CH_FIELD, 187},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_dbhz", GC_CH_FIELD, 188},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 573},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 576},
	{"gnss_signal_fine_pseudorange_ext_ms", GC_CH_FIELD, 190},
	{"gnss_signal_fine_phaserange_ext_ms", GC_CH_FIELD, 191},
	{"gnss_phaserange_lock_time_ext_ind", GC_CH_FIELD, 192},
	{"half_cycle_ambiguity_ind", GC_CH_FIELD, 200},
	{"gnss_signal_cnr_ext_dbhz", GC_CH_FIELD, 193},
	{"gnss_signal_fine_phaserange_rate_m_s", GC_CH_FIELD, 189},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"navic_epoch_time_ms", GC_CH_FIELD, 307},
	{"msm_multiple_message_flag", GC_CH_FIELD, 181},
	{"issue_of_data_station", GC_CH_FIELD, 194},
	{"reserved_58_7", GC_CH_FIELD, 4},
	{"clock_steering_ind", GC_CH_FIELD, 195},
	{"external_clock_ind", GC_CH_FIELD, 196},
	{"gnss_smoothing_type_ind", GC_CH_FIELD, 198},
	{"gnss_smoothing_interval_index", GC_CH_FIELD, 295},
	{"data_segment", GC_CH_FIELD, 579},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"glo_code_phase_bias_ind", GC_CH_FIELD, 201},
	{"glo_code_phase_biases", GC_CH_FIELD, 314},
	{"service_crs_name_str", GC_CH_FIELD, 309},
	{"coordinate_epoch_year", GC_CH_FIELD, 292},
	{"source_name_str", GC_CH_FIELD, 309},
	{"target_name_str", GC_CH_FIELD, 309},
	{"system_id", GC_CH_FIELD, 300},
	{"utilized_trans_msg_ind", GC_CH_FIELD, 301},
	{"ref_epoch_t0_mjd", GC_CH_FIELD, 285},
	{"dx0_m", GC_CH_FIELD, 286},
	{"dy0_m", GC_CH_FIELD, 286},
	{"dz0_m", GC_CH_FIELD, 286},
	{"r0_1_asec", GC_CH_FIELD, 287},
	{"r0_2_asec", GC_CH_FIELD, 287},
	{"r0_3_asec", GC_CH_FIELD, 287},
	{"ds0_ppm", GC_CH_FIELD, 288},
	{"dot_dx_m_yr", GC_CH_FIELD, 289},
	{"dot_dy_m_yr", GC_CH_FIELD, 289},
	{"dot_dz_m_yr", GC_CH_FIELD, 289},
	{"dot_r_1_asec_yr", GC_CH_FIELD, 290},
	{"dot_r_2_asec_yr", GC_CH_FIELD, 290},
	{"dot_r_3_asec_yr", GC_CH_FIELD, 290},
	{"dot_ds_ppm_yr", GC_CH_FIELD, 291},
	{"database_link_str", GC_CH_FIELD, 309},
	{"rtcm_crs_name_str", GC_CH_FIELD, 309},
	{"anchor_flag", GC_CH_FIELD, 293},
	{"plate_number", GC_CH_FIELD, 297},
	{"db_links", GC_CH_FIELD, 585},
	{"bds_satellite_id", GC_CH_FIELD, 298},
	{"s_oc_mm", GC_CH_FIELD, 128},
	{"s_od_ppm", GC_CH_FIELD, 129},
	{"s_oh_ppm", GC_CH_FIELD, 130},
	{"s_ic_mm", GC_CH_FIELD, 131},
	{"s_id_ppm", GC_CH_FIELD, 132},
	{"bds_resid_epoch_time_s", GC_CH_FIELD, 305},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"refs_n", GC_CH_FIELD, 133},
	{"satellites", GC_CH_FIELD, 588},
	{"gal_satellite_id", GC_CH_FIELD, 298},
	{"s_oc_mm", GC_CH_FIELD, 128},
	{"s_od_ppm", GC_CH_FIELD, 129},
	{"s_oh_ppm", GC_CH_FIELD, 130},
	{"s_ic_mm", GC_CH_FIELD, 131},
	{"s_id_ppm", GC_CH_FIELD, 132},
	{"gal_resid_epoch_time_s", GC_CH_FIELD, 305},
	{"reference_station_id", GC_CH_FIELD, 7},
	{"refs_n", GC_CH_FIELD, 133},
	{"satellites", GC_CH_FIELD, 591},
};

static const gc_rr_frag GC_RR_FRAGS[] = {
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 0 df001_1bit */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 1 df001_2bits */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 2 df001_4bits */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 3 df001_6bits */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_U8}, /* 4 df001_7bits */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 5 df001_10bits */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_U16}, /* 6 df002 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_U16}, /* 7 df003 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 8 df004 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 9 df005 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 10 df007 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 3, .dt = GC_DT_U8}, /* 11 df008 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 12 df009 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 13 df010 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 24, .dt = GC_DT_F64, .res64 = (0.02), .has_res = true, .inv = 0xffffff, .has_inv = true}, /* 14 df011 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F64, .res64 = (0.0005), .has_res = true, .inv = -0x80000, .has_inv = true}, /* 15 df012_18_42_48 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_U8}, /* 16 df013 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_F64, .res64 = (299792.458), .has_res = true}, /* 17 df014 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_F32, .res32 = (0.25f), .has_res = true, .inv = 0, .has_inv = true}, /* 18 df015_20_45_50 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F32, .res32 = (0.02f), .has_res = true, .inv = -0x2000, .has_inv = true}, /* 19 df017_47 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 20 df022 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 21 df023 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 22 df024 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 38, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true}, /* 23 df025 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 38, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true}, /* 24 df026 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 38, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true}, /* 25 df027 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true}, /* 26 df028 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 27 df031 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 27, .dt = GC_DT_U32}, /* 28 df034 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 29 df038 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_I8, .bias_i = (-7), .has_bias = true}, /* 30 df040 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 25, .dt = GC_DT_F64, .res64 = (0.02), .has_res = true, .inv = 0x1ffffff, .has_inv = true}, /* 31 df041 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_F64, .res64 = (599584.916), .has_res = true}, /* 32 df044 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_U16}, /* 33 df051 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 17, .dt = GC_DT_U32}, /* 34 df052 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_USIZE}, /* 35 df053 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8, .inv = 255, .has_inv = true}, /* 36 df054 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 37 df056 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (0.1f), .has_res = true, .inv = 0, .has_inv = true}, /* 38 df057 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F64, .res64 = (2.5e-5), .has_res = true}, /* 39 df062 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 21, .dt = GC_DT_F64, .res64 = (2.5e-5), .has_res = true}, /* 40 df063 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 23, .dt = GC_DT_F64, .res64 = (1.0e-3), .has_res = true}, /* 41 df064 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 23, .dt = GC_DT_F64, .res64 = (0.1), .has_res = true}, /* 42 df065 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 17, .dt = GC_DT_F32, .res32 = (5.0e-4f), .has_res = true}, /* 43 df069_70_237_38 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 44 df071 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 45 df076 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 46 df077 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 47 df078 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 48 df079 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 49 df081 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*32.0f)), .has_res = true}, /* 50 df082 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 51 df083 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 52 df084 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 53 df085 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 54 df086 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 55 df087 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 56 df088 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 57 df089 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 58 df090 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 59 df091 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*512.0)), .has_res = true}, /* 60 df092 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 61 df093 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 62 df094 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 63 df095 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 64 df096 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 65 df097 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 66 df098 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 67 df099 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 68 df100 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 69 df101 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 70 df102 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 71 df103 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 72 df106 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U8}, /* 73 df107_hour */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 74 df107_min */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8, .res_i = (30), .has_res = true}, /* 75 df107_s */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_U16, .res_i = (15), .has_res = true}, /* 76 df110 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0)), .has_res = true}, /* 77 df111 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 27, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*2.0)), .has_res = true}, /* 78 df112 */
	{.kind = GC_FR_DF, .it = GC_IT_SM8, .len = 5, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f)), .has_res = true}, /* 79 df113 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0)), .has_res = true}, /* 80 df114 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 27, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*2.0)), .has_res = true}, /* 81 df115 */
	{.kind = GC_FR_DF, .it = GC_IT_SM8, .len = 5, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f)), .has_res = true}, /* 82 df116 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0)), .has_res = true}, /* 83 df117 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 27, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*2.0)), .has_res = true}, /* 84 df118 */
	{.kind = GC_FR_DF, .it = GC_IT_SM8, .len = 5, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f)), .has_res = true}, /* 85 df119 */
	{.kind = GC_FR_DF, .it = GC_IT_SM16, .len = 11, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f)), .has_res = true}, /* 86 df121 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 87 df122 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0)), .has_res = true}, /* 88 df124 */
	{.kind = GC_FR_DF, .it = GC_IT_SM8, .len = 5, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f)), .has_res = true}, /* 89 df125 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U8}, /* 90 df126 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 91 df128 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 11, .dt = GC_DT_U16}, /* 92 df129 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 93 df130 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 11, .dt = GC_DT_U16}, /* 94 df132 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 95 df133 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U16, .res_i = (4), .has_res = true, .bias_i = (1992), .has_bias = true}, /* 96 df134 */
	{.kind = GC_FR_DF, .it = GC_IT_SM32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0)), .has_res = true}, /* 97 df135 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 98 df141 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 99 df142 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 19, .dt = GC_DT_F32, .res32 = (2.0f), .has_res = true}, /* 100 df152 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F32, .res32 = (2.0f), .has_res = true}, /* 101 df153 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 14, .dt = GC_DT_F32, .res32 = (2.0f), .has_res = true, .inv = 0, .has_inv = true}, /* 102 df154_5 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 23, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true}, /* 103 df156_7_8 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (2.0e-5), .has_res = true}, /* 104 df159_60_61 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 25, .dt = GC_DT_F64, .res64 = (1.0e-5), .has_res = true}, /* 105 df162 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 35, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true}, /* 106 df163_4_5 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 24, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true, .bias64 = (6370000.0), .has_bias = true, .inv = 0, .has_inv = true}, /* 107 df166_8 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 25, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true, .bias64 = (6350000.0), .has_bias = true, .inv = 0, .has_inv = true}, /* 108 df167_9 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 34, .dt = GC_DT_F64, .res64 = (1.1e-8), .has_res = true}, /* 109 df171_6_8_9_83 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 35, .dt = GC_DT_F64, .res64 = (1.1e-8), .has_res = true}, /* 110 df172_7_84 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_F64, .res64 = (1.0e-5), .has_res = true, .bias64 = (993000.0), .has_bias = true}, /* 111 df173 */
	{.kind = GC_FR_DF, .it = GC_IT_U64, .len = 36, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true}, /* 112 df174_80_88 */
	{.kind = GC_FR_DF, .it = GC_IT_I64, .len = 35, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true}, /* 113 df175_81_89 */
	{.kind = GC_FR_DF, .it = GC_IT_U64, .len = 35, .dt = GC_DT_F64, .res64 = (1.1e-8), .has_res = true}, /* 114 df185 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 26, .dt = GC_DT_F64, .res64 = (1.1e-8), .has_res = true}, /* 115 df186 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_F64, .res64 = (1.0e-5), .has_res = true, .bias64 = (993000.0), .has_bias = true}, /* 116 df187 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 21, .dt = GC_DT_F64, .res64 = (0.5), .has_res = true}, /* 117 df192 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (0.5), .has_res = true}, /* 118 df193 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_F32, .res32 = (0.5f), .has_res = true, .inv = 0, .has_inv = true}, /* 119 df194_5 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (0.001f), .has_res = true}, /* 120 df196_7 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true}, /* 121 df198_208 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 9, .dt = GC_DT_F32, .res32 = (3.0e-5f), .has_res = true}, /* 122 df199_200 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 9, .dt = GC_DT_F32, .res32 = (0.001f), .has_res = true}, /* 123 df201_209_10_11 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 25, .dt = GC_DT_F64, .res64 = (10.0), .has_res = true}, /* 124 df202 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 26, .dt = GC_DT_F64, .res64 = (10.0), .has_res = true}, /* 125 df203 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_F32, .res32 = (10.0f), .has_res = true, .inv = 0, .has_inv = true}, /* 126 df204_5 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 10, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true}, /* 127 df206_7 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_F32, .res32 = (0.5f), .has_res = true}, /* 128 df218 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 9, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true}, /* 129 df219 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_F32, .res32 = (0.1f), .has_res = true}, /* 130 df220 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_F32, .res32 = (0.5f), .has_res = true}, /* 131 df221 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true}, /* 132 df222 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_U8}, /* 133 df223 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 20, .dt = GC_DT_U32}, /* 134 df224 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 20, .dt = GC_DT_F64, .res64 = (0.1), .has_res = true}, /* 135 df233 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 12, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true, .inv = -0x800, .has_inv = true}, /* 136 df242_3 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true, .inv = -0x2000, .has_inv = true}, /* 137 df244_5 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 138 df248 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 139 df252 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 140 df286 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 141 df287 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_U16}, /* 142 df289 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 143 df290 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 144 df291 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 145 df292 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 14, .dt = GC_DT_F32, .res32 = (60.0f), .has_res = true}, /* 146 df293 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 6, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*512.0f)), .has_res = true}, /* 147 df294 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 21, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*64.0)), .has_res = true}, /* 148 df295 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 31, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*16.0)), .has_res = true}, /* 149 df296 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 150 df297 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 151 df298 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 152 df299 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 153 df300 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 154 df301 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 155 df302 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*512.0)), .has_res = true}, /* 156 df303 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 14, .dt = GC_DT_F32, .res32 = (60.0f), .has_res = true}, /* 157 df304 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 158 df305 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 159 df306 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 160 df307 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 161 df308 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 162 df309 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 163 df310 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 164 df311 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 10, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*4.0f)), .has_res = true}, /* 165 df312 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 10, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*4.0f)), .has_res = true}, /* 166 df313 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 167 df314 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 168 df316 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 169 df364 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true}, /* 170 df365 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F64, .res64 = (0.0004), .has_res = true}, /* 171 df366 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F64, .res64 = (0.0004), .has_res = true}, /* 172 df367 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 21, .dt = GC_DT_F64, .res64 = (1.0e-6), .has_res = true}, /* 173 df368 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 19, .dt = GC_DT_F64, .res64 = (4.0e-6), .has_res = true}, /* 174 df369 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 19, .dt = GC_DT_F64, .res64 = (4.0e-6), .has_res = true}, /* 175 df370 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0e-4), .has_res = true}, /* 176 df376 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 21, .dt = GC_DT_F64, .res64 = (1.0e-6), .has_res = true}, /* 177 df377 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 27, .dt = GC_DT_F64, .res64 = (2.0e-8), .has_res = true}, /* 178 df378 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 20, .dt = GC_DT_U32}, /* 179 df385 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0e-4), .has_res = true}, /* 180 df390 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 181 df393 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8, .inv = 255, .has_inv = true}, /* 182 df397 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_F64, .res64 = (1.0 / 1024.0), .has_res = true}, /* 183 df398 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_I16, .inv = -0x2000, .has_inv = true}, /* 184 df399 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F64, .res64 = (1.0 / (16.0 * 1024.0 * 1024.0)), .has_res = true, .inv = -0x4000, .has_inv = true}, /* 185 df400 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0 / (512.0 * 1024.0 * 1024.0)), .has_res = true, .inv = -0x200000, .has_inv = true}, /* 186 df401 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 187 df402 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8, .inv = 0, .has_inv = true}, /* 188 df403 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F64, .res64 = (0.0001), .has_res = true, .inv = -0x4000, .has_inv = true}, /* 189 df404 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 20, .dt = GC_DT_F64, .res64 = (1.0 / (512.0 * 1024.0 * 1024.0)), .has_res = true, .inv = -0x80000, .has_inv = true}, /* 190 df405 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0 / (2.0 * 1024.0 * 1024.0 * 1024.0)), .has_res = true, .inv = -0x800000, .has_inv = true}, /* 191 df406 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 192 df407 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_F64, .res64 = (1.0 / 16.0), .has_res = true, .inv = 0, .has_inv = true}, /* 193 df408 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 3, .dt = GC_DT_U8, .inv = 0, .has_inv = true}, /* 194 df409 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 195 df411 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 196 df412 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 3, .dt = GC_DT_U8, .inv = 7, .has_inv = true}, /* 197 df416 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 198 df417 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_I8, .bias_i = (-7), .has_bias = true, .inv = 15, .has_inv = true}, /* 199 df419 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 200 df420 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 201 df421 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 202 df427 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 203 df428 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 204 df429 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 205 df430 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*32.0f)), .has_res = true}, /* 206 df431 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 207 df432 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 208 df433 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 209 df434 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 210 df435 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 211 df436 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 212 df437 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 213 df438 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 214 df439 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 215 df440 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*512.0)), .has_res = true}, /* 216 df441 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 217 df442 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 218 df443 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 219 df444 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*512.0f)), .has_res = true}, /* 220 df445 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 221 df446 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/32.0f), .has_res = true}, /* 222 df447 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 223 df448 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 224 df449 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 225 df450 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 226 df451 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 227 df452 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 228 df453 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 229 df454 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 230 df455 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 231 df456 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 232 df488 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 13, .dt = GC_DT_U16}, /* 233 df489 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 234 df490 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 235 df491 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U8}, /* 236 df492 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 17, .dt = GC_DT_F32, .res32 = (8.0f), .has_res = true}, /* 237 df493 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 11, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*64.0f)), .has_res = true}, /* 238 df494 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*1024.0)), .has_res = true}, /* 239 df495 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 240 df496 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U8}, /* 241 df497 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/64.0f), .has_res = true}, /* 242 df498 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 243 df499 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 244 df500 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 245 df501 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 246 df502 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 247 df503 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*512.0)), .has_res = true}, /* 248 df504 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 17, .dt = GC_DT_F32, .res32 = (8.0f), .has_res = true}, /* 249 df505 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 250 df506 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 251 df507 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 252 df508 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 253 df509 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 18, .dt = GC_DT_F32, .res32 = (1.0f/64.0f), .has_res = true}, /* 254 df510 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 255 df511 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 24, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 256 df512 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 10, .dt = GC_DT_F32, .res32 = (1.0f/10000000000.0f), .has_res = true}, /* 257 df513 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 10, .dt = GC_DT_F32, .res32 = (1.0f/10000000000.0f), .has_res = true}, /* 258 df514 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 259 df516 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 260 df517 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 261 df518 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 16, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*8.0f)), .has_res = true}, /* 262 df519 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*1024.0f*1024.0f*32.0f)), .has_res = true}, /* 263 df520 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 264 df521 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 265 df522 */
	{.kind = GC_FR_DF, .it = GC_IT_I8, .len = 8, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*1024.0f*2.0f)), .has_res = true}, /* 266 df523 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 267 df524 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 268 df525 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*256.0f)), .has_res = true}, /* 269 df529 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*256.0f)), .has_res = true}, /* 270 df530 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*256.0f)), .has_res = true}, /* 271 df531 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/(1024.0f*1024.0f*256.0f)), .has_res = true}, /* 272 df532 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/16.0f), .has_res = true}, /* 273 df533 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 15, .dt = GC_DT_F32, .res32 = (1.0f/16.0f), .has_res = true}, /* 274 df534 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 275 df535 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 276 df536 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (16.0f), .has_res = true}, /* 277 df537 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*8.0)), .has_res = true}, /* 278 df538 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*512.0)), .has_res = true}, /* 279 df539 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 280 df540 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 281 df541 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 22, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 282 df542 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (1.0/(1024.0*1024.0*1024.0*2.0)), .has_res = true}, /* 283 df543 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 284 df546 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_U32, .bias_i = (44244), .has_bias = true}, /* 285 df547 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 23, .dt = GC_DT_F64, .res64 = (0.001), .has_res = true}, /* 286 df548_49_50 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 32, .dt = GC_DT_F64, .res64 = (0.00002), .has_res = true}, /* 287 df551_2_3 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 25, .dt = GC_DT_F64, .res64 = (0.00001), .has_res = true}, /* 288 df554 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 17, .dt = GC_DT_F32, .res32 = (0.00002f), .has_res = true}, /* 289 df555_6_7 */
	{.kind = GC_FR_DF, .it = GC_IT_I32, .len = 17, .dt = GC_DT_F32, .res32 = (0.0000004f), .has_res = true}, /* 290 df558_59_60 */
	{.kind = GC_FR_DF, .it = GC_IT_I16, .len = 14, .dt = GC_DT_F32, .res32 = (0.0000002f), .has_res = true}, /* 291 df561 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_F32, .res32 = (0.01f), .has_res = true, .bias32 = (1900.0f), .has_bias = true, .inv = 0, .has_inv = true}, /* 292 df564 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 1, .dt = GC_DT_U8}, /* 293 df_flag */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 2, .dt = GC_DT_U8}, /* 294 df_u2 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 3, .dt = GC_DT_U8}, /* 295 df_u3 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 4, .dt = GC_DT_U8}, /* 296 df_u4 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_U8}, /* 297 df_u5 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 6, .dt = GC_DT_U8}, /* 298 df_u6 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 7, .dt = GC_DT_U8}, /* 299 df_u7 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 8, .dt = GC_DT_U8}, /* 300 df_u8 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 10, .dt = GC_DT_U16}, /* 301 df_u10 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 12, .dt = GC_DT_U16}, /* 302 df_u12 */
	{.kind = GC_FR_DF, .it = GC_IT_U16, .len = 16, .dt = GC_DT_U16}, /* 303 df_u16 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 17, .dt = GC_DT_U32}, /* 304 df_u17 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 20, .dt = GC_DT_U32}, /* 305 df_u20 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 27, .dt = GC_DT_U32}, /* 306 df_u27 */
	{.kind = GC_FR_DF, .it = GC_IT_U32, .len = 30, .dt = GC_DT_U32}, /* 307 df_u30 */
	{.kind = GC_FR_DF, .it = GC_IT_U8, .len = 5, .dt = GC_DT_USIZE}, /* 308 df_leg_sat_len */
	{.kind = GC_FR_STR88591, .len = 5, .cap = 31}, /* 309 df_desc_str_w_len */
	{.kind = GC_FR_STR88591, .len = 8, .cap = 31}, /* 310 df_desc_str_w_len_u8 */
	{.kind = GC_FR_UTF8}, /* 311 df_msg1029_utf8_str */
	{.kind = GC_FR_B1059}, /* 312 df_msg1059_biases */
	{.kind = GC_FR_B1065}, /* 313 df_msg1065_biases */
	{.kind = GC_FR_B1230}, /* 314 df_msg1230_biases */
	{.kind = GC_FR_MSAT, .first = 0, .count = 1}, /* 315 msm123_sat */
	{.kind = GC_FR_MSAT, .first = 1, .count = 2}, /* 316 msm46_sat */
	{.kind = GC_FR_MSAT, .first = 3, .count = 4}, /* 317 msm57_glo_sat */
	{.kind = GC_FR_MSAT, .first = 7, .count = 4}, /* 318 msm57_sat */
	{.kind = GC_FR_STRUCT, .first = 11, .count = 5}, /* 319 msg1001_sat */
	{.kind = GC_FR_VEC, .elem = 319, .cap = 31}, /* 320 msg1001_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 16, .count = 7}, /* 321 msg1001 */
	{.kind = GC_FR_STRUCT, .first = 23, .count = 7}, /* 322 msg1002_sat */
	{.kind = GC_FR_VEC, .elem = 322, .cap = 31}, /* 323 msg1002_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 30, .count = 7}, /* 324 msg1002 */
	{.kind = GC_FR_STRUCT, .first = 37, .count = 9}, /* 325 msg1003_sat */
	{.kind = GC_FR_VEC, .elem = 325, .cap = 31}, /* 326 msg1003_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 46, .count = 7}, /* 327 msg1003 */
	{.kind = GC_FR_STRUCT, .first = 53, .count = 12}, /* 328 msg1004_sat */
	{.kind = GC_FR_VEC, .elem = 328, .cap = 31}, /* 329 msg1004_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 65, .count = 7}, /* 330 msg1004 */
	{.kind = GC_FR_STRUCT, .first = 72, .count = 12}, /* 331 msg1005 */
	{.kind = GC_FR_STRUCT, .first = 84, .count = 13}, /* 332 msg1006 */
	{.kind = GC_FR_STRUCT, .first = 97, .count = 3}, /* 333 msg1007 */
	{.kind = GC_FR_STRUCT, .first = 100, .count = 4}, /* 334 msg1008 */
	{.kind = GC_FR_STRUCT, .first = 104, .count = 6}, /* 335 msg1009_sat */
	{.kind = GC_FR_VEC, .elem = 335, .cap = 31}, /* 336 msg1009_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 110, .count = 7}, /* 337 msg1009 */
	{.kind = GC_FR_STRUCT, .first = 117, .count = 8}, /* 338 msg1010_sat */
	{.kind = GC_FR_VEC, .elem = 338, .cap = 31}, /* 339 msg1010_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 125, .count = 7}, /* 340 msg1010 */
	{.kind = GC_FR_STRUCT, .first = 132, .count = 10}, /* 341 msg1011_sat */
	{.kind = GC_FR_VEC, .elem = 341, .cap = 31}, /* 342 msg1011_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 142, .count = 7}, /* 343 msg1011 */
	{.kind = GC_FR_STRUCT, .first = 149, .count = 13}, /* 344 msg1012_sat */
	{.kind = GC_FR_VEC, .elem = 344, .cap = 31}, /* 345 msg1012_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 162, .count = 7}, /* 346 msg1012 */
	{.kind = GC_FR_STRUCT, .first = 169, .count = 3}, /* 347 msg1013_msg_id */
	{.kind = GC_FR_VEC, .elem = 347, .cap = 31}, /* 348 msg_1013_msg_id_vec */
	{.kind = GC_FR_STRUCT, .first = 172, .count = 6}, /* 349 msg1013 */
	{.kind = GC_FR_STRUCT, .first = 178, .count = 8}, /* 350 msg1014 */
	{.kind = GC_FR_STRUCT, .first = 186, .count = 4}, /* 351 msg1015_sat */
	{.kind = GC_FR_VECL, .elem = 351, .cap = 15, .len = 4}, /* 352 msg1015_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 190, .count = 7}, /* 353 msg1015 */
	{.kind = GC_FR_STRUCT, .first = 197, .count = 5}, /* 354 msg1016_sat */
	{.kind = GC_FR_VECL, .elem = 354, .cap = 15, .len = 4}, /* 355 msg1016_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 202, .count = 7}, /* 356 msg1016 */
	{.kind = GC_FR_STRUCT, .first = 209, .count = 6}, /* 357 msg1017_sat */
	{.kind = GC_FR_VECL, .elem = 357, .cap = 15, .len = 4}, /* 358 msg1017_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 215, .count = 7}, /* 359 msg1017 */
	{.kind = GC_FR_STRUCT, .first = 222, .count = 30}, /* 360 msg1019 */
	{.kind = GC_FR_STRUCT, .first = 252, .count = 38}, /* 361 msg1020 */
	{.kind = GC_FR_STRUCT, .first = 290, .count = 24}, /* 362 msg1021 */
	{.kind = GC_FR_STRUCT, .first = 314, .count = 27}, /* 363 msg1022 */
	{.kind = GC_FR_STRUCT, .first = 341, .count = 3}, /* 364 msg1023_gp_ellips */
	{.kind = GC_FR_GRID16, .elem = 364}, /* 365 grid_ellips */
	{.kind = GC_FR_STRUCT, .first = 344, .count = 16}, /* 366 msg1023 */
	{.kind = GC_FR_STRUCT, .first = 360, .count = 3}, /* 367 msg1023_gp_plane */
	{.kind = GC_FR_GRID16, .elem = 367}, /* 368 grid_plane */
	{.kind = GC_FR_STRUCT, .first = 363, .count = 16}, /* 369 msg1024 */
	{.kind = GC_FR_STRUCT, .first = 379, .count = 7}, /* 370 msg1025 */
	{.kind = GC_FR_STRUCT, .first = 386, .count = 8}, /* 371 msg1026 */
	{.kind = GC_FR_STRUCT, .first = 394, .count = 10}, /* 372 msg1027 */
	{.kind = GC_FR_STRUCT, .first = 404, .count = 4}, /* 373 msg1029 */
	{.kind = GC_FR_STRUCT, .first = 408, .count = 6}, /* 374 msg1030_sat */
	{.kind = GC_FR_VECL, .elem = 374, .cap = 31, .len = 5}, /* 375 msg1030_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 414, .count = 4}, /* 376 msg1030 */
	{.kind = GC_FR_STRUCT, .first = 418, .count = 6}, /* 377 msg1031_sat */
	{.kind = GC_FR_VECL, .elem = 377, .cap = 31, .len = 5}, /* 378 msg1031_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 424, .count = 4}, /* 379 msg1031 */
	{.kind = GC_FR_STRUCT, .first = 428, .count = 6}, /* 380 msg1032 */
	{.kind = GC_FR_STRUCT, .first = 434, .count = 7}, /* 381 msg1033 */
	{.kind = GC_FR_STRUCT, .first = 441, .count = 6}, /* 382 msg1034_sat */
	{.kind = GC_FR_VECL, .elem = 382, .cap = 31, .len = 5}, /* 383 msg1034_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 447, .count = 3}, /* 384 msg1034 */
	{.kind = GC_FR_STRUCT, .first = 450, .count = 6}, /* 385 msg1035_sat */
	{.kind = GC_FR_VECL, .elem = 385, .cap = 31, .len = 5}, /* 386 msg1035_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 456, .count = 3}, /* 387 msg1035 */
	{.kind = GC_FR_STRUCT, .first = 459, .count = 4}, /* 388 msg1037_sat */
	{.kind = GC_FR_VECL, .elem = 388, .cap = 15, .len = 4}, /* 389 msg1037_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 463, .count = 7}, /* 390 msg1037 */
	{.kind = GC_FR_STRUCT, .first = 470, .count = 5}, /* 391 msg1038_sat */
	{.kind = GC_FR_VECL, .elem = 391, .cap = 15, .len = 4}, /* 392 msg1038_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 475, .count = 7}, /* 393 msg1038 */
	{.kind = GC_FR_STRUCT, .first = 482, .count = 6}, /* 394 msg1039_sat */
	{.kind = GC_FR_VECL, .elem = 394, .cap = 15, .len = 4}, /* 395 msg1039_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 488, .count = 7}, /* 396 msg1039 */
	{.kind = GC_FR_STRUCT, .first = 495, .count = 30}, /* 397 msg1041 */
	{.kind = GC_FR_STRUCT, .first = 525, .count = 28}, /* 398 msg1042 */
	{.kind = GC_FR_STRUCT, .first = 553, .count = 29}, /* 399 msg1044 */
	{.kind = GC_FR_STRUCT, .first = 582, .count = 28}, /* 400 msg1045 */
	{.kind = GC_FR_STRUCT, .first = 610, .count = 31}, /* 401 msg1046 */
	{.kind = GC_FR_STRUCT, .first = 641, .count = 8}, /* 402 msg1057_sat */
	{.kind = GC_FR_VECL, .elem = 402, .cap = 60, .len = 6}, /* 403 msg1057_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 649, .count = 8}, /* 404 msg1057 */
	{.kind = GC_FR_STRUCT, .first = 657, .count = 4}, /* 405 msg1058_sat */
	{.kind = GC_FR_VECL, .elem = 405, .cap = 63, .len = 6}, /* 406 msg1058_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 661, .count = 7}, /* 407 msg1058 */
	{.kind = GC_FR_STRUCT, .first = 668, .count = 7}, /* 408 msg1059 */
	{.kind = GC_FR_STRUCT, .first = 675, .count = 11}, /* 409 msg1060_sat */
	{.kind = GC_FR_VECL, .elem = 409, .cap = 39, .len = 6}, /* 410 msg1060_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 686, .count = 8}, /* 411 msg1060 */
	{.kind = GC_FR_STRUCT, .first = 694, .count = 3}, /* 412 msg1061_sat */
	{.kind = GC_FR_VECL, .elem = 412, .cap = 63, .len = 6}, /* 413 msg1061_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 697, .count = 7}, /* 414 msg1061 */
	{.kind = GC_FR_STRUCT, .first = 704, .count = 2}, /* 415 msg1062_sat */
	{.kind = GC_FR_VECL, .elem = 415, .cap = 63, .len = 6}, /* 416 msg1062_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 706, .count = 7}, /* 417 msg1062 */
	{.kind = GC_FR_STRUCT, .first = 713, .count = 8}, /* 418 msg1063_sat */
	{.kind = GC_FR_VECL, .elem = 418, .cap = 60, .len = 6}, /* 419 msg1063_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 721, .count = 8}, /* 420 msg1063 */
	{.kind = GC_FR_STRUCT, .first = 729, .count = 4}, /* 421 msg1064_sat */
	{.kind = GC_FR_VECL, .elem = 421, .cap = 63, .len = 6}, /* 422 msg1064_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 733, .count = 7}, /* 423 msg1064 */
	{.kind = GC_FR_STRUCT, .first = 740, .count = 7}, /* 424 msg1065 */
	{.kind = GC_FR_STRUCT, .first = 747, .count = 11}, /* 425 msg1066_sat */
	{.kind = GC_FR_VECL, .elem = 425, .cap = 39, .len = 6}, /* 426 msg1066_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 758, .count = 8}, /* 427 msg1066 */
	{.kind = GC_FR_STRUCT, .first = 766, .count = 3}, /* 428 msg1067_sat */
	{.kind = GC_FR_VECL, .elem = 428, .cap = 63, .len = 6}, /* 429 msg1067_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 769, .count = 7}, /* 430 msg1067 */
	{.kind = GC_FR_STRUCT, .first = 776, .count = 2}, /* 431 msg1068_sat */
	{.kind = GC_FR_VECL, .elem = 431, .cap = 63, .len = 6}, /* 432 msg1068_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 778, .count = 7}, /* 433 msg1068 */
	{.kind = GC_FR_MSIG, .first = 785, .count = 1, .gnss = 0}, /* 434 msg1071_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 434}, /* 435 msg1071_data */
	{.kind = GC_FR_STRUCT, .first = 786, .count = 10}, /* 436 msg1071 */
	{.kind = GC_FR_MSIG, .first = 796, .count = 3, .gnss = 0}, /* 437 msg1072_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 437}, /* 438 msg1072_data */
	{.kind = GC_FR_STRUCT, .first = 799, .count = 10}, /* 439 msg1072 */
	{.kind = GC_FR_MSIG, .first = 809, .count = 4, .gnss = 0}, /* 440 msg1073_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 440}, /* 441 msg1073_data */
	{.kind = GC_FR_STRUCT, .first = 813, .count = 10}, /* 442 msg1073 */
	{.kind = GC_FR_MSIG, .first = 823, .count = 5, .gnss = 0}, /* 443 msg1074_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 443}, /* 444 msg1074_data */
	{.kind = GC_FR_STRUCT, .first = 828, .count = 10}, /* 445 msg1074 */
	{.kind = GC_FR_MSIG, .first = 838, .count = 6, .gnss = 0}, /* 446 msg1075_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 446}, /* 447 msg1075_data */
	{.kind = GC_FR_STRUCT, .first = 844, .count = 10}, /* 448 msg1075 */
	{.kind = GC_FR_MSIG, .first = 854, .count = 5, .gnss = 0}, /* 449 msg1076_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 449}, /* 450 msg1076_data */
	{.kind = GC_FR_STRUCT, .first = 859, .count = 10}, /* 451 msg1076 */
	{.kind = GC_FR_MSIG, .first = 869, .count = 6, .gnss = 0}, /* 452 msg1077_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 452}, /* 453 msg1077_data */
	{.kind = GC_FR_STRUCT, .first = 875, .count = 10}, /* 454 msg1077 */
	{.kind = GC_FR_MSIG, .first = 885, .count = 1, .gnss = 1}, /* 455 msg1081_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 455}, /* 456 msg1081_data */
	{.kind = GC_FR_STRUCT, .first = 886, .count = 11}, /* 457 msg1081 */
	{.kind = GC_FR_MSIG, .first = 897, .count = 3, .gnss = 1}, /* 458 msg1082_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 458}, /* 459 msg1082_data */
	{.kind = GC_FR_STRUCT, .first = 900, .count = 11}, /* 460 msg1082 */
	{.kind = GC_FR_MSIG, .first = 911, .count = 4, .gnss = 1}, /* 461 msg1083_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 461}, /* 462 msg1083_data */
	{.kind = GC_FR_STRUCT, .first = 915, .count = 11}, /* 463 msg1083 */
	{.kind = GC_FR_MSIG, .first = 926, .count = 5, .gnss = 1}, /* 464 msg1084_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 464}, /* 465 msg1084_data */
	{.kind = GC_FR_STRUCT, .first = 931, .count = 11}, /* 466 msg1084 */
	{.kind = GC_FR_MSIG, .first = 942, .count = 6, .gnss = 1}, /* 467 msg1085_sig */
	{.kind = GC_FR_MSEG, .elem = 317, .elem2 = 467}, /* 468 msg1085_data */
	{.kind = GC_FR_STRUCT, .first = 948, .count = 11}, /* 469 msg1085 */
	{.kind = GC_FR_MSIG, .first = 959, .count = 5, .gnss = 1}, /* 470 msg1086_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 470}, /* 471 msg1086_data */
	{.kind = GC_FR_STRUCT, .first = 964, .count = 11}, /* 472 msg1086 */
	{.kind = GC_FR_MSIG, .first = 975, .count = 6, .gnss = 1}, /* 473 msg1087_sig */
	{.kind = GC_FR_MSEG, .elem = 317, .elem2 = 473}, /* 474 msg1087_data */
	{.kind = GC_FR_STRUCT, .first = 981, .count = 11}, /* 475 msg1087 */
	{.kind = GC_FR_MSIG, .first = 992, .count = 1, .gnss = 2}, /* 476 msg1091_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 476}, /* 477 msg1091_data */
	{.kind = GC_FR_STRUCT, .first = 993, .count = 10}, /* 478 msg1091 */
	{.kind = GC_FR_MSIG, .first = 1003, .count = 3, .gnss = 2}, /* 479 msg1092_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 479}, /* 480 msg1092_data */
	{.kind = GC_FR_STRUCT, .first = 1006, .count = 10}, /* 481 msg1092 */
	{.kind = GC_FR_MSIG, .first = 1016, .count = 4, .gnss = 2}, /* 482 msg1093_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 482}, /* 483 msg1093_data */
	{.kind = GC_FR_STRUCT, .first = 1020, .count = 10}, /* 484 msg1093 */
	{.kind = GC_FR_MSIG, .first = 1030, .count = 5, .gnss = 2}, /* 485 msg1094_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 485}, /* 486 msg1094_data */
	{.kind = GC_FR_STRUCT, .first = 1035, .count = 10}, /* 487 msg1094 */
	{.kind = GC_FR_MSIG, .first = 1045, .count = 6, .gnss = 2}, /* 488 msg1095_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 488}, /* 489 msg1095_data */
	{.kind = GC_FR_STRUCT, .first = 1051, .count = 10}, /* 490 msg1095 */
	{.kind = GC_FR_MSIG, .first = 1061, .count = 5, .gnss = 2}, /* 491 msg1096_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 491}, /* 492 msg1096_data */
	{.kind = GC_FR_STRUCT, .first = 1066, .count = 10}, /* 493 msg1096 */
	{.kind = GC_FR_MSIG, .first = 1076, .count = 6, .gnss = 2}, /* 494 msg1097_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 494}, /* 495 msg1097_data */
	{.kind = GC_FR_STRUCT, .first = 1082, .count = 10}, /* 496 msg1097 */
	{.kind = GC_FR_MSIG, .first = 1092, .count = 1, .gnss = 3}, /* 497 msg1101_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 497}, /* 498 msg1101_data */
	{.kind = GC_FR_STRUCT, .first = 1093, .count = 10}, /* 499 msg1101 */
	{.kind = GC_FR_MSIG, .first = 1103, .count = 3, .gnss = 3}, /* 500 msg1102_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 500}, /* 501 msg1102_data */
	{.kind = GC_FR_STRUCT, .first = 1106, .count = 10}, /* 502 msg1102 */
	{.kind = GC_FR_MSIG, .first = 1116, .count = 4, .gnss = 3}, /* 503 msg1103_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 503}, /* 504 msg1103_data */
	{.kind = GC_FR_STRUCT, .first = 1120, .count = 10}, /* 505 msg1103 */
	{.kind = GC_FR_MSIG, .first = 1130, .count = 5, .gnss = 3}, /* 506 msg1104_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 506}, /* 507 msg1104_data */
	{.kind = GC_FR_STRUCT, .first = 1135, .count = 10}, /* 508 msg1104 */
	{.kind = GC_FR_MSIG, .first = 1145, .count = 6, .gnss = 3}, /* 509 msg1105_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 509}, /* 510 msg1105_data */
	{.kind = GC_FR_STRUCT, .first = 1151, .count = 10}, /* 511 msg1105 */
	{.kind = GC_FR_MSIG, .first = 1161, .count = 5, .gnss = 3}, /* 512 msg1106_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 512}, /* 513 msg1106_data */
	{.kind = GC_FR_STRUCT, .first = 1166, .count = 10}, /* 514 msg1106 */
	{.kind = GC_FR_MSIG, .first = 1176, .count = 6, .gnss = 3}, /* 515 msg1107_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 515}, /* 516 msg1107_data */
	{.kind = GC_FR_STRUCT, .first = 1182, .count = 10}, /* 517 msg1107 */
	{.kind = GC_FR_MSIG, .first = 1192, .count = 1, .gnss = 4}, /* 518 msg1111_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 518}, /* 519 msg1111_data */
	{.kind = GC_FR_STRUCT, .first = 1193, .count = 10}, /* 520 msg1111 */
	{.kind = GC_FR_MSIG, .first = 1203, .count = 3, .gnss = 4}, /* 521 msg1112_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 521}, /* 522 msg1112_data */
	{.kind = GC_FR_STRUCT, .first = 1206, .count = 10}, /* 523 msg1112 */
	{.kind = GC_FR_MSIG, .first = 1216, .count = 4, .gnss = 4}, /* 524 msg1113_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 524}, /* 525 msg1113_data */
	{.kind = GC_FR_STRUCT, .first = 1220, .count = 10}, /* 526 msg1113 */
	{.kind = GC_FR_MSIG, .first = 1230, .count = 5, .gnss = 4}, /* 527 msg1114_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 527}, /* 528 msg1114_data */
	{.kind = GC_FR_STRUCT, .first = 1235, .count = 10}, /* 529 msg1114 */
	{.kind = GC_FR_MSIG, .first = 1245, .count = 6, .gnss = 4}, /* 530 msg1115_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 530}, /* 531 msg1115_data */
	{.kind = GC_FR_STRUCT, .first = 1251, .count = 10}, /* 532 msg1115 */
	{.kind = GC_FR_MSIG, .first = 1261, .count = 5, .gnss = 4}, /* 533 msg1116_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 533}, /* 534 msg1116_data */
	{.kind = GC_FR_STRUCT, .first = 1266, .count = 10}, /* 535 msg1116 */
	{.kind = GC_FR_MSIG, .first = 1276, .count = 6, .gnss = 4}, /* 536 msg1117_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 536}, /* 537 msg1117_data */
	{.kind = GC_FR_STRUCT, .first = 1282, .count = 10}, /* 538 msg1117 */
	{.kind = GC_FR_MSIG, .first = 1292, .count = 1, .gnss = 5}, /* 539 msg1121_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 539}, /* 540 msg1121_data */
	{.kind = GC_FR_STRUCT, .first = 1293, .count = 10}, /* 541 msg1121 */
	{.kind = GC_FR_MSIG, .first = 1303, .count = 3, .gnss = 5}, /* 542 msg1122_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 542}, /* 543 msg1122_data */
	{.kind = GC_FR_STRUCT, .first = 1306, .count = 10}, /* 544 msg1122 */
	{.kind = GC_FR_MSIG, .first = 1316, .count = 4, .gnss = 5}, /* 545 msg1123_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 545}, /* 546 msg1123_data */
	{.kind = GC_FR_STRUCT, .first = 1320, .count = 10}, /* 547 msg1123 */
	{.kind = GC_FR_MSIG, .first = 1330, .count = 5, .gnss = 5}, /* 548 msg1124_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 548}, /* 549 msg1124_data */
	{.kind = GC_FR_STRUCT, .first = 1335, .count = 10}, /* 550 msg1124 */
	{.kind = GC_FR_MSIG, .first = 1345, .count = 6, .gnss = 5}, /* 551 msg1125_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 551}, /* 552 msg1125_data */
	{.kind = GC_FR_STRUCT, .first = 1351, .count = 10}, /* 553 msg1125 */
	{.kind = GC_FR_MSIG, .first = 1361, .count = 5, .gnss = 5}, /* 554 msg1126_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 554}, /* 555 msg1126_data */
	{.kind = GC_FR_STRUCT, .first = 1366, .count = 10}, /* 556 msg1126 */
	{.kind = GC_FR_MSIG, .first = 1376, .count = 6, .gnss = 5}, /* 557 msg1127_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 557}, /* 558 msg1127_data */
	{.kind = GC_FR_STRUCT, .first = 1382, .count = 10}, /* 559 msg1127 */
	{.kind = GC_FR_MSIG, .first = 1392, .count = 1, .gnss = 6}, /* 560 msg1131_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 560}, /* 561 msg1131_data */
	{.kind = GC_FR_STRUCT, .first = 1393, .count = 10}, /* 562 msg1131 */
	{.kind = GC_FR_MSIG, .first = 1403, .count = 3, .gnss = 6}, /* 563 msg1132_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 563}, /* 564 msg1132_data */
	{.kind = GC_FR_STRUCT, .first = 1406, .count = 10}, /* 565 msg1132 */
	{.kind = GC_FR_MSIG, .first = 1416, .count = 4, .gnss = 6}, /* 566 msg1133_sig */
	{.kind = GC_FR_MSEG, .elem = 315, .elem2 = 566}, /* 567 msg1133_data */
	{.kind = GC_FR_STRUCT, .first = 1420, .count = 10}, /* 568 msg1133 */
	{.kind = GC_FR_MSIG, .first = 1430, .count = 5, .gnss = 6}, /* 569 msg1134_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 569}, /* 570 msg1134_data */
	{.kind = GC_FR_STRUCT, .first = 1435, .count = 10}, /* 571 msg1134 */
	{.kind = GC_FR_MSIG, .first = 1445, .count = 6, .gnss = 6}, /* 572 msg1135_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 572}, /* 573 msg1135_data */
	{.kind = GC_FR_STRUCT, .first = 1451, .count = 10}, /* 574 msg1135 */
	{.kind = GC_FR_MSIG, .first = 1461, .count = 5, .gnss = 6}, /* 575 msg1136_sig */
	{.kind = GC_FR_MSEG, .elem = 316, .elem2 = 575}, /* 576 msg1136_data */
	{.kind = GC_FR_STRUCT, .first = 1466, .count = 10}, /* 577 msg1136 */
	{.kind = GC_FR_MSIG, .first = 1476, .count = 6, .gnss = 6}, /* 578 msg1137_sig */
	{.kind = GC_FR_MSEG, .elem = 318, .elem2 = 578}, /* 579 msg1137_data */
	{.kind = GC_FR_STRUCT, .first = 1482, .count = 10}, /* 580 msg1137 */
	{.kind = GC_FR_STRUCT, .first = 1492, .count = 3}, /* 581 msg1230 */
	{.kind = GC_FR_STRUCT, .first = 1495, .count = 2}, /* 582 msg1300 */
	{.kind = GC_FR_STRUCT, .first = 1497, .count = 19}, /* 583 msg1301 */
	{.kind = GC_FR_STRUCT, .first = 1516, .count = 1}, /* 584 msg1302_link */
	{.kind = GC_FR_VECL, .elem = 584, .cap = 7, .len = 3}, /* 585 msg1302_link_vec */
	{.kind = GC_FR_STRUCT, .first = 1517, .count = 4}, /* 586 msg1302 */
	{.kind = GC_FR_STRUCT, .first = 1521, .count = 6}, /* 587 msg1303_sat */
	{.kind = GC_FR_VECL, .elem = 587, .cap = 31, .len = 5}, /* 588 msg1303_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 1527, .count = 4}, /* 589 msg1303 */
	{.kind = GC_FR_STRUCT, .first = 1531, .count = 6}, /* 590 msg1304_sat */
	{.kind = GC_FR_VECL, .elem = 590, .cap = 31, .len = 5}, /* 591 msg1304_sat_vec */
	{.kind = GC_FR_STRUCT, .first = 1537, .count = 4}, /* 592 msg1304 */
};

static const gc_rr_msg GC_RR_MSGS[] = {
	{1001, "Msg1001", 321},
	{1002, "Msg1002", 324},
	{1003, "Msg1003", 327},
	{1004, "Msg1004", 330},
	{1005, "Msg1005", 331},
	{1006, "Msg1006", 332},
	{1007, "Msg1007", 333},
	{1008, "Msg1008", 334},
	{1009, "Msg1009", 337},
	{1010, "Msg1010", 340},
	{1011, "Msg1011", 343},
	{1012, "Msg1012", 346},
	{1013, "Msg1013", 349},
	{1014, "Msg1014", 350},
	{1015, "Msg1015", 353},
	{1016, "Msg1016", 356},
	{1017, "Msg1017", 359},
	{1019, "Msg1019", 360},
	{1020, "Msg1020", 361},
	{1021, "Msg1021", 362},
	{1022, "Msg1022", 363},
	{1023, "Msg1023", 366},
	{1024, "Msg1024", 369},
	{1025, "Msg1025", 370},
	{1026, "Msg1026", 371},
	{1027, "Msg1027", 372},
	{1029, "Msg1029", 373},
	{1030, "Msg1030", 376},
	{1031, "Msg1031", 379},
	{1032, "Msg1032", 380},
	{1033, "Msg1033", 381},
	{1034, "Msg1034", 384},
	{1035, "Msg1035", 387},
	{1037, "Msg1037", 390},
	{1038, "Msg1038", 393},
	{1039, "Msg1039", 396},
	{1041, "Msg1041", 397},
	{1042, "Msg1042", 398},
	{1044, "Msg1044", 399},
	{1045, "Msg1045", 400},
	{1046, "Msg1046", 401},
	{1057, "Msg1057", 404},
	{1058, "Msg1058", 407},
	{1059, "Msg1059", 408},
	{1060, "Msg1060", 411},
	{1061, "Msg1061", 414},
	{1062, "Msg1062", 417},
	{1063, "Msg1063", 420},
	{1064, "Msg1064", 423},
	{1065, "Msg1065", 424},
	{1066, "Msg1066", 427},
	{1067, "Msg1067", 430},
	{1068, "Msg1068", 433},
	{1071, "Msg1071", 436},
	{1072, "Msg1072", 439},
	{1073, "Msg1073", 442},
	{1074, "Msg1074", 445},
	{1075, "Msg1075", 448},
	{1076, "Msg1076", 451},
	{1077, "Msg1077", 454},
	{1081, "Msg1081", 457},
	{1082, "Msg1082", 460},
	{1083, "Msg1083", 463},
	{1084, "Msg1084", 466},
	{1085, "Msg1085", 469},
	{1086, "Msg1086", 472},
	{1087, "Msg1087", 475},
	{1091, "Msg1091", 478},
	{1092, "Msg1092", 481},
	{1093, "Msg1093", 484},
	{1094, "Msg1094", 487},
	{1095, "Msg1095", 490},
	{1096, "Msg1096", 493},
	{1097, "Msg1097", 496},
	{1101, "Msg1101", 499},
	{1102, "Msg1102", 502},
	{1103, "Msg1103", 505},
	{1104, "Msg1104", 508},
	{1105, "Msg1105", 511},
	{1106, "Msg1106", 514},
	{1107, "Msg1107", 517},
	{1111, "Msg1111", 520},
	{1112, "Msg1112", 523},
	{1113, "Msg1113", 526},
	{1114, "Msg1114", 529},
	{1115, "Msg1115", 532},
	{1116, "Msg1116", 535},
	{1117, "Msg1117", 538},
	{1121, "Msg1121", 541},
	{1122, "Msg1122", 544},
	{1123, "Msg1123", 547},
	{1124, "Msg1124", 550},
	{1125, "Msg1125", 553},
	{1126, "Msg1126", 556},
	{1127, "Msg1127", 559},
	{1131, "Msg1131", 562},
	{1132, "Msg1132", 565},
	{1133, "Msg1133", 568},
	{1134, "Msg1134", 571},
	{1135, "Msg1135", 574},
	{1136, "Msg1136", 577},
	{1137, "Msg1137", 580},
	{1230, "Msg1230", 581},
	{1300, "Msg1300", 582},
	{1301, "Msg1301", 583},
	{1302, "Msg1302", 586},
	{1303, "Msg1303", 589},
	{1304, "Msg1304", 592},
};
/* clang-format on */

#endif
