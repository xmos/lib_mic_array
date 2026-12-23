// Copyright 2021-2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#include "mic_array.h"
#include "mic_array_task_internal.hpp"

#include <platform.h>
#include <xs1.h>
#include <xscope.h>
#include <xcore/clock.h>
#include <xcore/port.h>

#include <stdio.h>
#include <stdint.h>
#include <string.h>


void mic_array_resources_configure(
    pdm_rx_resources_t* pdm_res,
    int divide)
{
  const unsigned is_ddr = pdm_res->clock_b != 0;

  port_reset(pdm_res->p_mclk);
  port_reset(pdm_res->p_pdm_clk);
  port_reset(pdm_res->p_pdm_mics);

  clock_enable(pdm_res->clock_a);
  port_enable(pdm_res->p_mclk);
  clock_set_source_port(pdm_res->clock_a, pdm_res->p_mclk);
  clock_set_divide(pdm_res->clock_a, divide/2);

  if(is_ddr){
    clock_enable(pdm_res->clock_b);
    clock_set_source_port(pdm_res->clock_b, pdm_res->p_mclk);
    clock_set_divide(pdm_res->clock_b, divide/4);
  }

  port_enable(pdm_res->p_pdm_clk);
  port_set_clock(pdm_res->p_pdm_clk, pdm_res->clock_a);
  port_set_out_clock(pdm_res->p_pdm_clk);

  port_start_buffered(pdm_res->p_pdm_mics, 32);
  port_set_clock(pdm_res->p_pdm_mics, is_ddr? pdm_res->clock_b
                                            : pdm_res->clock_a);
  port_clear_buffer(pdm_res->p_pdm_mics);
}

static inline
void mic_array_inpw8(const port_t p_pdm_mics)
{
  uint32_t tmp;
  #if defined(__XS3A__)
  asm volatile("inpw %0, res[%1], 8" : "=r"(tmp)
                    : "r" (p_pdm_mics));
  #elif defined(__VX4B__) || defined(__riscv_xxcore)
  asm volatile("xm.inpw %0, %1, 8": "=r"(tmp): "r"(p_pdm_mics));
  #else
  #warning "mic_array_inpw8 not supported yet on this architecture."
  (void) tmp;
  #endif 
}

static unsigned last_pdm_freq = 0; // PDM frequency last started, 0 before the first start

unsigned pdm_freq_changed(const pdm_rx_resources_t* pdm_res)
{
  const unsigned diff = (pdm_res->pdm_freq > last_pdm_freq) ? (pdm_res->pdm_freq - last_pdm_freq)
                                                            : (last_pdm_freq - pdm_res->pdm_freq);
  return MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US && (last_pdm_freq != 0)
      && (diff > last_pdm_freq / MIC_ARRAY_CONFIG_PDM_FREQ_CHANGE_DIV);
}

// Hold the PDM clock pin low for MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US. The time is counted in PDM clock
// cycles by the pin's port timer, so it doesn't depend on the reference clock.
static void hold_pdm_clock(
    const pdm_rx_resources_t* pdm_res)
{
  const unsigned cycles = ((pdm_res->pdm_freq / 1000 + 1) * MIC_ARRAY_CONFIG_PDM_CLK_RESTART_US) / 1000 + 1;

  // Drive data on the pin instead of the clock, so that the clock block can run while the pin is low
  clock_stop(pdm_res->clock_a);
  port_set_inout_data(pdm_res->p_pdm_clk);
  clock_start(pdm_res->clock_a);

  port_out(pdm_res->p_pdm_clk, 0);
  port_sync(pdm_res->p_pdm_clk);
  const port_timestamp_t start = port_get_trigger_time(pdm_res->p_pdm_clk);
  port_out_at_time(pdm_res->p_pdm_clk, (start + cycles) & PORT_TIMESTAMP_MAX, 0);
  port_sync(pdm_res->p_pdm_clk); // pauses until the time is reached

  clock_stop(pdm_res->clock_a);
  port_set_out_clock(pdm_res->p_pdm_clk);
  port_clear_buffer(pdm_res->p_pdm_mics);
}

void mic_array_pdm_clock_start(
    pdm_rx_resources_t* pdm_res)
{
  if(pdm_freq_changed(pdm_res)) {
    // Mics keep sending data for a short time after the clock changes, before they reboot.
    // Holding the clock stopped makes them reboot before any data is captured.
    hold_pdm_clock(pdm_res);
  }
  last_pdm_freq = pdm_res->pdm_freq;

  if( pdm_res->clock_b != 0 ) {

    port_clear_buffer(pdm_res->p_pdm_mics);

    /* start the faster capture clock */
    clock_start(pdm_res->clock_b);

    /* wait for a rising edge on the capture clock */
    // (this ensures the rising edges of the two
    //  clocks are not in phase)
    mic_array_inpw8(pdm_res->p_pdm_mics);

    /* start the slower output clock */
    clock_start(pdm_res->clock_a);
  } else {
    // You'd think that we could move the `clock_start(pdm_res->clock_a)` to be
    //  after the if..else block instead of duplicating it. But no, if I try
    //  that, the compiler screws something up and the output audio is all
    //  messed up.
    clock_start(pdm_res->clock_a);
  }
}
