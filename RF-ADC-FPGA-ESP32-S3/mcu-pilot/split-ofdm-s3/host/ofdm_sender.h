#ifndef DREAM_SPLIT_OFDM_HOST_SENDER_H
#define DREAM_SPLIT_OFDM_HOST_SENDER_H

#include "GlobalDefinitions.h"

void dream_split_ofdm_host_emit(const _COMPLEX *carriers, int carrier_count,
                                int sample_rate, int robustness_mode,
                                int spectrum_occupancy, int time_correction);

void dream_split_equalized_host_emit(const CEquSig *cells, int cell_count,
                                     int sample_rate, int robustness_mode,
                                     int spectrum_occupancy, int symbol_id);

void dream_split_prefft_host_emit(const _COMPLEX *samples, int sample_count,
                                  int sample_rate, int robustness_mode,
                                  int spectrum_occupancy,
                                  int time_correction);

void dream_split_synced_host_emit(const _COMPLEX *carriers, int carrier_count,
                                  int sample_rate, int robustness_mode,
                                  int spectrum_occupancy, int symbol_id);

void dream_split_timepilots_host_emit(const _COMPLEX *pilots, int pilot_count,
                                      int sample_rate, int robustness_mode,
                                      int spectrum_occupancy, int symbol_id);

void dream_split_timepilotsfloat_host_emit(const _COMPLEX *pilots,
                                           int pilot_count, int sample_rate,
                                           int robustness_mode,
                                           int spectrum_occupancy,
                                           int symbol_id);

void dream_split_channel_host_emit(const _COMPLEX *channel, int carrier_count,
                                   int sample_rate, int robustness_mode,
                                   int spectrum_occupancy, int symbol_id);

void dream_split_channelfloat_host_emit(const _COMPLEX *channel,
                                        int carrier_count, int sample_rate,
                                        int robustness_mode,
                                        int spectrum_occupancy,
                                        int symbol_id);

void dream_split_delayed_host_emit(const _COMPLEX *carriers, int carrier_count,
                                   int sample_rate, int robustness_mode,
                                   int spectrum_occupancy, int symbol_id);

void dream_split_wienercoeff_host_emit(const _COMPLEX *coefficients,
                                       int carrier_count, int tap_count,
                                       int sample_rate, int robustness_mode,
                                       int spectrum_occupancy, int symbol_id);

#endif
