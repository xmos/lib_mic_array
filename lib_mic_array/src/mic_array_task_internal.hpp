// Copyright 2022-2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.
#pragma once

#include <stdint.h>
#include "mic_array.h"
#include "mic_array/etc/filters_default.h"

#ifdef __cplusplus
using TMicArray =  mic_array::MicArray<MIC_ARRAY_CONFIG_MIC_COUNT,
                        mic_array::Decimator<MIC_ARRAY_CONFIG_MIC_COUNT>,
                        mic_array::StandardPdmRxService<MIC_ARRAY_CONFIG_MIC_IN_COUNT,
                                                        MIC_ARRAY_CONFIG_MIC_COUNT>,
                        // std::conditional uses USE_DCOE to determine which
                        // sample filter is used.
                        typename std::conditional<MIC_ARRAY_CONFIG_USE_DC_ELIMINATION,
                                            mic_array::DcoeSampleFilter<MIC_ARRAY_CONFIG_MIC_COUNT>,
                                            mic_array::NopSampleFilter<MIC_ARRAY_CONFIG_MIC_COUNT>>::type,
                        mic_array::FrameOutputHandler<MIC_ARRAY_CONFIG_MIC_COUNT,
                                                      MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME,
                                                      mic_array::ChannelFrameTransmitter>>;

using TMicArray1MicOverride = mic_array::MicArray<1,
                        mic_array::Decimator<1>,
                        mic_array::StandardPdmRxService<1, 1>,
                        typename std::conditional<MIC_ARRAY_CONFIG_USE_DC_ELIMINATION,
                                            mic_array::DcoeSampleFilter<1>,
                                            mic_array::NopSampleFilter<1>>::type,
                        mic_array::FrameOutputHandler<1,
                                                      MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME,
                                                      mic_array::ChannelFrameTransmitter>>;
union UStg2_filter_state {
  int32_t filter_state_df_6[MIC_ARRAY_CONFIG_MIC_COUNT][STAGE2_TAP_COUNT];
  int32_t filter_state_df_3[MIC_ARRAY_CONFIG_MIC_COUNT][MIC_ARRAY_32K_STAGE_2_TAP_COUNT];
  int32_t filter_state_df_2[MIC_ARRAY_CONFIG_MIC_COUNT][MIC_ARRAY_48K_STAGE_2_TAP_COUNT];
};

union UPdmRx_out_block {
  uint32_t out_block_df_6[MIC_ARRAY_CONFIG_MIC_COUNT][6];
  uint32_t out_block_df_3[MIC_ARRAY_CONFIG_MIC_COUNT][3];
  uint32_t out_block_df_2[MIC_ARRAY_CONFIG_MIC_COUNT][2];
};

union UPdmRx_out_block_double_buf {
  uint32_t __attribute__((aligned (8))) out_block_double_buf_df_6[2][MIC_ARRAY_CONFIG_MIC_IN_COUNT * 6];
  uint32_t __attribute__((aligned (8))) out_block_double_buf_df_3[2][MIC_ARRAY_CONFIG_MIC_IN_COUNT * 3];
  uint32_t __attribute__((aligned (8))) out_block_double_buf_df_2[2][MIC_ARRAY_CONFIG_MIC_IN_COUNT * 2];
};

union UStg2_filter_state stg2_filter_state_mem;
union UPdmRx_out_block pdm_rx_out_block;
union UPdmRx_out_block_double_buf __attribute__((aligned (8))) pdm_rx_out_block_double_buf; // deinterleave() functions expect dword alignment

inline const uint32_t* stage_1_filter(unsigned stg2_dec_factor) {
  // stg2 decimation factor also seems to affect the stage1 filter used
  return (stg2_dec_factor == 2) ? &stage1_48k_coefs[0] : ((stg2_dec_factor == 3) ? &stage1_32k_coefs[0] : &stage1_coef[0]);
}
inline const int32_t* stage_2_filter(unsigned stg2_dec_factor) {
    return (stg2_dec_factor == 2) ? &stage2_48k_coefs[0] : ((stg2_dec_factor == 3) ? &stage2_32k_coefs[0] : &stage2_coef[0]);
}
inline const right_shift_t stage_2_shift(unsigned stg2_dec_factor) {
    return (stg2_dec_factor == 2) ? stage2_48k_shift : ((stg2_dec_factor == 3) ? stage2_32k_shift : stage2_shr);
}
inline unsigned stage_2_num_taps(unsigned stg2_dec_factor) {
    return (stg2_dec_factor == 2) ? MIC_ARRAY_48K_STAGE_2_TAP_COUNT : ((stg2_dec_factor == 3) ? MIC_ARRAY_32K_STAGE_2_TAP_COUNT : STAGE2_TAP_COUNT);
}
inline int32_t* stage_2_state_memory(unsigned stg2_dec_factor) {
   return (stg2_dec_factor == 2) ? (int32_t*)stg2_filter_state_mem.filter_state_df_2 \
            : ((stg2_dec_factor == 3) ? (int32_t*)stg2_filter_state_mem.filter_state_df_3 \
            : (int32_t*)stg2_filter_state_mem.filter_state_df_6);
}

inline uint32_t* get_pdm_rx_out_block(unsigned stg2_dec_factor) {
   return (stg2_dec_factor == 2) ? (uint32_t*)pdm_rx_out_block.out_block_df_2 \
            : ((stg2_dec_factor == 3) ? (uint32_t*)pdm_rx_out_block.out_block_df_3 \
            : (uint32_t*)pdm_rx_out_block.out_block_df_6);
}

inline uint32_t* get_pdm_rx_out_block_double_buf(unsigned stg2_dec_factor) {
   return (stg2_dec_factor == 2) ? (uint32_t*)pdm_rx_out_block_double_buf.out_block_double_buf_df_6 \
            : ((stg2_dec_factor == 3) ? (uint32_t*)pdm_rx_out_block_double_buf.out_block_double_buf_df_3 \
            : (uint32_t*)pdm_rx_out_block_double_buf.out_block_double_buf_df_2);
}

#endif // __cplusplus

MA_C_API
void init_mic_array_storage(void);

MA_C_API
void init_mics_custom_filter(pdm_rx_resources_t* pdm_res, mic_array_conf_t* mic_array_conf);

MA_C_API
void init_mics_default_filter(pdm_rx_resources_t* pdm_res, const unsigned* channel_map, unsigned stg2_dec_factor);

/**
 * @brief Get the number of PDM words per channel to ignore when starting at `pdm_res->pdm_freq`.
 *
 * When the PDM frequency changes, a mic first keeps sending good data (up to about 0.4 ms has been
 * measured), and only then goes quiet while it reboots. Boot detection would accept this data and
 * mark the channel as ready, and the stuck words sent during the reboot would then be output as a
 * click. Ignoring the first MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_IGNORE_US of data avoids this.
 *
 * The frequency is compared with the one last passed to mic_array_pdm_clock_start(), so this must be
 * called before that function is called for the new frequency.
 *
 * @param pdm_res  Resources with the PDM frequency that is about to be started.
 * @returns MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_IGNORE_US in 32-bit words, rounded up. 0 on the first start, when
 *          the mics have no data to send yet, and if the frequency differs from the last one by no
 *          more than 1/MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_DIV, when the mics keep running.
 */
MA_C_API
unsigned pdm_ignore_words(const pdm_rx_resources_t* pdm_res);

MA_C_API
void set_output_channel(chanend_t c_frames_out);

MA_C_API
void shutdown_mic_array(void);

MA_C_API
void start_decimator_task();

MA_C_API
void start_mic_array_pdm_isr(chanend_t c_frames_out);

MA_C_API
void start_pdm_task(void);

MA_C_API
void init_1mic_override(void);

MA_C_API
void assert_mic_array_start_ready(void);
