/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_midi.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief MIDI 1.0 serial receiver, message formatter, and RT clock BPM monitor.
 */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/midi/midi1.h>
#include <zephyr/drivers/midi/midi1_clock_meas_cntr.h>
#include <zephyr/drivers/midi/midi1_serial.h>
#include <zephyr/midi1/note.h>

#include "midimon_midi.h"

LOG_MODULE_REGISTER(midimon_midi, CONFIG_LOG_DEFAULT_LEVEL);

/** @brief Buffer length for thread-safe note name with octave (e.g. "C#4"). */
#define MIDIMON_NOTE_NAME_BUF_LEN	8U

/** @brief Mask extracting the 4-bit MIDI channel number (0..15). */
#define MIDIMON_CHANNEL_MASK		0x0FU

/** @brief Offset converting zero-based MIDI channel (0..15) to 1-based display (1..16). */
#define MIDIMON_CHANNEL_DISPLAY_OFFSET	1U

/** @brief Bit shift for the 7-bit MSB in 14-bit MIDI values such as pitch wheel. */
#define MIDIMON_SEVEN_BIT_SHIFT		7U

/** @brief Byte length of a 3-byte MIDI 1.0 message (status + 2 data bytes). */
#define MIDIMON_THREE_BYTE_MSG_LEN	3U

/** @brief Index of the 3rd byte (second data byte, 0..127) in a 3-byte MIDI message. */
#define MIDIMON_THIRD_BYTE_IDX		2U

/** @brief Number of pulses required after clock resume to flush block-average history. */
#define MIDIMON_RT_CLOCK_WARMUP_PULSES	((uint32_t)CONFIG_MIDI1_CLOCK_MEAS_BLOCKAVG_SIZE + 1U)

/**
 * @brief Trampoline context pointer required because midi1_serial_callbacks does
 *        not carry a user_data argument.
 */
static struct midimon_midi_ctx *midi_cb_ctx;

static const char *channel_mode_name(uint8_t controller)
{
	switch (controller) {
	case C_MODE_ALL_SOUNDS_OFF:
		return "ALL SND OFF";
	case C_MODE_RESET_ALL_CONTROLLERS:
		return "RST CTRL";
	case C_MODE_LOCAL_CONTROl:
		return "LOCAL CTRL";
	case C_MODE_ALL_NOTES_OFF:
		return "ALL NOTE OFF";
	case C_MODE_OMNI_OFF:
		return "OMNI OFF";
	case C_MODE_OMNI_ON:
		return "OMNI ON";
	case C_MODE_MONO_ON:
		return "MONO ON";
	case C_MODE_POLY_ON:
		return "POLY ON";
	default:
		return NULL;
	}
}

static void record_raw_bytes(enum midimon_msg_type type,
			     const uint8_t *bytes,
			     size_t len)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;
	char hex_buf[MIDIMON_RAW_HEX_MAX_LEN];
	size_t offset = 0U;
	size_t i;
	int written;

	if ((ctx == NULL) || (bytes == NULL) || (len == 0U)) {
		return;
	}

	hex_buf[0] = '\0';
	for (i = 0U; (i < len) && (offset < sizeof(hex_buf)); i++) {
		if (i > 0U) {
			written = snprintf(&hex_buf[offset], sizeof(hex_buf) - offset,
					   " %02X", (unsigned int)bytes[i]);
		} else {
			written = snprintf(&hex_buf[offset], sizeof(hex_buf) - offset,
					   "%02X", (unsigned int)bytes[i]);
		}
		if (written < 0) {
			break;
		}
		offset += (size_t)written;
	}

	k_mutex_lock(&ctx->raw_lock, K_FOREVER);
	ctx->last_raw.valid = true;
	ctx->last_raw.type = type;
	if (len == MIDIMON_THREE_BYTE_MSG_LEN) {
		ctx->last_raw.has_third_byte = true;
		ctx->last_raw.third_byte = (uint8_t)(bytes[MIDIMON_THIRD_BYTE_IDX] & MIDI_DATA);
	} else {
		ctx->last_raw.has_third_byte = false;
		ctx->last_raw.third_byte = 0U;
	}
	(void)snprintf(ctx->last_raw.raw_hex, sizeof(ctx->last_raw.raw_hex), "%s", hex_buf);
	ctx->last_raw.revision++;
	k_mutex_unlock(&ctx->raw_lock);
}

static void record_raw_sysex(struct midimon_midi_ctx *ctx)
{
	char hex_buf[MIDIMON_RAW_HEX_MAX_LEN];
	size_t offset = 0U;
	size_t i;
	int written;

	if (ctx == NULL) {
		return;
	}

	written = snprintf(hex_buf, sizeof(hex_buf), "%02X",
			   (unsigned int)SYSTEM_EXCLUSIVE_START);
	if (written > 0) {
		offset = (size_t)written;
	}

	for (i = 0U; (i < ctx->sysex_preview_len) && (offset < sizeof(hex_buf)); i++) {
		written = snprintf(&hex_buf[offset], sizeof(hex_buf) - offset, " %02X",
				   (unsigned int)ctx->sysex_preview[i]);
		if (written < 0) {
			break;
		}
		offset += (size_t)written;
	}

	if ((ctx->sysex_total_bytes > ctx->sysex_preview_len) && (offset < sizeof(hex_buf))) {
		written = snprintf(&hex_buf[offset], sizeof(hex_buf) - offset, " ..");
		if (written > 0) {
			offset += (size_t)written;
		}
	}

	if (offset < sizeof(hex_buf)) {
		(void)snprintf(&hex_buf[offset], sizeof(hex_buf) - offset, " %02X",
			       (unsigned int)SYSTEM_EXCLUSIVE_END);
	}

	k_mutex_lock(&ctx->raw_lock, K_FOREVER);
	ctx->last_raw.valid = true;
	ctx->last_raw.type = MIDIMON_MSG_SYSEX;
	ctx->last_raw.has_third_byte = false;
	ctx->last_raw.third_byte = 0U;
	(void)snprintf(ctx->last_raw.raw_hex, sizeof(ctx->last_raw.raw_hex), "%s", hex_buf);
	ctx->last_raw.revision++;
	k_mutex_unlock(&ctx->raw_lock);
}

static void push_formatted_line(enum midimon_msg_type type, const char *line)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;

	if ((ctx == NULL) || (ctx->fifo == NULL) || (line == NULL)) {
		return;
	}

	(void)midimon_fifo_push(ctx->fifo, type, line);
}

static void on_note_on(uint8_t channel, uint8_t note, uint8_t velocity)
{
	char note_buf[MIDIMON_NOTE_NAME_BUF_LEN];
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)(C_NOTE_ON | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(note & MIDI_DATA);
	raw[2] = (uint8_t)(velocity & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_NOTE_ON, raw, sizeof(raw));

	harm_note_to_text_w_oct(note, false, note_buf, sizeof(note_buf));
	(void)snprintf(line, sizeof(line), "CH%02u NOTE ON   %-4s (%03u) V%03u",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       note_buf, (unsigned int)note, (unsigned int)velocity);
	push_formatted_line(MIDIMON_MSG_NOTE_ON, line);
}

static void on_note_off(uint8_t channel, uint8_t note, uint8_t velocity)
{
	char note_buf[MIDIMON_NOTE_NAME_BUF_LEN];
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)(C_NOTE_OFF | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(note & MIDI_DATA);
	raw[2] = (uint8_t)(velocity & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_NOTE_OFF, raw, sizeof(raw));

	harm_note_to_text_w_oct(note, false, note_buf, sizeof(note_buf));
	(void)snprintf(line, sizeof(line), "CH%02u NOTE OFF  %-4s (%03u) V%03u",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       note_buf, (unsigned int)note, (unsigned int)velocity);
	push_formatted_line(MIDIMON_MSG_NOTE_OFF, line);
}

static void on_control_change(uint8_t channel, uint8_t controller, uint8_t value)
{
	const char *mode_name;
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)(C_CONTROL_CHANGE | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(controller & MIDI_DATA);
	raw[2] = (uint8_t)(value & MIDI_DATA);

	mode_name = channel_mode_name(controller);
	if (mode_name != NULL) {
		record_raw_bytes(MIDIMON_MSG_CHANNEL_MODE, raw, sizeof(raw));
		(void)snprintf(line, sizeof(line), "CH%02u MODE %-12s V%03u",
			       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
			       mode_name, (unsigned int)value);
		push_formatted_line(MIDIMON_MSG_CHANNEL_MODE, line);
	} else {
		record_raw_bytes(MIDIMON_MSG_CONTROL_CHANGE, raw, sizeof(raw));
		(void)snprintf(line, sizeof(line), "CH%02u CC        #%03u       V%03u",
			       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
			       (unsigned int)controller, (unsigned int)value);
		push_formatted_line(MIDIMON_MSG_CONTROL_CHANGE, line);
	}
}

static void on_program_change(uint8_t channel, uint8_t number)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[2];

	raw[0] = (uint8_t)(C_PROGRAM_CHANGE | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(number & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_PROGRAM_CHANGE, raw, sizeof(raw));

	(void)snprintf(line, sizeof(line), "CH%02u PRG CHG   #%03u",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       (unsigned int)number);
	push_formatted_line(MIDIMON_MSG_PROGRAM_CHANGE, line);
}

static void on_pitchwheel(uint8_t channel, uint8_t lsb, uint8_t msb)
{
	uint16_t raw_val;
	int32_t delta;
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)(C_PITCH_WHEEL | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(lsb & MIDI_DATA);
	raw[2] = (uint8_t)(msb & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_PITCH_WHEEL, raw, sizeof(raw));

	raw_val = (uint16_t)(((uint16_t)(msb & MIDI_DATA) << MIDIMON_SEVEN_BIT_SHIFT) |
			     (uint16_t)(lsb & MIDI_DATA));
	delta = (int32_t)raw_val - (int32_t)PITCHWHEEL_CENTER;
	(void)snprintf(line, sizeof(line), "CH%02u PITCH     %05u (%+d)",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       (unsigned int)raw_val, (int)delta);
	push_formatted_line(MIDIMON_MSG_PITCH_WHEEL, line);
}

static void on_channel_aftertouch(uint8_t channel, uint8_t pressure)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[2];

	raw[0] = (uint8_t)(C_CHANNEL_AFTERTOUCH | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(pressure & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_AFTERTOUCH, raw, sizeof(raw));

	(void)snprintf(line, sizeof(line), "CH%02u CH AT     P%03u",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       (unsigned int)pressure);
	push_formatted_line(MIDIMON_MSG_AFTERTOUCH, line);
}

static void on_poly_aftertouch(uint8_t channel, uint8_t note, uint8_t pressure)
{
	char note_buf[MIDIMON_NOTE_NAME_BUF_LEN];
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)(C_POLYPHONIC_AFTERTOUCH | (channel & MIDIMON_CHANNEL_MASK));
	raw[1] = (uint8_t)(note & MIDI_DATA);
	raw[2] = (uint8_t)(pressure & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_AFTERTOUCH, raw, sizeof(raw));

	harm_note_to_text_w_oct(note, false, note_buf, sizeof(note_buf));
	(void)snprintf(line, sizeof(line), "CH%02u POLY AT   %-4s (%03u) P%03u",
		       (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET),
		       note_buf, (unsigned int)note, (unsigned int)pressure);
	push_formatted_line(MIDIMON_MSG_AFTERTOUCH, line);
}

static void handle_rt_timing_clock(struct midimon_midi_ctx *ctx)
{
	int64_t now_ms;
	bool was_absent;
	bool valid;
	uint32_t measured_sbpm;

	ctx->clock_meas_api->pulse(ctx->clock_meas_dev);

	now_ms = k_uptime_get();
	valid = ctx->clock_meas_api->is_valid(ctx->clock_meas_dev);
	measured_sbpm = ctx->clock_meas_api->get_sbpm(ctx->clock_meas_dev);
	if (measured_sbpm > (uint32_t)UINT16_MAX) {
		measured_sbpm = (uint32_t)UINT16_MAX;
	}

	k_mutex_lock(&ctx->clock_lock, K_FOREVER);

	if (!ctx->rt_clock_seen) {
		was_absent = true;
	} else if ((now_ms - ctx->last_rt_clock_ms) > (int64_t)MIDIMON_RT_CLOCK_TIMEOUT_MS) {
		was_absent = true;
	} else {
		was_absent = false;
	}

	if (was_absent) {
		ctx->pulses_since_resume = 1U;
	} else if (ctx->pulses_since_resume < MIDIMON_RT_CLOCK_WARMUP_PULSES) {
		ctx->pulses_since_resume++;
	}

	ctx->last_rt_clock_ms = now_ms;
	ctx->rt_clock_seen = true;
	ctx->bpm_valid = valid;
	ctx->sbpm = (uint16_t)measured_sbpm;

	k_mutex_unlock(&ctx->clock_lock);
}

static void on_realtime(uint8_t msg)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;
	char line[MIDIMON_FIFO_LINE_MAX_LEN];

	if (ctx == NULL) {
		return;
	}

	if (msg == RT_TIMING_CLOCK) {
		handle_rt_timing_clock(ctx);
		return;
	}

	switch (msg) {
	case RT_START:
		record_raw_bytes(MIDIMON_MSG_REALTIME, &msg, sizeof(msg));
		push_formatted_line(MIDIMON_MSG_REALTIME, "RT   START");
		break;
	case RT_CONTINUE:
		record_raw_bytes(MIDIMON_MSG_REALTIME, &msg, sizeof(msg));
		push_formatted_line(MIDIMON_MSG_REALTIME, "RT   CONTINUE");
		break;
	case RT_STOP:
		record_raw_bytes(MIDIMON_MSG_REALTIME, &msg, sizeof(msg));
		push_formatted_line(MIDIMON_MSG_REALTIME, "RT   STOP");
		break;
	case RT_ACTIVE_SENSING:
		record_raw_bytes(MIDIMON_MSG_ACTIVE_SENSING, &msg, sizeof(msg));
		push_formatted_line(MIDIMON_MSG_ACTIVE_SENSING, "RT   ACTIVE SENSE");
		break;
	case RT_RESET:
		record_raw_bytes(MIDIMON_MSG_REALTIME, &msg, sizeof(msg));
		push_formatted_line(MIDIMON_MSG_REALTIME, "RT   RESET");
		break;
	default:
		record_raw_bytes(MIDIMON_MSG_REALTIME, &msg, sizeof(msg));
		(void)snprintf(line, sizeof(line), "RT   0x%02X", (unsigned int)msg);
		push_formatted_line(MIDIMON_MSG_REALTIME, line);
		break;
	}
}

static void on_mtc_quarter_frame(uint8_t data)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[2];

	raw[0] = (uint8_t)SYSTEM_MTC_QUARTER_FRAME;
	raw[1] = (uint8_t)(data & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_SYSTEM_COMMON, raw, sizeof(raw));

	(void)snprintf(line, sizeof(line), "SYS  MTC QF    0x%02X", (unsigned int)data);
	push_formatted_line(MIDIMON_MSG_SYSTEM_COMMON, line);
}

static void on_song_position(uint16_t pos)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];

	raw[0] = (uint8_t)SYSTEM_SONG_POSITION;
	raw[1] = (uint8_t)(pos & MIDI_DATA);
	raw[2] = (uint8_t)((pos >> MIDIMON_SEVEN_BIT_SHIFT) & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_SYSTEM_COMMON, raw, sizeof(raw));

	(void)snprintf(line, sizeof(line), "SYS  SONG POS  %05u", (unsigned int)pos);
	push_formatted_line(MIDIMON_MSG_SYSTEM_COMMON, line);
}

static void on_song_select(uint8_t song)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[2];

	raw[0] = (uint8_t)SYSTEM_SONG_SELECT;
	raw[1] = (uint8_t)(song & MIDI_DATA);
	record_raw_bytes(MIDIMON_MSG_SYSTEM_COMMON, raw, sizeof(raw));

	(void)snprintf(line, sizeof(line), "SYS  SONG SEL  #%03u", (unsigned int)song);
	push_formatted_line(MIDIMON_MSG_SYSTEM_COMMON, line);
}

static void on_tune_request(void)
{
	uint8_t raw = (uint8_t)SYSTEM_TUNE_REQUEST;

	record_raw_bytes(MIDIMON_MSG_SYSTEM_COMMON, &raw, sizeof(raw));
	push_formatted_line(MIDIMON_MSG_SYSTEM_COMMON, "SYS  TUNE REQ");
}

static void on_sysex_start(void)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;

	if (ctx == NULL) {
		return;
	}

	ctx->sysex_active = true;
	ctx->sysex_preview_len = 0U;
	ctx->sysex_total_bytes = 0U;
}

static void on_sysex_data(uint8_t data)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;

	if (ctx == NULL) {
		return;
	}

	if (!ctx->sysex_active) {
		ctx->sysex_active = true;
		ctx->sysex_preview_len = 0U;
		ctx->sysex_total_bytes = 0U;
	}

	if (ctx->sysex_preview_len < MIDIMON_SYSEX_PREVIEW_BYTES) {
		ctx->sysex_preview[ctx->sysex_preview_len] = data;
		ctx->sysex_preview_len++;
	}
	ctx->sysex_total_bytes++;
}

static void on_sysex_stop(void)
{
	struct midimon_midi_ctx *ctx = midi_cb_ctx;
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	int written;
	size_t offset;
	size_t i;

	if (ctx == NULL) {
		return;
	}

	record_raw_sysex(ctx);

	written = snprintf(line, sizeof(line), "SYS  SYSEX (%uB):",
			   (unsigned int)ctx->sysex_total_bytes);
	if (written < 0) {
		ctx->sysex_active = false;
		return;
	}

	offset = (size_t)written;
	for (i = 0U; (i < ctx->sysex_preview_len) && (offset < sizeof(line)); i++) {
		written = snprintf(&line[offset], sizeof(line) - offset, " %02X",
				   (unsigned int)ctx->sysex_preview[i]);
		if (written < 0) {
			break;
		}
		offset += (size_t)written;
	}

	if ((ctx->sysex_total_bytes > ctx->sysex_preview_len) && (offset < sizeof(line))) {
		(void)snprintf(&line[offset], sizeof(line) - offset, " ..");
	}

	ctx->sysex_active = false;
	push_formatted_line(MIDIMON_MSG_SYSEX, line);
}

static void midi_rx_thread_entry(void *p1, void *p2, void *p3)
{
	struct midimon_midi_ctx *ctx = (struct midimon_midi_ctx *)p1;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	if ((ctx == NULL) || (ctx->serial_dev == NULL)) {
		return;
	}

	LOG_INF("MIDI RX parser thread started on %s", ctx->serial_dev->name);

	while (true) {
		midi1_serial_receiveparser(ctx->serial_dev);
	}
}

int midimon_midi_init(struct midimon_midi_ctx *ctx,
		      const struct device *serial_dev,
		      const struct device *clock_meas_dev,
		      struct midimon_fifo *fifo)
{
	struct midi1_serial_callbacks cb;
	int ret;

	if ((ctx == NULL) || (serial_dev == NULL) || (clock_meas_dev == NULL) ||
	    (fifo == NULL)) {
		return -EINVAL;
	}

	if (!device_is_ready(serial_dev)) {
		LOG_ERR("MIDI serial device %s is not ready", serial_dev->name);
		return -ENODEV;
	}

	if (!device_is_ready(clock_meas_dev)) {
		LOG_ERR("MIDI clock measurement device %s is not ready", clock_meas_dev->name);
		return -ENODEV;
	}

	if (clock_meas_dev->api == NULL) {
		LOG_ERR("MIDI clock measurement device %s has no API table", clock_meas_dev->name);
		return -ENOTSUP;
	}

	memset(ctx, 0, sizeof(*ctx));
	k_mutex_init(&ctx->clock_lock);
	k_mutex_init(&ctx->raw_lock);
	ctx->serial_dev = serial_dev;
	ctx->clock_meas_dev = clock_meas_dev;
	ctx->clock_meas_api = (const struct midi1_clock_meas_cntr_api *)clock_meas_dev->api;
	ctx->fifo = fifo;
	midi_cb_ctx = ctx;

	memset(&cb, 0, sizeof(cb));
	cb.note_on = on_note_on;
	cb.note_off = on_note_off;
	cb.control_change = on_control_change;
	cb.pitchwheel = on_pitchwheel;
	cb.program_change = on_program_change;
	cb.channel_aftertouch = on_channel_aftertouch;
	cb.poly_aftertouch = on_poly_aftertouch;
	cb.realtime = on_realtime;
	cb.mtc_quarter_frame = on_mtc_quarter_frame;
	cb.song_position = on_song_position;
	cb.song_select = on_song_select;
	cb.tune_request = on_tune_request;
	cb.sysex_start = on_sysex_start;
	cb.sysex_data = on_sysex_data;
	cb.sysex_stop = on_sysex_stop;

	ret = midi1_serial_register_callbacks(ctx->serial_dev, &cb);
	if (ret < 0) {
		LOG_ERR("Failed to register midi1_serial callbacks (err %d)", ret);
		return ret;
	}

	return 0;
}

int midimon_midi_start(struct midimon_midi_ctx *ctx,
		       k_thread_stack_t *stack,
		       size_t stack_size)
{
	if ((ctx == NULL) || (stack == NULL) || (stack_size == 0U)) {
		return -EINVAL;
	}

	(void)k_thread_create(&ctx->rx_thread,
			      stack,
			      stack_size,
			      midi_rx_thread_entry,
			      ctx, NULL, NULL,
			      MIDIMON_MIDI_THREAD_PRIORITY,
			      0, K_NO_WAIT);
	(void)k_thread_name_set(&ctx->rx_thread, "midi_rx");

	return 0;
}

void midimon_midi_get_clock_status(struct midimon_midi_ctx *ctx,
				   struct midimon_clock_status *status)
{
	int64_t now_ms;
	int64_t elapsed_ms;

	if ((ctx == NULL) || (status == NULL)) {
		return;
	}

	now_ms = k_uptime_get();

	k_mutex_lock(&ctx->clock_lock, K_FOREVER);

	if (ctx->rt_clock_seen) {
		elapsed_ms = now_ms - ctx->last_rt_clock_ms;
		if ((elapsed_ms >= 0) && (elapsed_ms <= (int64_t)MIDIMON_RT_CLOCK_TIMEOUT_MS)) {
			status->present = true;
			if (ctx->bpm_valid &&
			    (ctx->pulses_since_resume >= MIDIMON_RT_CLOCK_WARMUP_PULSES)) {
				status->bpm_valid = true;
				status->sbpm = ctx->sbpm;
			} else {
				status->bpm_valid = false;
				status->sbpm = 0U;
			}
		} else {
			status->present = false;
			status->bpm_valid = false;
			status->sbpm = 0U;
		}
	} else {
		status->present = false;
		status->bpm_valid = false;
		status->sbpm = 0U;
	}

	k_mutex_unlock(&ctx->clock_lock);
}

void midimon_midi_get_last_raw(struct midimon_midi_ctx *ctx,
			       struct midimon_last_raw *out_raw)
{
	if ((ctx == NULL) || (out_raw == NULL)) {
		return;
	}

	k_mutex_lock(&ctx->raw_lock, K_FOREVER);
	memcpy(out_raw, &ctx->last_raw, sizeof(*out_raw));
	k_mutex_unlock(&ctx->raw_lock);
}

void midimon_midi_clear_last_raw(struct midimon_midi_ctx *ctx)
{
	if (ctx == NULL) {
		return;
	}

	k_mutex_lock(&ctx->raw_lock, K_FOREVER);
	ctx->last_raw.valid = false;
	ctx->last_raw.has_third_byte = false;
	ctx->last_raw.third_byte = 0U;
	ctx->last_raw.raw_hex[0] = '\0';
	ctx->last_raw.revision++;
	k_mutex_unlock(&ctx->raw_lock);
}
