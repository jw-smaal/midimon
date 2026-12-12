MIDI 1.0 Monitor for NXP FRDM-MCXE31B
=====================================

A Zephyr RTOS MIDI 1.0 serial monitor for the NXP FRDM-MCXE31B board and the
LCD-PAR-S035 touchscreen display shield.

.. image:: docs/images/display_closeup.jpg
   :alt: Close-up of the LCD-PAR-S035 display running the MIDI 1.0 monitor

.. image:: docs/images/hardware_setup.jpg
   :alt: FRDM-MCXE31B connected to the custom 3.3 V opto-isolated DIN-5 MIDI PCB and LCD-PAR-S035 display

Features
--------

* **Real-Time Clock & BPM**: Measures incoming MIDI clock tempo in BPM. The
  header turns green when a clock signal is present and red when the clock
  stops.
* **Scrolling Message Log**: Displays the last 64 decoded MIDI 1.0 messages
  (excluding timing clock ticks), colour-coded by message type, with touch
  scrolling.
* **Touch Controls**: ``PAUSE`` / ``RESUME`` freezes the log while keeping
  clock measurement running; ``CLEAR`` wipes the log and footer.
* **Raw Hex & Value Bar**: The footer shows the last received message in
  hexadecimal alongside a 0–127 bar for the third data byte of 3-byte messages
  (velocity, CC value, etc.).

Dependencies
------------

This application requires the
`zephyr-midi <https://github.com/jw-smaal/zephyr-midi>`_ module for the
MIDI UART, UMP dispatcher, clock measurement, and harmonic libraries. Install
it in your Zephyr workspace (for example under ``modules/lib/zephyr-midi``) or
point ``ZEPHYR_EXTRA_MODULES`` to it.

Hardware Connections
--------------------

* **Display**: NXP ``LCD-PAR-S035`` connected to the 8080 parallel LCD header.
* **MIDI In / Out**: 3.3 V opto-isolated DIN-5 MIDI interface wired to
  ``LPUART2`` on the Arduino header at 31250 baud (8N1):

  * RX: ``D0`` (``PTA8``)
  * TX: ``D1`` (``PTA9``)

* **Console**: ``LPUART5`` via MCU-Link USB at 115200 baud.

Build and Flash
---------------

Build using the helper script or ``west`` directly:

.. code-block:: console

   ./compile_mcxe31b.sh

.. code-block:: console

   west build -b frdm_mcxe31b --shield lcd_par_s035_8080

Flash the board:

.. code-block:: console

   west flash
