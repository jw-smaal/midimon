MIDI 1.0 Monitor for NXP FRDM-MCXE31B
=====================================

Overview
--------

This Zephyr RTOS application implements a MIDI 1.0 serial monitor for the NXP
FRDM-MCXE31B board paired with the LCD-PAR-S035 parallel display shield
(480x320 ST7796S TFT with GT911 capacitive touch controller).

It depends on the `zephyr-midi1 <https://github.com/jw-smaal/zephyr-midi1>`_
Zephyr module for the required MIDI 1.0 serial driver (``midi1_serial``),
hardware clock measurement driver (``midi1_clock_meas_cntr``), and note naming
helpers (``zephyr/midi1/note.h``) to receive and decode MIDI 1.0 messages on
``LPUART2`` at 31250 baud and measure incoming Real-Time Clock (``0xF8``) tempo
in BPM using ``PIT0`` channel 1.

Photographs
-----------

Display Close-Up
~~~~~~~~~~~~~~~~

.. image:: docs/images/display_closeup.jpg
   :alt: Close-up of the LCD-PAR-S035 display running the MIDI 1.0 monitor

Hardware Setup
~~~~~~~~~~~~~~

.. image:: docs/images/hardware_setup.jpg
   :alt: FRDM-MCXE31B connected to the custom 3.3 V opto-isolated DIN-5 MIDI PCB and LCD-PAR-S035 display

Dependencies
------------

* **MIDI 1.0 and Clock Drivers**: The ``zephyr-midi1`` Zephyr module must be
  installed in the Zephyr workspace (e.g. under ``modules/lib/midi1`` or
  configured via ``west.yml`` / ``ZEPHYR_EXTRA_MODULES``):
  https://github.com/jw-smaal/zephyr-midi1

Display Behaviour
-----------------

* **Theme**: Black background (``#000000``) with green UI chrome and
  colour-coded MIDI message rows.
* **Header bar (RT Clock status)**:
  * Displays ``RT CLOCK RX`` and the calculated BPM in **GREEN** when MIDI
    Real-Time Clock pulses (``0xF8``) are present (``SYNCING...`` during the
    48-pulse block-average warm-up).
  * Uses ``CONFIG_MIDI1_CLOCK_MEAS_BLOCKAVG_SIZE=48`` (2 quarter-note beats at
    24 PPQN) and updates steady-state numeric BPM text every 500 ms while
    rendering presence and sync state transitions immediately.
  * Displays ``RT CLOCK RX  NO CLOCK`` in **RED** when no ``0xF8`` pulse has
    been received within 500 ms.
  * Includes touch buttons for **PAUSE / RESUME** (freezes the message
    viewport for inspection while keeping RT clock monitoring active) and
    **CLEAR** (empties the 64-message FIFO, viewport, and bottom footer).
* **Message viewport**:
  * Displays all received MIDI 1.0 messages except ``RT_TIMING_CLOCK``
    (``0xF8``), including Channel Voice, Channel Mode, System Common,
    System Exclusive summaries, and System Real-Time messages (including
    Active Sensing ``0xFE``).
  * Message colour scheme:
    * Note On: Green (``#00FF00``)
    * Note Off: Grey (``#9E9E9E``)
    * Control Change: Orange (``#FF9800``)
    * Channel Mode: Deep Orange (``#FF6D00``)
    * Program Change: Cyan (``#00E5FF``)
    * Pitch Wheel: Yellow (``#FFEB3B``)
    * Channel / Poly Aftertouch: Magenta (``#E040FB``)
    * System Common: Light Blue (``#64B5F6``)
    * System Exclusive: White (``#FFFFFF``)
    * System Real-Time (Start/Continue/Stop/Reset): Coral Red (``#FF5252``)
    * Active Sensing: Slate Grey (``#607D8B``)
  * Uses a fixed 64-message circular FIFO (no dynamic memory allocation). When
    full, the oldest entry is overwritten so retained history never exceeds 64
    messages.
  * Scrolls vertically by touch and auto-scrolls to the newest entry at the
    bottom when not paused.
* **Footer bar (last RAW MIDI message & 3rd-byte level bar)**:
  * Displays the most recent non-clock RAW MIDI message in hexadecimal
    (``RAW: xx xx xx``), coloured by message type.
  * Displays a ``0..127`` progress bar and numeric value readout driven solely
    by the 3rd byte of 3-byte MIDI messages (Note On/Off velocity, CC/Channel
    Mode value, Poly Aftertouch pressure, Pitch Wheel MSB, Song Position MSB);
    for 1-byte, 2-byte, and SysEx messages, the bar resets to ``0`` and shows
    ``---``.

Hardware Connections
--------------------

* **Display Shield**: NXP ``LCD-PAR-S035`` attached to the FRDM-MCXE31B 8080
  parallel LCD header.
* **MIDI 1.0 DIN-5 Interface** (via custom 3.3 V opto-isolated MIDI PCB):
  * ``LPUART2_RX``: ``PTA8`` (Arduino header ``D0``)
  * ``LPUART2_TX``: ``PTA9`` (Arduino header ``D1``)
  * Baud rate: ``31250`` bps (8N1)
* **Console UART**: ``LPUART5`` via the on-board MCU-Link USB port at
  ``115200`` bps.

Building
--------

From this directory:

.. code-block:: console

   ./compile_mcxe31b.sh

Or invoke ``west`` directly:

.. code-block:: console

   west build -b frdm_mcxe31b --shield lcd_par_s035_8080

Flashing
--------

Flash the compiled image manually using ``west``:

.. code-block:: console

   west flash

Source Layout
-------------

* ``src/main.c`` -- Application initialisation and main LVGL update loop.
* ``src/midimon_fifo.h``, ``src/midimon_fifo.c`` -- Mutex-protected 64-entry
  circular FIFO.
* ``src/midimon_midi.h``, ``src/midimon_midi.c`` -- ``midi1_serial`` RX parser
  thread, message decoder, and ``midi1_clock_meas_cntr`` BPM / timeout monitor.
* ``src/midimon_ui.h``, ``src/midimon_ui.c`` -- LVGL screen layout, RT clock
  status bar, touch controls, and scrollable message viewport.
* ``boards/frdm_mcxe31b.overlay`` -- Devicetree bindings for ``LPUART2``,
  ``PIT0`` channel 1, ``midi1_serial``, and ``midi1_clock_meas_cntr``.
