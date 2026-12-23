// Copyright 2015-2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#ifndef _MIC_ARRAY_CONF_DEFAULT_H_
#define _MIC_ARRAY_CONF_DEFAULT_H_

/**
 * @file mic_array_conf_default.h
 * @brief Default configuration define for mic-array build time config.
 *
 * This header provides default values for all mic array configuration macros
 * if they are not defined by the application.
 *
 * To override, define in the 'mic_array_conf.h' file or as compile time define in the
 * application's CMakeLists.txt
 */

// ---------------------------------------------------------------------------
// Defaults for MIC_ARRAY_CONFIG_* macros (build-time config)
// ---------------------------------------------------------------------------

/** @brief Number of PDM microphone channels.
 * Default: 2
*/
#ifndef MIC_ARRAY_CONFIG_MIC_COUNT
#define MIC_ARRAY_CONFIG_MIC_COUNT  (2)
#endif

/** @brief Number of input mic channels - This is the width of the pdm port.
 * Default: MIC_ARRAY_CONFIG_MIC_COUNT
*/
#ifndef MIC_ARRAY_CONFIG_MIC_IN_COUNT
#define MIC_ARRAY_CONFIG_MIC_IN_COUNT   (MIC_ARRAY_CONFIG_MIC_COUNT)
#endif


/** @brief Use interrupt-driven PDM capture (1 = ISR, 0 = polling/task).
 * Default: 1 -> Use ISR
*/
#ifndef MIC_ARRAY_CONFIG_USE_PDM_ISR
#define MIC_ARRAY_CONFIG_USE_PDM_ISR    (1)
#endif

/**
 * @brief PCM samples per frame emitted by the driver.
 * Must be >= 1.
 * Default: 1
 */
#ifndef MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME
# define MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME    (1)
#else
# if ((MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME) < 1)
#  error MIC_ARRAY_CONFIG_SAMPLES_PER_FRAME must be positive.
# endif
#endif

/** @brief Enable DC elimination on the PCM output (1 = enabled).
 * Default: 1
*/
#ifndef MIC_ARRAY_CONFIG_USE_DC_ELIMINATION
# define MIC_ARRAY_CONFIG_USE_DC_ELIMINATION    (1)
#endif

/** @brief Largest PDM frequency change, as a fraction 1/N of the previous frequency, that the
 * mics keep running through when the mic array is restarted.
 *
 * A larger change makes the mics reboot. See @ref MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US.
 * Default: 16 -> changes of up to 1/16, such as 750 kHz to 768 kHz
*/
#ifndef MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_DIV
# define MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_DIV    (16)
#endif

/** @brief Time in microseconds to hold the PDM clock stopped when the mic array is restarted
 * with a PDM frequency change larger than 1/@ref MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_DIV.
 *
 * This makes the mics reboot before any data is captured. The decimator and DC elimination
 * filter history is also cleared. Set to 0 to disable both.
 *
 * Increase this if the mics take longer to respond to the clock stopping. If it is too short,
 * there is a click in the output after the restart.
 *
 * The time is counted in PDM clock cycles, so it doesn't depend on the reference clock. The master
 * clock must already be running at `pdm_rx_resources_t.mclk_freq` when the mic array is initialised.
 * Must be <= 10000.
 * Default: 100
*/
#ifndef MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US
# define MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US    (100)
#else
# if ((MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US) > 10000)
#  error MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US must be at most 10000, to fit in the 16-bit port timer.
# endif
#endif

#endif // _MIC_ARRAY_CONF_DEFAULT_H_
