// Copyright 2022-2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#pragma once

#include <cstdint>
#include <string>
#include <cassert>
#include <iostream>
#include <type_traits>
#include <functional>

#include <xcore/channel.h>

// This has caused problems previously, so just catch the problems here.
#if defined(MIC_COUNT)
# error Application must not define the following as precompiler macros: MIC_COUNT.
#endif

using namespace std;

namespace  mic_array {

  /**
   * @brief SampleFilter which does nothing.
   * 
   * To be used as the `TSampleFilter` template parameter of @ref MicArray when
   * no post-decimation filtering is desired.
   * 
   * Calls to `NopSampleFilter::Filter()` are intended to be optimized out at
   * compile time.
   * 
   * @tparam MIC_COUNT  Number of microphone channels.
   */
  template<unsigned MIC_COUNT>
  class NopSampleFilter 
  {
    public:
      /**
       * @brief Do nothing.
       */
      void Init(unsigned settle_samples = 0, const uint8_t* booting = nullptr) {};

      /**
       * @brief Do nothing.
       */
      void Filter(int32_t sample[MIC_COUNT]) {};
  };

  /**
   * @brief Filter which applies DC Offset Elimination (DCOE).
   * 
   * To be used as the `TSampleFilter` template parameter of @ref MicArray when
   * DCOE is desired as post-processing after the decimation filter.
   * 
   * The filter is a simple first-order IIR filter which applies the following
   * filter equation:
   * 
   * @code
   * R = 252.0 / 256.0
   * y[t] = R * y[t-1] + x[t] - x[t-1]
   * @endcode
   * 
   * @tparam MIC_COUNT  Number of microphone channels.
   */
  template<unsigned MIC_COUNT>
  class DcoeSampleFilter
  {

    protected:
      /**
       * @brief State of DCOE filters.
       */
      dcoe_chan_state_t state[MIC_COUNT];

      /**
       * @brief Number of samples still to be muted on each channel once its mic has booted.
       */
      unsigned settle[MIC_COUNT];

      /**
       * @brief `booting[k]` is set while the mic of channel `k` is booting. May be null.
       */
      const uint8_t* booting;

      /**
       * @brief Set while any channel is still being muted.
       */
      bool settling;

      /**
       * @brief Used by `Filter()` in place of `dcoe_filter()` while any channel is still muted.
       *
       * The channels start at different times, as each mic boots in its own time. For each channel:
       * - While its mic is booting, the output is zero and `settle[k]` isn't counted down.
       * - Once its mic has booted, the output stays at zero for the next `settle[k]` samples. The
       *   decimation filters still hold PDM silence during these, so their output is a step
       *   from zero to the mic's DC offset, and not audio.
       * - After that, the channel is filtered as normal.
       *
       * On every muted sample the filter state is set as if the output was zero and the input had
       * always been at this sample's value. The first sample output is then only the change
       * from the last muted sample, so the DC offset isn't heard.
       *
       * `settling` is cleared once no channel is muted, and this function isn't called again.
       *
       * @param sample Samples to be filtered. Updated in-place.
       */
      void FilterSettling(int32_t sample[MIC_COUNT]);

    public:

      /**
       * @brief Initialize the filter states.
       *
       * The filter states must be initialized prior to calls to `Filter()`.
       *
       * A mic's DC offset would make a step in the output when its audio starts. To avoid
       * this, each channel outputs zero until its mic has booted and it has then received
       * `settle_samples` samples. The filter starts from the last of these samples.
       *
       * @param settle_samples  Number of samples to mute on each channel once its mic has booted.
       * @param booting         Array of `MIC_COUNT` flags, set while the mic of each channel is booting,
       *                        see `StandardPdmRxService::Booting()`. It is read on every muted
       *                        sample. If null, the samples are counted from the first one.
       */
      void Init(unsigned settle_samples = 0, const uint8_t* booting = nullptr);

      /**
       * @brief Apply DCOE filter on samples.
       * 
       * `sample` is an array of samples to be filtered, and is updated 
       * in-place.
       * 
       * The filter states must have been initialized with a call to `Init()`
       * prior to calling this function.
       * 
       * @param sample Samples to be filtered. Updated in-place.
       */
      void Filter(int32_t sample[MIC_COUNT]);
  };
}

//////////////////////////////////////////////
// Template function implementations below. //
//////////////////////////////////////////////


template <unsigned MIC_COUNT>
void mic_array::DcoeSampleFilter<MIC_COUNT>::Init(
    unsigned settle_samples,
    const uint8_t* booting)
{
  dcoe_state_init(&state[0], MIC_COUNT);
  for(int k = 0; k < MIC_COUNT; k++)
    settle[k] = settle_samples;
  this->booting = booting;
  settling = (settle_samples != 0) || (booting != nullptr);
}


// Kept out of line so that Filter() stays small.
template <unsigned MIC_COUNT>
__attribute__((noinline))
void mic_array::DcoeSampleFilter<MIC_COUNT>::FilterSettling(
    int32_t sample[MIC_COUNT])
{
  settling = false;
  for(int k = 0; k < MIC_COUNT; k++){
    const bool is_booting = booting && booting[k];
    if(is_booting || settle[k]){
      if(!is_booting) settle[k]--;
      // The state holds R * y[t-1] - x[t-1]. With y[t-1] = 0, this is -x[t-1]. It is unsigned so that
      // it wraps for INT32_MIN, and dcoe_filter() wraps it back when it adds the next sample.
      state[k].prev_y = (int64_t)(0 - ((uint64_t)(uint32_t)sample[k] << 32));
      sample[k] = 0;
      settling = true;
    } else {
      dcoe_filter(&sample[k], &state[k], &sample[k], 1);
    }
  }
}


// Always inlined to avoid a second function call for every sample.
template <unsigned MIC_COUNT>
__attribute__((always_inline)) inline
void mic_array::DcoeSampleFilter<MIC_COUNT>::Filter(
    int32_t sample[MIC_COUNT])
{
  if(__builtin_expect(settling, false)){
    this->FilterSettling(sample);
    return;
  }
  dcoe_filter(&sample[0], &state[0], &sample[0], MIC_COUNT);
}