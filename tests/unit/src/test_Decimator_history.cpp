// Copyright 2026 XMOS LIMITED.
// This Software is subject to the terms of the XMOS Public Licence: Version 1.

#include <stdint.h>
#include <string.h>

#include "unity_fixture.h"

#include "mic_array.h"
#include "mic_array/etc/filters_default.h"

extern "C" {

TEST_GROUP_RUNNER(Decimator_history) {
  RUN_TEST_CASE(Decimator_history, stages1);
  RUN_TEST_CASE(Decimator_history, stages2);
  RUN_TEST_CASE(Decimator_history, stages3);
}

TEST_GROUP(Decimator_history);
TEST_SETUP(Decimator_history) {}
TEST_TEAR_DOWN(Decimator_history) {}

}

// HistorySamples() can be a few words longer than needed. This length makes both round up to the same sample.
#define TAPS 21
#define OUTPUTS 30

// Run the decimator from its initial state with full-scale DC on its input. The output must reach its final value
// exactly when HistorySamples() says that the initial state has been flushed out. With DC elimination muting
// that many samples, there must be no step in the output.
static
void test_history(unsigned stages, unsigned dec2, unsigned dec3)
{
  static int32_t state1[8], state2[TAPS], state3[TAPS];
  static int32_t coef[TAPS];
  for(int k = 0; k < TAPS; k++) coef[k] = 0x02000000; // all equal, so that every sample held changes the output

  mic_array_filter_conf_t filter_conf[3];
  mic_array_decimator_conf_t conf;
  memset(filter_conf, 0, sizeof(filter_conf));
  memset(&conf, 0, sizeof(conf));
  conf.filter_conf = filter_conf;
  conf.num_filter_stages = stages;
  filter_conf[0].coef = (int32_t*) stage1_coef;
  filter_conf[0].num_taps = 256;
  filter_conf[0].decimation_factor = 32;
  filter_conf[0].state = state1;
  filter_conf[0].state_words_per_channel = 8;
  filter_conf[1].coef = coef;
  filter_conf[1].num_taps = TAPS;
  filter_conf[1].decimation_factor = dec2;
  filter_conf[1].state = state2;
  filter_conf[1].state_words_per_channel = TAPS;
  filter_conf[2] = filter_conf[1];
  filter_conf[2].decimation_factor = dec3;
  filter_conf[2].state = state3;

  const unsigned block_words = dec2 * dec3;
  mic_array::Decimator<1> decimator;
  decimator.Init(conf, block_words);

  uint32_t pdm[OUTPUTS];
  int32_t out[OUTPUTS];
  memset(pdm, 0, sizeof(pdm));
  for(int r = 0; r < OUTPUTS; r++){
    if(stages == 2) decimator.ProcessBlockTwoStage(&out[r], pdm);
    else decimator.ProcessBlockThreeStage(&out[r], pdm);
  }

  const unsigned history = decimator.HistorySamples();
  const int32_t final_value = out[OUTPUTS - 1];
  TEST_ASSERT_NOT_EQUAL(0, final_value);
  TEST_ASSERT_NOT_EQUAL(final_value, out[history - 2]);
  for(int r = history - 1; r < OUTPUTS; r++) TEST_ASSERT_EQUAL_INT32(final_value, out[r]);

  mic_array::DcoeSampleFilter<1> dcoe;
  dcoe.Init(history);
  for(int r = 0; r < OUTPUTS; r++){
    dcoe.Filter(&out[r]);
    TEST_ASSERT_EQUAL_INT32(0, out[r]);
  }
}

// A 1-stage decimator mutes its own output for its history and one more block
static
void test_history_1_stage()
{
  const unsigned block_words = 2;
  static int32_t state1[8];
  mic_array_filter_conf_t filter_conf;
  mic_array_decimator_conf_t conf;
  memset(&filter_conf, 0, sizeof(filter_conf));
  memset(&conf, 0, sizeof(conf));
  conf.filter_conf = &filter_conf;
  conf.num_filter_stages = 1;
  filter_conf.coef = (int32_t*) stage1_coef;
  filter_conf.num_taps = 256;
  filter_conf.decimation_factor = 32;
  filter_conf.state = state1;
  filter_conf.state_words_per_channel = 8;

  mic_array::Decimator<1> decimator;
  decimator.Init(conf, block_words);
  TEST_ASSERT_EQUAL_UINT32(8, decimator.HistorySamples());

  uint32_t pdm[2] = {0, 0};
  int32_t out[OUTPUTS];
  for(int r = 0; r < OUTPUTS; r += block_words) decimator.ProcessBlockSingleStage(&out[r], pdm);

  TEST_ASSERT_NOT_EQUAL(0, out[OUTPUTS - 1]);
  for(int r = 0; r < OUTPUTS; r++)
    TEST_ASSERT_EQUAL_INT32((r < 8 + (int)block_words) ? 0 : out[OUTPUTS - 1], out[r]);
}

extern "C" {

TEST(Decimator_history, stages1) { test_history_1_stage(); }
TEST(Decimator_history, stages2) { test_history(2, 6, 1); }
TEST(Decimator_history, stages3) { test_history(3, 2, 3); }

}
