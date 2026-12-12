/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_midi.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-05
 * @brief MIDI 1.0 UMP receiver and message formatter for the MIDI monitor.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/audio/midi.h>
#include <zephyr/audio/midi1_ump.h>
#include <zephyr/drivers/midi.h>
#include <zephyr/drivers/midi_clock/midi_clock_meas.h>
#include <zephyr/logging/log.h>

#include "midimon_midi.h"

LOG_MODULE_REGISTER(midimon_midi, CONFIG_LOG_DEFAULT_LEVEL);

/** @brief Buffer length for thread-safe note name with octave (e.g. "C#4"). */
#define MIDIMON_NOTE_NAME_BUF_LEN		8U

/** @brief Number of semitones in one musical octave. */
#define MIDIMON_SEMITONES_PER_OCTAVE		12U

/** @brief Octave offset matching MIDI note 60 as C3 (note / 12 - 2). */
#define MIDIMON_OCTAVE_OFFSET			2

/** @brief Offset converting zero-based MIDI channel (0..15) to 1-based display (1..16). */
#define MIDIMON_CHANNEL_DISPLAY_OFFSET		1U

/** @brief Bit shift for the 7-bit MSB in 14-bit MIDI values such as pitch bend. */
#define MIDIMON_SEVEN_BIT_SHIFT			7U

/** @brief Mask extracting a 7-bit MIDI data value (0..127). */
#define MIDIMON_DATA_MASK			0x7FU

/** @brief Centre value of a 14-bit MIDI pitch bend message (0..16383). */
#define MIDIMON_PITCH_BEND_CENTER		8192U

/** @brief Byte length of a 2-byte MIDI 1.0 message (status + 1 data byte). */
#define MIDIMON_TWO_BYTE_MSG_LEN		2U

/** @brief Byte length of a 3-byte MIDI 1.0 message (status + 2 data bytes). */
#define MIDIMON_THREE_BYTE_MSG_LEN		3U

/** @brief Index of the 3rd byte (second data byte, 0..127) in a 3-byte MIDI message. */
#define MIDIMON_THIRD_BYTE_IDX			2U

/** @brief MIDI 1.0 System Exclusive start status byte. */
#define MIDIMON_SYSEX_START_BYTE		0xF0U

/** @brief MIDI 1.0 System Exclusive end (EOX) status byte. */
#define MIDIMON_SYSEX_END_BYTE			0xF7U

/** @brief Number of pulses required after clock resume to flush block-average history. */
#define MIDIMON_RT_CLOCK_WARMUP_PULSES		((uint32_t)CONFIG_MIDI_CLOCK_MEAS_BLOCKAVG_SIZE + 1U)

/** @brief MIDI Channel Mode controller numbers (120..127). */
#define MIDIMON_CC_ALL_SOUNDS_OFF		120U
#define MIDIMON_CC_RESET_ALL_CONTROLLERS	121U
#define MIDIMON_CC_LOCAL_CONTROL		122U
#define MIDIMON_CC_ALL_NOTES_OFF		123U
#define MIDIMON_CC_OMNI_OFF			124U
#define MIDIMON_CC_OMNI_ON			125U
#define MIDIMON_CC_MONO_ON			126U
#define MIDIMON_CC_POLY_ON			127U

static void format_note_name(uint8_t note, char *buf, size_t len)
{
	static const char *const sharp_notes[MIDIMON_SEMITONES_PER_OCTAVE] = {
		"C ", "C#", "D ", "D#", "E ", "F ",
		"F#", "G ", "G#", "A ", "A#", "B "
	};
	uint8_t masked_note;
	uint8_t semitone;
	int octave;

	if ((buf == NULL) || (len == 0U)) {
		return;
	}

	masked_note = (uint8_t)(note & MIDIMON_DATA_MASK);
	octave = ((int)masked_note / (int)MIDIMON_SEMITONES_PER_OCTAVE) - MIDIMON_OCTAVE_OFFSET;
	semitone = (uint8_t)(masked_note % MIDIMON_SEMITONES_PER_OCTAVE);
	(void)snprintf(buf, len, "%s%d", sharp_notes[semitone], octave);
}

static const char *channel_mode_name(uint8_t controller)
{
	switch (controller) {
	case MIDIMON_CC_ALL_SOUNDS_OFF:
		return "ALL SND OFF";
	case MIDIMON_CC_RESET_ALL_CONTROLLERS:
		return "RST CTRL";
	case MIDIMON_CC_LOCAL_CONTROL:
		return "LOCAL CTRL";
	case MIDIMON_CC_ALL_NOTES_OFF:
		return "ALL NOTE OFF";
	case MIDIMON_CC_OMNI_OFF:
		return "OMNI OFF";
	case MIDIMON_CC_OMNI_ON:
		return "OMNI ON";
	case MIDIMON_CC_MONO_ON:
		return "MONO ON";
	case MIDIMON_CC_POLY_ON:
		return "POLY ON";
	default:
		return NULL;
	}
}

static void record_raw_bytes(struct midimon_midi_ctx *ctx,
			     enum midimon_msg_type type,
			     const uint8_t *bytes,
			     size_t len)
{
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
		ctx->last_raw.third_byte =
			(uint8_t)(bytes[MIDIMON_THIRD_BYTE_IDX] & MIDIMON_DATA_MASK);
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
			   (unsigned int)MIDIMON_SYSEX_START_BYTE);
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
			       (unsigned int)MIDIMON_SYSEX_END_BYTE);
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

static bool is_rt_msg_type(enum midimon_msg_type type)
{
	if ((type == MIDIMON_MSG_REALTIME) || (type == MIDIMON_MSG_ACTIVE_SENSING)) {
		return true;
	}

	return false;
}

static bool is_rt_filtered(struct midimon_midi_ctx *ctx)
{
	bool filtered;

	k_mutex_lock(&ctx->filter_lock, K_FOREVER);
	filtered = ctx->filter_rt;
	k_mutex_unlock(&ctx->filter_lock);

	return filtered;
}

static void push_formatted_line(struct midimon_midi_ctx *ctx,
				enum midimon_msg_type type,
				const char *line)
{
	if ((ctx == NULL) || (ctx->fifo == NULL) || (line == NULL)) {
		return;
	}

	if (is_rt_msg_type(type) && is_rt_filtered(ctx)) {
		return;
	}

	(void)midimon_fifo_push(ctx->fifo, type, line);
}

static void handle_channel_voice(struct midimon_midi_ctx *ctx, const struct midi_ump ump)
{
	char note_buf[MIDIMON_NOTE_NAME_BUF_LEN];
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];
	uint8_t status = (uint8_t)UMP_MIDI_STATUS(ump);
	uint8_t cmd = (uint8_t)UMP_MIDI_COMMAND(ump);
	uint8_t channel = (uint8_t)UMP_MIDI_CHANNEL(ump);
	uint8_t p1 = (uint8_t)UMP_MIDI1_P1(ump);
	uint8_t p2 = (uint8_t)UMP_MIDI1_P2(ump);
	unsigned int disp_ch = (unsigned int)(channel + MIDIMON_CHANNEL_DISPLAY_OFFSET);

	switch (cmd) {
	case UMP_MIDI_NOTE_ON:
		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		record_raw_bytes(ctx, MIDIMON_MSG_NOTE_ON, raw, MIDIMON_THREE_BYTE_MSG_LEN);
		format_note_name(p1, note_buf, sizeof(note_buf));
		(void)snprintf(line, sizeof(line),
			       "CH%02u NOTE ON   %-4s (%03u) V%03u  [%02X %02X %02X]",
			       disp_ch, note_buf, (unsigned int)p1, (unsigned int)p2,
			       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
		push_formatted_line(ctx, MIDIMON_MSG_NOTE_ON, line);
		break;

	case UMP_MIDI_NOTE_OFF:
		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		record_raw_bytes(ctx, MIDIMON_MSG_NOTE_OFF, raw, MIDIMON_THREE_BYTE_MSG_LEN);
		format_note_name(p1, note_buf, sizeof(note_buf));
		(void)snprintf(line, sizeof(line),
			       "CH%02u NOTE OFF  %-4s (%03u) V%03u  [%02X %02X %02X]",
			       disp_ch, note_buf, (unsigned int)p1, (unsigned int)p2,
			       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
		push_formatted_line(ctx, MIDIMON_MSG_NOTE_OFF, line);
		break;

	case UMP_MIDI_CONTROL_CHANGE: {
		const char *mode_name = channel_mode_name(p1);

		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		if (mode_name != NULL) {
			record_raw_bytes(ctx, MIDIMON_MSG_CHANNEL_MODE, raw,
					 MIDIMON_THREE_BYTE_MSG_LEN);
			(void)snprintf(line, sizeof(line),
				       "CH%02u MODE %-12s V%03u  [%02X %02X %02X]",
				       disp_ch, mode_name, (unsigned int)p2,
				       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
			push_formatted_line(ctx, MIDIMON_MSG_CHANNEL_MODE, line);
		} else {
			record_raw_bytes(ctx, MIDIMON_MSG_CONTROL_CHANGE, raw,
					 MIDIMON_THREE_BYTE_MSG_LEN);
			(void)snprintf(line, sizeof(line),
				       "CH%02u CC        #%03u       V%03u  [%02X %02X %02X]",
				       disp_ch, (unsigned int)p1, (unsigned int)p2,
				       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
			push_formatted_line(ctx, MIDIMON_MSG_CONTROL_CHANGE, line);
		}
		break;
	}

	case UMP_MIDI_PROGRAM_CHANGE:
		raw[0] = status;
		raw[1] = p1;
		record_raw_bytes(ctx, MIDIMON_MSG_PROGRAM_CHANGE, raw, MIDIMON_TWO_BYTE_MSG_LEN);
		(void)snprintf(line, sizeof(line), "CH%02u PRG CHG   #%03u  [%02X %02X]",
			       disp_ch, (unsigned int)p1,
			       (unsigned int)status, (unsigned int)p1);
		push_formatted_line(ctx, MIDIMON_MSG_PROGRAM_CHANGE, line);
		break;

	case UMP_MIDI_PITCH_BEND: {
		uint16_t raw_val;
		int32_t delta;

		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		record_raw_bytes(ctx, MIDIMON_MSG_PITCH_WHEEL, raw, MIDIMON_THREE_BYTE_MSG_LEN);
		raw_val = (uint16_t)(((uint16_t)p2 << MIDIMON_SEVEN_BIT_SHIFT) | (uint16_t)p1);
		delta = (int32_t)raw_val - (int32_t)MIDIMON_PITCH_BEND_CENTER;
		(void)snprintf(line, sizeof(line),
			       "CH%02u PITCH     %05u (%+d)  [%02X %02X %02X]",
			       disp_ch, (unsigned int)raw_val, (int)delta,
			       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
		push_formatted_line(ctx, MIDIMON_MSG_PITCH_WHEEL, line);
		break;
	}

	case UMP_MIDI_CHAN_AFTERTOUCH:
		raw[0] = status;
		raw[1] = p1;
		record_raw_bytes(ctx, MIDIMON_MSG_AFTERTOUCH, raw, MIDIMON_TWO_BYTE_MSG_LEN);
		(void)snprintf(line, sizeof(line), "CH%02u CH AT     P%03u  [%02X %02X]",
			       disp_ch, (unsigned int)p1,
			       (unsigned int)status, (unsigned int)p1);
		push_formatted_line(ctx, MIDIMON_MSG_AFTERTOUCH, line);
		break;

	case UMP_MIDI_AFTERTOUCH:
		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		record_raw_bytes(ctx, MIDIMON_MSG_AFTERTOUCH, raw, MIDIMON_THREE_BYTE_MSG_LEN);
		format_note_name(p1, note_buf, sizeof(note_buf));
		(void)snprintf(line, sizeof(line),
			       "CH%02u POLY AT   %-4s (%03u) P%03u  [%02X %02X %02X]",
			       disp_ch, note_buf, (unsigned int)p1, (unsigned int)p2,
			       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
		push_formatted_line(ctx, MIDIMON_MSG_AFTERTOUCH, line);
		break;

	default:
		break;
	}
}

static void handle_rt_timing_clock(struct midimon_midi_ctx *ctx)
{
	int64_t now_ms;
	bool was_absent;
	bool valid;
	uint16_t measured_sbpm;

	midi_clock_meas_pulse(ctx->clock_meas_dev);

	now_ms = k_uptime_get();
	valid = midi_clock_meas_is_valid(ctx->clock_meas_dev);
	measured_sbpm = midi_clock_meas_get_sbpm(ctx->clock_meas_dev);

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
	ctx->sbpm = measured_sbpm;

	k_mutex_unlock(&ctx->clock_lock);
}

static void handle_sys_rt_common(struct midimon_midi_ctx *ctx, const struct midi_ump ump)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	uint8_t raw[MIDIMON_THREE_BYTE_MSG_LEN];
	uint8_t status = (uint8_t)UMP_MIDI_STATUS(ump);
	uint8_t p1 = (uint8_t)UMP_MIDI1_P1(ump);
	uint8_t p2 = (uint8_t)UMP_MIDI1_P2(ump);

	switch (status) {
	case UMP_SYS_TIMING_CLOCK:
		handle_rt_timing_clock(ctx);
		if (!is_rt_filtered(ctx)) {
			record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
			(void)snprintf(line, sizeof(line), "RT   TIMING CLOCK  [%02X]",
				       (unsigned int)status);
			push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		}
		break;

	case UMP_SYS_START:
		record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "RT   START  [%02X]", (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		break;

	case UMP_SYS_CONTINUE:
		record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "RT   CONTINUE  [%02X]", (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		break;

	case UMP_SYS_STOP:
		record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "RT   STOP  [%02X]", (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		break;

	case UMP_SYS_ACTIVE_SENSING:
		if (!is_rt_filtered(ctx)) {
			record_raw_bytes(ctx, MIDIMON_MSG_ACTIVE_SENSING, &status, sizeof(status));
			(void)snprintf(line, sizeof(line), "RT   ACTIVE SENSE  [%02X]",
				       (unsigned int)status);
			push_formatted_line(ctx, MIDIMON_MSG_ACTIVE_SENSING, line);
		}
		break;

	case UMP_SYS_RESET:
		record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "RT   RESET  [%02X]", (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		break;

	case UMP_SYS_MIDI_TIME_CODE:
		raw[0] = status;
		raw[1] = p1;
		record_raw_bytes(ctx, MIDIMON_MSG_SYSTEM_COMMON, raw, MIDIMON_TWO_BYTE_MSG_LEN);
		(void)snprintf(line, sizeof(line), "SYS  MTC QF    0x%02X  [%02X %02X]",
			       (unsigned int)p1, (unsigned int)status, (unsigned int)p1);
		push_formatted_line(ctx, MIDIMON_MSG_SYSTEM_COMMON, line);
		break;

	case UMP_SYS_SONG_POSITION: {
		uint16_t pos = (uint16_t)(((uint16_t)p2 << MIDIMON_SEVEN_BIT_SHIFT) | (uint16_t)p1);

		raw[0] = status;
		raw[1] = p1;
		raw[2] = p2;
		record_raw_bytes(ctx, MIDIMON_MSG_SYSTEM_COMMON, raw, MIDIMON_THREE_BYTE_MSG_LEN);
		(void)snprintf(line, sizeof(line), "SYS  SONG POS  %05u  [%02X %02X %02X]",
			       (unsigned int)pos,
			       (unsigned int)status, (unsigned int)p1, (unsigned int)p2);
		push_formatted_line(ctx, MIDIMON_MSG_SYSTEM_COMMON, line);
		break;
	}

	case UMP_SYS_SONG_SELECT:
		raw[0] = status;
		raw[1] = p1;
		record_raw_bytes(ctx, MIDIMON_MSG_SYSTEM_COMMON, raw, MIDIMON_TWO_BYTE_MSG_LEN);
		(void)snprintf(line, sizeof(line), "SYS  SONG SEL  #%03u  [%02X %02X]",
			       (unsigned int)p1, (unsigned int)status, (unsigned int)p1);
		push_formatted_line(ctx, MIDIMON_MSG_SYSTEM_COMMON, line);
		break;

	case UMP_SYS_TUNE_REQUEST:
		record_raw_bytes(ctx, MIDIMON_MSG_SYSTEM_COMMON, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "SYS  TUNE REQ  [%02X]", (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_SYSTEM_COMMON, line);
		break;

	default:
		record_raw_bytes(ctx, MIDIMON_MSG_REALTIME, &status, sizeof(status));
		(void)snprintf(line, sizeof(line), "RT   0x%02X  [%02X]",
			       (unsigned int)status, (unsigned int)status);
		push_formatted_line(ctx, MIDIMON_MSG_REALTIME, line);
		break;
	}
}

static void reset_sysex_accum(struct midimon_midi_ctx *ctx)
{
	ctx->sysex_active = true;
	ctx->sysex_preview_len = 0U;
	ctx->sysex_total_bytes = 0U;
}

static void append_sysex_bytes(struct midimon_midi_ctx *ctx, const uint8_t *payload, size_t count)
{
	size_t i;

	for (i = 0U; i < count; i++) {
		if (ctx->sysex_preview_len < MIDIMON_SYSEX_PREVIEW_BYTES) {
			ctx->sysex_preview[ctx->sysex_preview_len] = payload[i];
			ctx->sysex_preview_len++;
		}
		ctx->sysex_total_bytes++;
	}
}

static void finish_sysex(struct midimon_midi_ctx *ctx)
{
	char line[MIDIMON_FIFO_LINE_MAX_LEN];
	size_t offset;
	size_t i;
	int written;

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
	push_formatted_line(ctx, MIDIMON_MSG_SYSEX, line);
}

static void handle_sysex7(struct midimon_midi_ctx *ctx, const struct midi_ump ump)
{
	uint8_t payload[UMP_SYSEX7_MAX_BYTES];
	uint8_t sx_status;
	int count;

	count = midi1_ump_sysex7_unpack(ump, payload, sizeof(payload));
	if (count < 0) {
		return;
	}

	sx_status = (uint8_t)UMP_SYSEX7_STATUS(ump);
	switch (sx_status) {
	case UMP_SYSEX7_COMPLETE:
		reset_sysex_accum(ctx);
		append_sysex_bytes(ctx, payload, (size_t)count);
		finish_sysex(ctx);
		break;

	case UMP_SYSEX7_START:
		reset_sysex_accum(ctx);
		append_sysex_bytes(ctx, payload, (size_t)count);
		break;

	case UMP_SYSEX7_CONTINUE:
		if (!ctx->sysex_active) {
			reset_sysex_accum(ctx);
		}
		append_sysex_bytes(ctx, payload, (size_t)count);
		break;

	case UMP_SYSEX7_END:
		if (!ctx->sysex_active) {
			reset_sysex_accum(ctx);
		}
		append_sysex_bytes(ctx, payload, (size_t)count);
		finish_sysex(ctx);
		break;

	default:
		break;
	}
}

static void on_midi_rx(const struct device *dev, const struct midi_ump ump, void *user_data)
{
	struct midimon_midi_ctx *ctx = (struct midimon_midi_ctx *)user_data;

	ARG_UNUSED(dev);

	if (ctx == NULL) {
		return;
	}

	switch (UMP_MT(ump)) {
	case UMP_MT_MIDI1_CHANNEL_VOICE:
		handle_channel_voice(ctx, ump);
		break;

	case UMP_MT_SYS_RT_COMMON:
		handle_sys_rt_common(ctx, ump);
		break;

	case UMP_MT_DATA_64:
		handle_sysex7(ctx, ump);
		break;

	default:
		break;
	}
}

static const struct midi_ops midimon_midi_ops = {
	.rx_packet_cb = on_midi_rx,
};

int midimon_midi_init(struct midimon_midi_ctx *ctx,
		      const struct device *midi_dev,
		      const struct device *clock_meas_dev,
		      struct midimon_fifo *fifo)
{
	int ret;

	if ((ctx == NULL) || (midi_dev == NULL) || (clock_meas_dev == NULL) ||
	    (fifo == NULL)) {
		return -EINVAL;
	}

	if (!device_is_ready(midi_dev)) {
		LOG_ERR("MIDI device %s is not ready", midi_dev->name);
		return -ENODEV;
	}

	if (!device_is_ready(clock_meas_dev)) {
		LOG_ERR("MIDI clock measurement device %s is not ready",
			clock_meas_dev->name);
		return -ENODEV;
	}

	memset(ctx, 0, sizeof(*ctx));
	k_mutex_init(&ctx->clock_lock);
	k_mutex_init(&ctx->raw_lock);
	k_mutex_init(&ctx->filter_lock);
	ctx->filter_rt = false;
	ctx->midi_dev = midi_dev;
	ctx->clock_meas_dev = clock_meas_dev;
	ctx->fifo = fifo;

	ret = midi_set_ops(ctx->midi_dev, &midimon_midi_ops, ctx);
	if (ret < 0) {
		LOG_ERR("Failed to register MIDI callbacks (err %d)", ret);
		return ret;
	}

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
		if ((elapsed_ms >= 0) &&
		    (elapsed_ms <= (int64_t)MIDIMON_RT_CLOCK_TIMEOUT_MS)) {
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

void midimon_midi_set_rt_filter(struct midimon_midi_ctx *ctx, bool filter_rt)
{
	if (ctx == NULL) {
		return;
	}

	k_mutex_lock(&ctx->filter_lock, K_FOREVER);
	ctx->filter_rt = filter_rt;
	k_mutex_unlock(&ctx->filter_lock);
}
