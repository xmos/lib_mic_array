// Copyright 2022-2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#pragma once

#include <cstdint>
#include <string>
#include <cassert>

#include <xcore/interrupt.h>
#include <xcore/channel_streaming.h>
#include <xcore/port.h>
#include <xcore/select.h>

#include "mic_array.h"
#include "Util.hpp"

// This has caused problems previously, so just catch the problems here.
#if defined(CHANNELS_IN) || defined(CHANNELS_OUT)
# error Application must not define the following as precompiler macros: CHANNELS_IN, CHANNELS_OUT.
#endif

using namespace std;
extern "C" {

  /**
   * @brief PDM rx interrupt configuration and context.
   */
  typedef struct {

    /**
     * Port on which PDM samples are received.
     */
    port_t p_pdm_mics;

    /**
     * Pointers to a pair of buffers used for storing captured PDM samples.
     *
     * The buffers themselves are allocated by the application and passed to
     * @ref mic_array::StandardPdmRxService::Init
     * The idea is that while the PDM rx ISR is filling
     * one buffer, the decimation thread is busy processing the contents of the
     * other buffer. If the real-time constraint is maintained, the decimation
     * thread will be finished with the contents of its buffer before the PDM rx
     * ISR fills the other buffer. Once full, the PDM rx ISR does a double
     * buffer pointer swap and hands the newly-filled buffer to the decimation
     * thread.
     */
    uint32_t* pdm_buffer[2];

    /**
     * Tracks the completeness of the buffer currently being filled.
     *
     * Each read of samples from `p_pdm_mics` gives one word of data. This
     * variable tracks how many more port reads are required before the current
     * buffer has been filled.
     */
    unsigned phase;

    /**
     * The number of words to read from `p_pdn_mics` to fill a buffer.
     */
    unsigned phase_reset;

    /**
     * Streaming chanend the PDM rx ISR uses to signal the decimation thread
     * that another buffer is full and ready to be processed.
     *
     * The streaming channel itself is allocated by @ref
     * mic_array::StandardPdmRxService, which owns the other end of the channel.
     */
    chanend_t c_pdm_data;

    /**
     * Used for detecting when the real-time constraint is violated by the
     * decimation thread.
     *
     * Each time the decimation thread is given a block of PDM data to process,
     * `credit` is reset to `2`. Each time the PDM rx ISR hands a block of PDM
     * data to the decimation thread, this is decremented.
     *
     * @par Deadlock Condition
     * @parblock
     * @ref mic_array::StandardPdmRxService uses a streaming channel to
     * facilitate communication between the two execution contexts used by the
     * mic array, the decimation thread and the PDM rx ISR. A streaming channel
     * is used because it allows the contexts to operate asynchronously.
     *
     * A channel has a 2 word buffer, and as long as there is room in the
     * buffer, an `OUT` instruction putting a word (in this case, a pointer)
     * into the channel is guaranteed not to block. This is important because
     * the PDM rx ISR is typically configured on the same hardware thread as the
     * decimation thread.
     *
     * If a thread is blocked on an `OUT` instruction to a channel, in order to
     * unblock the thread, an `IN` must be issued on the other end of that
     * channel. But because the PDM rx ISR is blocked, it cannot hand control
     * back to the decimation thread, which means the decimation thread can
     * never issue an `IN` instruction to unblock the ISR. The result is a
     * deadlock.
     *
     * Unfortunately, there is no way for a thread to query a chanend to
     * determine whether it will block if an `OUT` instruction is issued. That
     * is why `credit` is used. Before issuing an `OUT` to `c_pdm_data`, the PDM
     * rx ISR checks whether `credit` is non-zero. If so, the ISR issues the
     * `OUT` instruction as normal and decrements `credit`.
     *
     * If `credit` is zero, the default behavior of PDM rx ISR is to raise an
     * exception (`ET_ECALL`). This reflects the idea that it is generally
     * better if system-breaking errors loudly announce themselves (at least by
     * default). If using @ref mic_array::StandardPdmRxService, this behavior
     * can be changed by passing `false` in a call to
     * @ref mic_array::StandardPdmRxService::AssertOnDroppedBlock(), which will
     * allow blocks of PDM data to be silently dropped (while still avoiding a
     * permanent deadlock).
     * @endparblock
     */
    unsigned credit;

    /**
     * Controls and records anti-deadlock behavior.
     *
     * If the PDM rx ISR finds that `credit` is `0` when it's time to send a
     * filled buffer to the decimation thread, it uses `missed_blocks` to
     * control whether the PDM rx ISR should raise an exception or silently drop
     * the block of PDM data.
     *
     * If `missed_blocks` is `-1` (its default value) an exception is raised.
     * Otherwise `missed_blocks` is used to record the number of blocks that
     * have been quietly dropped.
     */
    unsigned missed_blocks;
  } pdm_rx_isr_context_t;

  /**
   * Configuration and context of the PDM rx ISR when @ref
   * mic_array::StandardPdmRxService is used in interrupt mode.
   *
   * `pdm_rx_isr` (`pdm_rx_isr.S`) directly allocates this object as
   * configuration and state parameters required by that interrupt routine.
   */
  extern pdm_rx_isr_context_t pdm_rx_isr_context;

  /**
   * @brief Configure port to use `pdm_rx_isr` as an interrupt routine.
   *
   * This function configures `p_pdm_mics` to use `pdm_rx_isr` as its interrupt
   * vector and enables the interrupt on the current hardware thread.
   *
   * This function does NOT unmask interrupts.
   *
   * @param p_pdm_mics Port resource to enable ISR on.
   */
  static inline
  void enable_pdm_rx_isr(
      const port_t p_pdm_mics)
  {
    #if defined(__XS3A__)
    asm volatile(
      "setc res[%0], %1       \n"
      "ldap r11, pdm_rx_isr   \n"
      "setv res[%0], r11      \n"
      "eeu res[%0]              "
        :
        : "r"(p_pdm_mics), "r"(XS1_SETC_IE_MODE_INTERRUPT)
        : "r11" );
    #else
    #warning "PDM rx ISR not supported yet on this architecture."
    #endif
  }
}


namespace  mic_array {
  /**
   * @brief PDM rx service which collects PDM sample data from a port
   * and uses a streaming channel to send a block of data by pointer further
   * down the mic array pipeline.
   *
   * This class template is intended to be used for the `TPdmRx`
   * template parameter of @ref MicArray, where it represents the @ref
   * MicArray::PdmRx component of the mic array.
   *
   * This class can run the PDM rx service either as a stand-alone thread or
   * through an interrupt.
   *
   * @par Inter-context Transfer
   * @parblock
   * A streaming channel is used to transfer control of the PDM data block
   * between execution contexts (i.e. thread->thread or ISR->thread).
   *
   * The mic array unit receives blocks of PDM data from an instance of this
   * class by calling @ref GetPdmBlock(), which blocks until a new PDM block is
   * available.
   * @endparblock
   *
   * `StandardPdmRxService` collects blocks of PDM samples from a
   * port and makes them available to the decimation thread as the blocks are
   * completed.
   *
   * This class provides the logic for aggregating PDM data taken from
   * a port into blocks, and provides methods
   * `ReadPort()`, `SendBlock()` and `GetPdmBlock()`.
   *
   * `ReadPort()` is responsible for reading 1 word of data from
   * `p_pdm_mics`.
   *
   * `SendBlock()` is provided a block of PDM data as a pointer and is
   * responsible for signaling that to the subsequent processing stage.
   *
   * `ReadPort()` and `SendBlock()` are used by `StandardPdmRxService` itself (when
   * running as a thread, rather than ISR).
   *
   * `GetPdmBlock()` is responsible for receiving a block of PDM data from
   * `SendBlock()` as a pointer, deinterleaving the buffer contents,
   * and returning a pointer to the PDM data in the format expected by the mic
   * array unit's decimator component.
   *
   * `GetPdmBlock()` is called by the decimation thread. The pair of functions,
   * `SendBlock()` and `GetPdmBlock()` facilitate inter-thread communication,
   * `SendBlock()` being called by the transmitting end of the communication
   * channel, and `GetPdmBlock()` being called by the receiving end.
   *
   * @par Layouts
   * @parblock
   * The buffer transferred by `SendBlock()` contains `CHANNELS_IN * this->pdm_out_words_per_channel`
   * words of PDM data for `CHANNELS_IN` microphone channels. The words are
   * stored in reverse order of arrival. \verbatim embed:rst
     See :cpp:func:`mic_array::deinterleave_pdm_samples` for additional details
     on this format.\endverbatim
   *
   * Within `GetPdmBlock()` (i.e. mic array thread) the PDM data block is
   * deinterleaved and copied to another buffer in the format required by the
   * decimator component, which is returned by `GetPdmBlock()`. This buffer
   * contains `CHANNELS_OUT * this->pdm_out_words_per_channel` words for
   * `CHANNELS_OUT` microphone channels.
   * @endparblock
   *
   *    * @par Channel Filtering
   * @parblock
   * In some cases an application may be required to capture more microphone
   * channels than should actually be processed by subsequent processing stages
   * (including the decimator component). For example, this may be the case if 4
   * microphone channels are desired but only an 8 bit wide port is physically
   * available to capture the samples.
   *
   * This class template has a parameter both for the number of channels to be
   * captured by the port (`CHANNELS_IN`), as well as for the number of channels
   * that are to be output for consumption by the `MicArray`'s decimator
   * component (`CHANNELS_OUT`).
   *
   * When the PDM microphones are in an SDR configuration, `CHANNELS_IN` must be
   * the width (in bits) of the XCore port to which the microphones are
   * physically connected. When in a DDR configuration, `CHANNELS_IN` must be
   * twice the width (in bits) of the XCore port to which the microphones are
   * physically connected.
   *
   * `CHANNELS_OUT` is the number of microphone channels to be consumed by the
   * mic array's decimator component (i.e. must be the same as the `MIC_COUNT`
   * template parameter of the decimator component). If all port pins are
   * connected to microphones, this parameter will generally be the same as
   * `CHANNELS_IN`.
   * @endparblock
   *
   * @par Channel Index (Re-)Mapping
   * @parblock
   *
   * The input channel index of a microphone depends on the pin to which it is
   * connected. Each pin connected to a port has a bit index for that port,
   * given in the 'Signal Description and GPIO' section of your package's
   * datasheet.
   *
   * Suppose an `N`-bit port is used to capture microphone data, and a
   * microphone is connected to bit `B` of that port.  In an SDR microphone
   * configuration, the input channel index of that microphone is `B`, the
   * same as the port bit index.
   *
   * In a DDR configuration, that microphone will be on either input channel
   * index `B` or `B+N`, depending on whether that microphone is configured for
   * in-phase capture or out-of-phase capture.
   *
   * Sometimes it may be desirable to re-order the microphone channel indices.
   * This is likely the case, for example, when `CHANNELS_IN > CHANNELS_OUT`.
   *
   * By default output channels are mapped from the input channels with the same
   * index. If `CHANNELS_IN > CHANNELS_OUT`, this means that the input channels
   * with the highest `CHANNELS_IN-CHANNELS_OUT` indices are dropped by default.
   *
   * The `MapChannel()` and `MapChannels()` methods can be used to specify a
   * non-default mapping from input channel indices to output channel indices.
   * It takes a pointer to a `CHANNELS_OUT`-element array specifying the input
   * channel index for each output channel.
   * @endparblock
   *
   *
   * @tparam CHANNELS_IN  The number of microphone channels to be captured by
   * the port. For example, if using a 4-bit port to capture 6 microphone
   * channels in a DDR configuration (because there are no 3 or 6 pin ports)
   * `CHANNELS_IN` should be ``8``, because that's how many must be captured,
   * even if two of them are stripped out before passing audio frames to
   * subsequent application stages.
   * @tparam CHANNELS_OUT The number of output microphone channels to be delivered by
   *                      this `StandardPdmRxService` instance.
   */
  template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
  class StandardPdmRxService
  {
    private:
      /**
       * @brief Port from which to collect PDM data.
       */
      port_t p_pdm_mics;

      /**
       * Number of words left to capture for the current block.
       */
      unsigned phase;

      /**
       * @brief PDM block redirection pointers.
       *
       * Each time a new block of data is ready, a double buffer pointer swap
       * is performed and `blocks[1]` is passed to `SubType::SendBlock()` so
       * that it can be signaled to the next processing stage.
       */
      uint32_t* blocks[2];
      volatile bool shutdown = false;
      volatile bool shutdown_complete = false;
      uint32_t num_phases;

      /**
       * @brief Streaming channel over which PDM blocks are sent.
       */
      streaming_channel_t c_pdm_blocks;

      /**
       * @brief Maps input channel indices to output channel indices.
       *
       * The output channel with index `k` will be derived from the input channel with index `channel_map[k]`.
       *
       * By default, the mapping will be direct (i.e. `channel_map[k] = k`).
       *
       * Set with the `MapChannel()` or `MapChannels()` methods.
       */
      unsigned channel_map[CHANNELS_OUT];

      uint32_t *pdm_out_block_ptr;

      volatile bool isr_used = false;

      /**
       * @brief Bit `k` is set while output channel `k` is still booting.
       *
       * During boot a microphone's data may read all 0s, all 1s or alternating bits. A
       * booting channel outputs PDM silence for the whole block, and becomes ready once
       * the two newest words received are none of these.
       */
      uint32_t boot_pending;

      /**
       * @brief Bit `k` is set if the previous word of booting channel `k` was mic data.
       * Only used when blocks hold one word per channel.
       */
      uint32_t boot_prev_good;

      /**
       * @brief Number of words per channel still to be ignored, see `IgnoreWords()`.
       */
      unsigned ignore_words;

      /**
       * @brief Number of words per channel still to wait for booting channels, see `BOOT_TIMEOUT_WORDS`.
       */
      unsigned boot_words_left;

      /**
       * @brief Check whether a PDM word is mic data, and not one sent by a booting mic.
       *
       * These words are not mic data:
       * - 0x00000000 and 0xFFFFFFFF: the data line is stuck while the mic boots.
       * - 0x55555555 and 0xAAAAAAAA: alternating bits, which are PDM silence. Some mics (such as the
       *   Infineon IM69D130) send these for several ms before their audio starts. The two words
       *   are the same pattern starting with a 1 or a 0, and a mic can send either. If they were
       *   output, there would be a click each time the mic's pattern is in the opposite phase to
       *   the 0x55555555 that is output during boot, as two equal bits meet where they join.
       *
       * Real audio can also contain one of these words by chance. This only matters while a channel is
       * booting, when it can delay the channel becoming ready by a block.
       */
      static inline bool IsMicData(uint32_t word) {
        // Adding 1 to a word of all 0s or all 1s gives 1 or 0, and any other word gives 2 or more
        return ((word + 1) >= 2) && (word != 0x55555555) && (word != 0xAAAAAAAA);
      }

      /**
       * @brief Check which channels have finished booting, and update the output block.
       *
       * Called for each block while any channel is still booting. Channels that are still
       * booting output PDM silence, and the others output their data from `block`.
       *
       * @param block Deinterleaved PDM block, newest words first.
       */
      void CheckBootStatus(uint32_t (*block)[CHANNELS_IN]);

    public:

      /**
       * @brief Number of words per channel to wait for the mics to boot.
       *
       * This is 100 ms at a PDM frequency of 3.072 MHz, and 400 ms at 768 kHz. After this, channels
       * that are still booting output the data they receive. Checking for boot takes extra time
       * on every block, so a channel with no working mic must not keep it running.
       */
      static constexpr unsigned BOOT_TIMEOUT_WORDS = 9600;

      /**
       * @brief Initialize the PDM RX service.
       *
       * Sets the input port and binds application-provided buffers from @ref pdm_rx_conf_t @p pdm_rx_config.
       *
       * Requirements:
       * - @p pdm_rx_config.pdm_in_double_buf must be sized
       *   2 * CHANNELS_IN * @p pdm_rx_config.pdm_out_words_per_channel words and remain valid
       *   for the lifetime of the service.
       * - @p pdm_rx_config.pdm_out_block must be sized
       *   CHANNELS_OUT * @p pdm_rx_config.pdm_out_words_per_channel words and remain valid
       *   for the lifetime of the service.
       *
       * @param p_pdm_mics     Port from which PDM samples are captured.
       * @param pdm_rx_config  PDM RX configuration
       */
      void Init(port_t p_pdm_mics, pdm_rx_conf_t &pdm_rx_config);

      /**
       * @brief Output PDM silence in place of the first `words` words received per channel.
       *
       * The number of words is rounded up to a whole number of blocks. The channels can
       * only become ready after this. Must be called after `Init()`, which sets it to 0.
       *
       * @param words   Number of 32-bit words per channel to ignore.
       */
      void IgnoreWords(unsigned words);

      /**
       * @brief Get a pointer to the word that has bit `k` set while output channel `k` is booting.
       *
       * The word is updated by `GetPdmBlock()`. A channel's bit is cleared in the last block of PDM
       * silence, and its mic data is output from the next block.
       */
      const uint32_t* BootPending() const { return &this->boot_pending; }

      /**
       * @brief Set the input-output mapping for all output channels.
       *
       * By default, input channel index `k` maps to output channel index `k`.
       *
       * This method overrides that behavior for all channels, re-mapping each
       * output channel such that output channel `k` is derived from input
       * channel `map[k]`.
       *
       * @note Changing the channel mapping while the mic array unit is running
       *       is not recommended.
       *
       * @param map Array containing new channel map.
       */
      void MapChannels(const unsigned map[CHANNELS_OUT]);

      /**
       * @brief Set the input-output mapping for a single output channel.
       *
       * By default, input channel index `k` maps to output channel index `k`.
       *
       * This method overrides that behavior for a single output channel,
       * configuring output channel `out_channel` to be derived from input
       * channel `in_channel`.
       *
       * @note Changing the channel mapping while the mic array unit is running
       *       is not recommended.
       *
       * @param out_channel   Output channel index to be re-mapped.
       * @param in_channel    New source channel index for `out_channel`.
       */
      void MapChannel(unsigned out_channel, unsigned in_channel);

      /**
       * @brief Install ISR for PDM reception on the current core.
       *
       * @note This does not unmask interrupts.
       */
      void InstallISR();

      /**
       * @brief Unmask interrupts on the current core.
       */
      void UnmaskISR();

      /**
       * @brief Get a block of PDM data.
       *
       * Because blocks of PDM samples are delivered by pointer, the caller must
       * either copy the samples or finish processing them before the next block
       * of samples is ready, or the data will be clobbered.
       *
       * @note This is a blocking call.
       *
       * @returns Pointer to block of PDM data.
       */
      uint32_t* GetPdmBlock();

      /**
       * @brief Set whether dropped PDM samples should cause an assertion.
       *
       * If `doAssert` is set to `true` (default), the PDM rx ISR will raise an
       * exception (`ET_CALL`) if it is ready to deliver a PDM block to the mic
       * array thread when the mic array thread is not ready to receive it. If
       * `false`, dropped blocks can be tracked through
       * `pdm_rx_isr_context.missed_blocks`.
       */
      void AssertOnDroppedBlock(bool doAssert);

      void Shutdown();
      /**
       * @brief Set the port from which to collect PDM samples.
       */
      void SetPort(port_t p_pdm_mics);

      /**
       * @brief Entry point for PDM processing thread.
       *
       * This function loops forever, performing a port read and if a new block has completed, signal a block send,
       * every iteration.
       */
      void ThreadEntry();

      uint32_t pdm_out_words_per_channel; // number of 32-sample subblocks per channel
    };
}

//////////////////////////////////////////////
// Template function implementations below. //
//////////////////////////////////////////////


//////////////////////////////////////////////
//          StandardPdmRxService            //
//////////////////////////////////////////////

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>::SetPort(port_t p_pdm_mics)
{
  this->p_pdm_mics = p_pdm_mics;
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>::ThreadEntry()
{
  while(1){
    this->blocks[0][--phase] =  port_in(this->p_pdm_mics);

    if(!phase){
      this->phase = this->num_phases;
      uint32_t* ready_block = this->blocks[0];
      this->blocks[0] = this->blocks[1];
      this->blocks[1] = ready_block;

      s_chan_out_word(this->c_pdm_blocks.end_a, reinterpret_cast<uint32_t>(ready_block));
      // Check for shutdown only after sending a block so we know there's atleast one pending block at the time of shutdown
      if(this->shutdown)
      {
        break;
      }
    }
  }
  this->shutdown_complete = true;
}


template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::Init(port_t p_pdm_mics, pdm_rx_conf_t &pdm_rx_config)
{
  this->pdm_out_block_ptr = pdm_rx_config.pdm_out_block;
  this->pdm_out_words_per_channel = pdm_rx_config.pdm_out_words_per_channel;
  this->num_phases = CHANNELS_IN * this->pdm_out_words_per_channel;
  this->phase = this->num_phases;


  this->blocks[0] = pdm_rx_config.pdm_in_double_buf;
  this->blocks[1] = pdm_rx_config.pdm_in_double_buf + this->num_phases;

  static_assert(CHANNELS_OUT <= 32, "boot_pending holds one bit per output channel");
  this->boot_pending = (CHANNELS_OUT == 32) ? 0xFFFFFFFF : ((1u << CHANNELS_OUT) - 1);
  this->boot_prev_good = 0;
  this->ignore_words = 0;
  this->boot_words_left = BOOT_TIMEOUT_WORDS;

  // Booting channels leave their part of the output block untouched, so it holds PDM silence until they are ready.
  // PDM silence is alternating bits: 0b01010101 = 0x55.
  for(unsigned k = 0; k < CHANNELS_OUT * this->pdm_out_words_per_channel; k++)
    this->pdm_out_block_ptr[k] = 0x55555555;

  for(int k = 0; k < CHANNELS_OUT; k++)
    this->channel_map[k] = k;

  this->c_pdm_blocks = s_chan_alloc();

  this->SetPort(p_pdm_mics);
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::IgnoreWords(unsigned words)
{
  this->ignore_words = words;
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::MapChannels(const unsigned map[CHANNELS_OUT])
{
  for(int k = 0; k < CHANNELS_OUT; k++)
    this->channel_map[k] = map[k];
}


template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::MapChannel(unsigned out_channel, unsigned in_channel)
{
  this->channel_map[out_channel] = in_channel;
}


template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::InstallISR()
{
  this->isr_used = true;
  pdm_rx_isr_context.p_pdm_mics = this->p_pdm_mics;
  pdm_rx_isr_context.c_pdm_data = this->c_pdm_blocks.end_a;
  pdm_rx_isr_context.pdm_buffer[0] = this->blocks[0];
  pdm_rx_isr_context.pdm_buffer[1] = this->blocks[1];
  pdm_rx_isr_context.phase_reset = this->num_phases - 1;
  pdm_rx_isr_context.phase = this->num_phases - 1;

  enable_pdm_rx_isr(this->p_pdm_mics);
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::AssertOnDroppedBlock(bool doAssert)
{
  pdm_rx_isr_context.missed_blocks = doAssert? -1 : 0;
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::UnmaskISR()
{
  interrupt_unmask_all();
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
uint32_t* mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::GetPdmBlock()
{
  if(this->isr_used) {
    // Has to be in a critical section to avoid race conditions with ISR.
    interrupt_mask_all();
    // Limiting credit to 1 prevents the ISR from attempting to enqueue an additional block
    // while two buffers are already occupied (which would happen if the ISR gets triggered between interrupt_unmask_all()
    // and s_chan_in_word()), thereby avoiding deadlock.
    pdm_rx_isr_context.credit = 1;
    interrupt_unmask_all();
  }

  uint32_t* full_block = (uint32_t*) s_chan_in_word(this->c_pdm_blocks.end_b);
  // Held in a local so that it isn't reloaded after every write to the output block.
  const unsigned n = this->pdm_out_words_per_channel;
  mic_array::deinterleave_pdm_samples<CHANNELS_IN>(full_block, n);

  uint32_t (*block)[CHANNELS_IN] = (uint32_t (*)[CHANNELS_IN]) full_block;
  if(this->boot_pending) {
    this->CheckBootStatus(block);
    return this->pdm_out_block_ptr;
  }
  uint32_t *out_ptr = this->pdm_out_block_ptr;
  for(int ch = 0; ch < CHANNELS_OUT; ch++) {
    unsigned d = this->channel_map[ch];
    for(unsigned sb = 0; sb < n; sb++) {
      out_ptr[sb] = block[n - 1 - sb][d];
    }
    out_ptr += n;
  }
  return this->pdm_out_block_ptr;
}

// Kept out of line so that GetPdmBlock() doesn't save registers for the boot path on every block.
template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
__attribute__((noinline))
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::CheckBootStatus(uint32_t (*block)[CHANNELS_IN])
{
  const unsigned n = this->pdm_out_words_per_channel;
  if(this->ignore_words) {
    this->ignore_words -= (this->ignore_words > n) ? n : this->ignore_words;
    return;
  }
  uint32_t pending = this->boot_pending; // shifted so that bit 0 is the current channel
  uint32_t *out_ptr = this->pdm_out_block_ptr;
  for(int ch = 0; ch < CHANNELS_OUT; ch++, pending >>= 1) {
    unsigned d = this->channel_map[ch];
    if(pending & 1) {
      if(IsMicData(block[0][d])) { // newest word
        const uint32_t mask = 1u << ch;
        // A booting mic can send a single good word, so the word before must be good as well.
        // It is in this block, or was the previous block if blocks hold one word.
        if((n > 1) ? IsMicData(block[1][d]) : ((this->boot_prev_good & mask) != 0)) {
          this->boot_pending &= ~mask; // ready: output data from the next block
        }
        this->boot_prev_good |= mask;
      } else if(n == 1) {
        this->boot_prev_good &= ~(1u << ch);
      }
      // This block may hold words from before the mic was ready, so it isn't output. The output
      // block already holds PDM silence for this channel, set by Init().
    } else {
      // This channel is ready: copy its data, oldest word first.
      for(unsigned sb = 0; sb < n; sb++) {
        out_ptr[sb] = block[n - 1 - sb][d];
      }
    }
    out_ptr += n;
  }

  if(this->boot_words_left > n) {
    this->boot_words_left -= n;
  } else {
    this->boot_pending = 0; // timed out: treat the remaining channels as ready
  }
}

template <unsigned CHANNELS_IN, unsigned CHANNELS_OUT>
void mic_array::StandardPdmRxService<CHANNELS_IN, CHANNELS_OUT>
    ::Shutdown() {
  if(this->isr_used) {
    interrupt_mask_all(); // With the way the credit scheme is,
                          //there isn't going to be a pending block unless credit is set in GetPdmBlock(), so mask interrupts and return
  }
  else
  {
    this->shutdown = true; // start the shutdown process of the PdmRx thread
    // The way PdmRx thread shutdown works, there will be atleast one pending block. Read it.
    uint32_t *pdm_samples = GetPdmBlock(); // It's important to Get the Pdm block first in case PdmRx thread is blocked on SendBlock()
                                           // Getting a block unblocks it.
                                           // Also, reading a block ensures there's space in the channel buffer for another block
                                           // so SendBlock() will return and see this->shutdown as set
    // The block we just read could be a buffered block due to streaming channel
    // so we need to explicitly wait for PdmRx thread to exit since
    // we can't be draining blocks while PdmRx is still running.
    while(!this->shutdown_complete) {
      continue;
    }
    // Now that we're sure that PdmRx thread has exited, drain any pending blocks
    chanend_t c_pdm_blocks_end_b = this->c_pdm_blocks.end_b;
    SELECT_RES(
      CASE_THEN(c_pdm_blocks_end_b, rx_pending_block),
      DEFAULT_THEN(empty)
    )
    {
      rx_pending_block:
        pdm_samples = GetPdmBlock();
        SELECT_CONTINUE_NO_RESET;

      empty:
        break;
    }
    (void)pdm_samples; // Avoid unused variable warning. 
  }
  // Now that shutdown is complete, free the pdmrx channel
  s_chan_free(this->c_pdm_blocks);
}
