/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_midi.h
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief MIDI 1.0 serial receiver, message formatter, and RT clock BPM monitor.
 */

#ifndef MIDIMON_MIDI_H_
#define MIDIMON_MIDI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/drivers/midi/midi1_clock_meas_cntr.h>
#include <zephyr/kernel.h>

#include "midimon_fifo.h"

/** @brief Stack size in bytes for the dedicated MIDI 1.0 RX parser thread. */
#define MIDIMON_MIDI_THREAD_STACK_SIZE	2048U

/** @brief Preemptive priority of the MIDI 1.0 RX parser thread (higher than main/LVGL). */
#define MIDIMON_MIDI_THREAD_PRIORITY	K_PRIO_PREEMPT(0)

/** @brief Timeout in milliseconds without 0xF8 pulses before RT clock is marked absent. */
#define MIDIMON_RT_CLOCK_TIMEOUT_MS	500U

/** @brief Maximum number of SysEx payload bytes rendered in a single summary line. */
#define MIDIMON_SYSEX_PREVIEW_BYTES	6U

/** @brief Maximum length in bytes of the formatted RAW hex string, including NUL. */
#define MIDIMON_RAW_HEX_MAX_LEN		36U

/**
 * @brief Snapshot of the incoming MIDI Real-Time Clock (0xF8) status and BPM.
 */
struct midimon_clock_status {
	/** @brief True if a 0xF8 clock pulse arrived within MIDIMON_RT_CLOCK_TIMEOUT_MS. */
	bool present;
	/** @brief True if the measured BPM average has stabilised and is valid. */
	bool bpm_valid;
	/** @brief Scaled BPM value (BPM * 100, e.g. 12000 for 120.00 BPM). */
	uint16_t sbpm;
};

/**
 * @brief Snapshot of the most recent non-clock RAW MIDI message and 3rd-byte value.
 */
struct midimon_last_raw {
	/** @brief True once a non-clock MIDI message has been received since boot or clear. */
	bool valid;
	/** @brief Message category determining the display colour. */
	enum midimon_msg_type type;
	/** @brief True only when the message is a 3-byte MIDI message with a 3rd byte. */
	bool has_third_byte;
	/** @brief Value of the 3rd MIDI byte (0..127) when @ref has_third_byte is true. */
	uint8_t third_byte;
	/** @brief Space-separated uppercase hexadecimal bytes of the last raw message. */
	char raw_hex[MIDIMON_RAW_HEX_MAX_LEN];
	/** @brief Monotonic revision counter incremented on every raw update or clear. */
	uint32_t revision;
};

/**
 * @brief Encapsulated context for the MIDI monitor receiver and clock monitor.
 */
struct midimon_midi_ctx {
	/** @brief Bound midi1_serial Zephyr device. */
	const struct device *serial_dev;
	/** @brief Bound midi1_clock_meas_cntr Zephyr device. */
	const struct device *clock_meas_dev;
	/** @brief Driver API table for @ref clock_meas_dev. */
	const struct midi1_clock_meas_cntr_api *clock_meas_api;
	/** @brief Destination 64-message FIFO receiving decoded non-clock messages. */
	struct midimon_fifo *fifo;
	/** @brief Mutex protecting RT clock presence and BPM fields. */
	struct k_mutex clock_lock;
	/** @brief Uptime in milliseconds when the most recent 0xF8 pulse arrived. */
	int64_t last_rt_clock_ms;
	/** @brief True once at least one 0xF8 pulse has been received since boot. */
	bool rt_clock_seen;
	/** @brief Number of consecutive 0xF8 pulses since the last clock timeout. */
	uint32_t pulses_since_resume;
	/** @brief Latest valid flag reported by midi1_clock_meas_cntr. */
	bool bpm_valid;
	/** @brief Latest scaled BPM value (BPM * 100) clamped to uint16_t range. */
	uint16_t sbpm;
	/** @brief Mutex protecting @ref last_raw. */
	struct k_mutex raw_lock;
	/** @brief Most recent non-clock RAW MIDI message and 3rd-byte value. */
	struct midimon_last_raw last_raw;
	/** @brief True while accumulating payload bytes of an active SysEx message. */
	bool sysex_active;
	/** @brief Leading payload bytes captured for SysEx line preview. */
	uint8_t sysex_preview[MIDIMON_SYSEX_PREVIEW_BYTES];
	/** @brief Number of bytes stored in @ref sysex_preview. */
	size_t sysex_preview_len;
	/** @brief Total number of payload bytes received in the current SysEx message. */
	size_t sysex_total_bytes;
	/** @brief Dedicated Zephyr thread running midi1_serial_receiveparser(). */
	struct k_thread rx_thread;
};

/**
 * @brief Initialise the MIDI monitor service and register midi1_serial callbacks.
 *
 * @param ctx Pointer to the MIDI monitor context to initialise.
 * @param serial_dev Ready midi1_serial device instance.
 * @param clock_meas_dev Ready midi1_clock_meas_cntr device instance.
 * @param fifo Pointer to the initialised 64-message FIFO.
 * @return 0 on success, -EINVAL on NULL arguments, -ENODEV if a device is not
 *         ready, -ENOTSUP if the measurement API is missing, or a negative
 *         errno from callback registration.
 */
int midimon_midi_init(struct midimon_midi_ctx *ctx,
		      const struct device *serial_dev,
		      const struct device *clock_meas_dev,
		      struct midimon_fifo *fifo);

/**
 * @brief Start the background MIDI RX parser thread.
 *
 * @param ctx Pointer to the initialised MIDI monitor context.
 * @param stack Pointer to the thread stack memory allocated by the caller.
 * @param stack_size Size of @p stack in bytes.
 * @return 0 on success, or -EINVAL if @p ctx or @p stack is NULL.
 */
int midimon_midi_start(struct midimon_midi_ctx *ctx,
		       k_thread_stack_t *stack,
		       size_t stack_size);

/**
 * @brief Read the current MIDI Real-Time Clock presence and BPM status.
 *
 * Applies MIDIMON_RT_CLOCK_TIMEOUT_MS to detect when an external clock source
 * stops transmitting 0xF8 pulses.
 *
 * @param ctx Pointer to the initialised MIDI monitor context.
 * @param status Destination structure receiving the current clock status.
 */
void midimon_midi_get_clock_status(struct midimon_midi_ctx *ctx,
				   struct midimon_clock_status *status);

/**
 * @brief Read the most recent non-clock RAW MIDI message snapshot.
 *
 * @param ctx Pointer to the initialised MIDI monitor context.
 * @param out_raw Destination structure receiving the latest raw message snapshot.
 */
void midimon_midi_get_last_raw(struct midimon_midi_ctx *ctx,
			       struct midimon_last_raw *out_raw);

/**
 * @brief Clear the stored last RAW MIDI message state (e.g. on UI Clear).
 *
 * @param ctx Pointer to the initialised MIDI monitor context.
 */
void midimon_midi_clear_last_raw(struct midimon_midi_ctx *ctx);

#endif /* MIDIMON_MIDI_H_ */
