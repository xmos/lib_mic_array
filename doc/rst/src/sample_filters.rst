.. _sample_filters:

**************
Sample filters
**************

Following the decimation pipeline is an optional post-processing stage called
the sample filter. This stage operates on each sample emitted by the final
decimation stage, one at a time, before the samples are handed off for framing
or transfer to the rest of the application's audio pipeline.

.. note::

  This is represented by the ``SampleFilter`` sub-component of the
  :cpp:class:`MicArray <mic_array::MicArray>` class template.

An application may implement its own sample filter in the form of a C++ class
which implements the ``Filter()`` function as required by ``MicArray``. See the
implementation of :cpp:class:`DcoeSampleFilter <mic_array::DcoeSampleFilter>`
for a simple example.

.. _dcoe:

DC Offset elimination
=====================

The current version of this library provides a simple IIR filter called DC
Offset Elimination (DCOE) that can be used as the sample filter.  This is a
high-pass filter meant to ensure that each audio channel will tend towards a
mean sample value of zero.

Enabling/Disabling DCOE
-----------------------

Whether the DCOE filter is enabled by default and how to enable or disable it
depends on which approach your project uses to include the mic array component
in the application.

Default model
^^^^^^^^^^^^^

DCOE is **enabled** by default in ``mic_array_conf_default.h``. To disable, override :c:macro:`MIC_ARRAY_CONFIG_USE_DC_ELIMINATION`
through ``mic_array_conf.h`` file in the application or in the application's CMakeLists.txt.


Advanced usage model
^^^^^^^^^^^^^^^^^^^^

If the project does not use the default models to include the
mic array unit in the application, then precisely how the DCOE filter is
included may depend on the specifics of the application. In general, however,
the DCOE filter will be enabled by using
:cpp:class:`DcoeSampleFilter <mic_array::DcoeSampleFilter>` as the
``TSampleFilter`` template parameter for the
:cpp:class:`MicArray <mic_array::MicArray>` class template.

For example, sub-classing ``mic_array::MicArray`` as follows will enable DCOE
for any ``MicArray`` implementation deriving from that sub-class.

.. code-block:: c++

  #include "mic_array/cpp/MicArray.hpp"
  using namespace mic_array;
  ...
  template <unsigned MIC_COUNT, class TDecimator,
            class TPdmRx, class TOutputHandler>
  class DcoeEnabledMicArray : public MicArray<MIC_COUNT, TDecimator, TPdmRx,
                                      DcoeSampleFilter, TOutputHandler>
  {
    ...
  };


DCOE filter equation
--------------------

As mentioned above, the DCOE filter is a simple IIR filter given by the
following equation, where ``x[t]`` and ``x[t-1]`` are the current and previous
input sample values respectively, and ``y[t]`` and ``y[t-1]`` are the current
and previous output sample values respectively.

::

    R = 252.0 / 256.0
    y[t] = R * y[t-1] + x[t] - x[t-1]


DCOE filter start-up
--------------------

The DC offset of a microphone would make a step in the output when its audio starts. To avoid this,
``Init()`` takes the number of samples to mute on each channel once its microphone has booted. The
output of a channel is zero until then, and the filter starts from the last muted sample.

The default model sets this to the length of the decimation filters. When using the advanced usage
model, call ``SampleFilter.Init(Decimator.HistorySamples() + 1, PdmRx.Booting())`` after
initialising the decimator. ``Init()`` without arguments mutes no samples.

With a 1-stage filter the DCOE filter isn't used, and the decimator mutes its own output in the same
way. When using the advanced usage model, set ``mic_array_decimator_conf_t.booting`` to
``PdmRx.Booting()`` before initialising the decimator.

When restarting at a different PDM frequency, the default model also ignores the first PDM data, as
the microphones keep sending data for a short time before they reboot. When using the advanced usage
model, call ``PdmRx.IgnoreWords()`` after ``PdmRx.Init()`` and before starting the PDM clock, if the
frequency has changed by more than 1/16. The number of 32-bit words for 1 ms is the new PDM frequency
divided by 32000, which is 96 at 3.072 MHz.


DCOE filter frequency response
------------------------------

The plot below indicates the frequency response of DCOE filter :ref:`freq_response_dcoe`.

.. _freq_response_dcoe:

.. figure:: plots/dcoe_freq_response.png
   :align: center
   :scale: 100 %

   DCOE filter frequency response
