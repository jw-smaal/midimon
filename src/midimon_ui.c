/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_ui.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-05
 * @brief LVGL MIDI monitor screen implementation with colour-coded messages,
 *        bottom RAW hex display, and 0..127 3rd-byte level bar.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <lvgl.h>
#include <lvgl_zephyr.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/midi_clock/midi_clock_math.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "midimon_ui.h"

LOG_MODULE_REGISTER(midimon_ui, CONFIG_LOG_DEFAULT_LEVEL);

/** @brief Background colour (pure black, 24-bit RGB). */
#define MIDIMON_UI_COLOR_BG		0x000000U

/** @brief Primary monitor green colour (24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN		0x00FF00U

/** @brief Muted green colour for borders, scrollbar, and idle text (24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN_DIM	0x008000U

/** @brief Dark green fill for active/pressed buttons (24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN_DARK	0x003800U

/** @brief Absent RT clock indicator colour (red, 24-bit RGB). */
#define MIDIMON_UI_COLOR_RED		0xFF2020U

/** @brief Per-message text colours on black background (24-bit RGB). */
#define MIDIMON_UI_COLOR_NOTE_ON	0x00FF00U
#define MIDIMON_UI_COLOR_NOTE_OFF	0x9E9E9EU
#define MIDIMON_UI_COLOR_CC		0xFF9800U
#define MIDIMON_UI_COLOR_CHAN_MODE	0xFF6D00U
#define MIDIMON_UI_COLOR_PROG_CHG	0x00E5FFU
#define MIDIMON_UI_COLOR_PITCH_WHEEL	0xFFEB3BU
#define MIDIMON_UI_COLOR_AFTERTOUCH	0xE040FBU
#define MIDIMON_UI_COLOR_SYS_COMMON	0x64B5F6U
#define MIDIMON_UI_COLOR_SYSEX		0xFFFFFFU
#define MIDIMON_UI_COLOR_REALTIME	0xFF5252U
#define MIDIMON_UI_COLOR_ACTIVE_SENSE	0x607D8BU

/** @brief Fixed top header bar height in pixels. */
#define MIDIMON_UI_HEADER_HEIGHT_PX	44

/** @brief Fixed bottom footer bar height in pixels. */
#define MIDIMON_UI_FOOTER_HEIGHT_PX	44

/** @brief Vertical Y origin of the bottom footer panel in pixels. */
#define MIDIMON_UI_FOOTER_Y_PX		(MIDIMON_UI_SCREEN_HEIGHT - MIDIMON_UI_FOOTER_HEIGHT_PX)

/** @brief Divider border thickness along header and footer edges in pixels. */
#define MIDIMON_UI_BAR_BORDER_PX	1

/** @brief Scrollable message viewport height in pixels. */
#define MIDIMON_UI_LOG_HEIGHT_PX	(MIDIMON_UI_SCREEN_HEIGHT - \
					 MIDIMON_UI_HEADER_HEIGHT_PX - \
					 MIDIMON_UI_FOOTER_HEIGHT_PX)

/** @brief Horizontal padding inside the message viewport in pixels. */
#define MIDIMON_UI_LOG_PAD_X_PX		8

/** @brief Vertical padding inside the message viewport in pixels. */
#define MIDIMON_UI_LOG_PAD_Y_PX		6

/** @brief Vertical spacing in pixels between message rows. */
#define MIDIMON_UI_LOG_ROW_GAP_PX	3

/** @brief Diameter of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_SIZE_PX		12

/** @brief Corner radius of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_RADIUS_PX	6

/** @brief Horizontal offset of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_X_OFS_PX		10

/** @brief Horizontal offset of the RT clock status text in pixels. */
#define MIDIMON_UI_CLOCK_LBL_X_OFS_PX	28

/** @brief Width of the CLEAR touch button in pixels. */
#define MIDIMON_UI_CLEAR_BTN_WIDTH_PX	68

/** @brief Width of the PAUSE/RESUME touch button in pixels. */
#define MIDIMON_UI_PAUSE_BTN_WIDTH_PX	78

/** @brief Width of the Realtime filter touch button in pixels. */
#define MIDIMON_UI_RT_BTN_WIDTH_PX	68

/** @brief Height of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_HEIGHT_PX	32

/** @brief Border width of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_BORDER_PX	1

/** @brief Corner radius of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_RADIUS_PX	4

/** @brief Right margin of the CLEAR button in pixels. */
#define MIDIMON_UI_CLEAR_BTN_X_OFS_PX	(-8)

/** @brief Horizontal offset of the PAUSE button from the right edge in pixels. */
#define MIDIMON_UI_PAUSE_BTN_X_OFS_PX	(-82)

/** @brief Horizontal offset of the Realtime filter button from the right edge in pixels. */
#define MIDIMON_UI_RT_BTN_X_OFS_PX	(-166)

/** @brief Left margin of the footer RAW hex label in pixels. */
#define MIDIMON_UI_RAW_LBL_X_OFS_PX	10

/** @brief Fixed width of the footer RAW hex label in pixels. */
#define MIDIMON_UI_RAW_LBL_WIDTH_PX	248

/** @brief Width of the 0..127 3rd-byte progress bar in pixels. */
#define MIDIMON_UI_VAL_BAR_WIDTH_PX	162

/** @brief Height of the 0..127 3rd-byte progress bar in pixels. */
#define MIDIMON_UI_VAL_BAR_HEIGHT_PX	16

/** @brief Right offset of the 0..127 progress bar in pixels. */
#define MIDIMON_UI_VAL_BAR_X_OFS_PX	(-50)

/** @brief Corner radius of the progress bar track in pixels. */
#define MIDIMON_UI_VAL_BAR_RADIUS_PX	3

/** @brief Corner radius of the progress bar fill indicator in pixels. */
#define MIDIMON_UI_VAL_IND_RADIUS_PX	2

/** @brief Width of the numeric 3rd-byte readout beside the progress bar in pixels. */
#define MIDIMON_UI_VAL_LBL_WIDTH_PX	36

/** @brief Right margin of the numeric 3rd-byte readout in pixels. */
#define MIDIMON_UI_VAL_LBL_X_OFS_PX	(-8)

/** @brief Minimum value of the 3rd-byte MIDI progress bar. */
#define MIDIMON_UI_MIDI_VAL_MIN		0

/** @brief Maximum value of the 3rd-byte MIDI progress bar (7-bit data byte). */
#define MIDIMON_UI_MIDI_VAL_MAX		127

/** @brief Number of tenths per whole BPM unit. */
#define MIDIMON_UI_BPM_TENTHS_PER_UNIT	10U

/** @brief Divisor converting scaled BPM (x100) to tenths of a BPM (x10). */
#define MIDIMON_UI_BPM_TENTH_DIV	(MIDI_CLOCK_BPM_SCALE / MIDIMON_UI_BPM_TENTHS_PER_UNIT)

/** @brief Half-up rounding offset when converting scaled BPM (x100) to tenths. */
#define MIDIMON_UI_BPM_TENTH_ROUND	(MIDIMON_UI_BPM_TENTH_DIV / 2U)

/** @brief Buffer length for the full header RT clock label text. */
#define MIDIMON_UI_CLOCK_TEXT_LEN	40U

/** @brief Buffer length for the formatted footer RAW hex text. */
#define MIDIMON_UI_RAW_TEXT_LEN		48U

/** @brief Buffer length for the formatted numeric 3rd-byte readout. */
#define MIDIMON_UI_VAL_TEXT_LEN		8U

/** @brief Placeholder text displayed when the 64-message FIFO is empty. */
#define MIDIMON_UI_EMPTY_MSG		"Waiting for MIDI messages on LPUART2 (31250 baud)..."

static uint32_t colour_for_msg_type(enum midimon_msg_type type)
{
	switch (type) {
	case MIDIMON_MSG_NOTE_ON:
		return MIDIMON_UI_COLOR_NOTE_ON;
	case MIDIMON_MSG_NOTE_OFF:
		return MIDIMON_UI_COLOR_NOTE_OFF;
	case MIDIMON_MSG_CONTROL_CHANGE:
		return MIDIMON_UI_COLOR_CC;
	case MIDIMON_MSG_CHANNEL_MODE:
		return MIDIMON_UI_COLOR_CHAN_MODE;
	case MIDIMON_MSG_PROGRAM_CHANGE:
		return MIDIMON_UI_COLOR_PROG_CHG;
	case MIDIMON_MSG_PITCH_WHEEL:
		return MIDIMON_UI_COLOR_PITCH_WHEEL;
	case MIDIMON_MSG_AFTERTOUCH:
		return MIDIMON_UI_COLOR_AFTERTOUCH;
	case MIDIMON_MSG_SYSTEM_COMMON:
		return MIDIMON_UI_COLOR_SYS_COMMON;
	case MIDIMON_MSG_SYSEX:
		return MIDIMON_UI_COLOR_SYSEX;
	case MIDIMON_MSG_REALTIME:
		return MIDIMON_UI_COLOR_REALTIME;
	case MIDIMON_MSG_ACTIVE_SENSING:
		return MIDIMON_UI_COLOR_ACTIVE_SENSE;
	default:
		return MIDIMON_UI_COLOR_GREEN;
	}
}

static void update_label_if_changed(lv_obj_t *label, const char *text)
{
	const char *current;

	if ((label == NULL) || (text == NULL)) {
		return;
	}

	current = lv_label_get_text(label);
	if ((current == NULL) || (strcmp(current, text) != 0)) {
		lv_label_set_text(label, text);
	}
}

static void set_obj_visible(lv_obj_t *obj, bool visible)
{
	bool hidden;

	if (obj == NULL) {
		return;
	}

	hidden = lv_obj_is_hidden(obj);
	if (visible && hidden) {
		lv_obj_set_hidden(obj, false);
	} else if ((!visible) && (!hidden)) {
		lv_obj_set_hidden(obj, true);
	}
}

static void style_header_button(lv_obj_t *btn, lv_obj_t *label, const char *text,
				int32_t width_px, int32_t x_ofs_px)
{
	lv_obj_set_size(btn, width_px, MIDIMON_UI_BTN_HEIGHT_PX);
	lv_obj_set_style_bg_color(btn, lv_color_hex(MIDIMON_UI_COLOR_BG), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(btn, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM), LV_PART_MAIN);
	lv_obj_set_style_border_width(btn, MIDIMON_UI_BTN_BORDER_PX, LV_PART_MAIN);
	lv_obj_set_style_radius(btn, MIDIMON_UI_BTN_RADIUS_PX, LV_PART_MAIN);
	lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(btn, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_color(btn, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DARK),
				  (lv_style_selector_t)LV_PART_MAIN |
				  (lv_style_selector_t)LV_STATE_PRESSED);
	lv_obj_set_style_border_color(btn, lv_color_hex(MIDIMON_UI_COLOR_GREEN),
				      (lv_style_selector_t)LV_PART_MAIN |
				      (lv_style_selector_t)LV_STATE_PRESSED);
	lv_obj_align(btn, LV_ALIGN_RIGHT_MID, x_ofs_px, 0);

	lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
	lv_obj_set_style_text_color(label, lv_color_hex(MIDIMON_UI_COLOR_GREEN), LV_PART_MAIN);
	lv_label_set_text(label, text);
	lv_obj_center(label);
}

static void apply_rt_filter_button_visual_locked(struct midimon_ui_ctx *ctx)
{
	if (ctx->filter_rt) {
		update_label_if_changed(ctx->rt_filter_btn_label, "RT: OFF");
		lv_obj_set_style_bg_color(ctx->rt_filter_btn,
					  lv_color_hex(MIDIMON_UI_COLOR_GREEN_DARK),
					  LV_PART_MAIN);
		lv_obj_set_style_border_color(ctx->rt_filter_btn,
					      lv_color_hex(MIDIMON_UI_COLOR_GREEN),
					      LV_PART_MAIN);
	} else {
		update_label_if_changed(ctx->rt_filter_btn_label, "RT: ON");
		lv_obj_set_style_bg_color(ctx->rt_filter_btn,
					  lv_color_hex(MIDIMON_UI_COLOR_BG),
					  LV_PART_MAIN);
		lv_obj_set_style_border_color(ctx->rt_filter_btn,
					      lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
					      LV_PART_MAIN);
	}
}

static void rt_filter_btn_event_cb(lv_event_t *e)
{
	struct midimon_ui_ctx *ctx = (struct midimon_ui_ctx *)lv_event_get_user_data(e);

	if (ctx == NULL) {
		return;
	}

	if (ctx->filter_rt) {
		ctx->filter_rt = false;
		LOG_INF("MIDI Realtime scroll filter disabled");
	} else {
		ctx->filter_rt = true;
		LOG_INF("MIDI Realtime scroll filter enabled");
	}

	apply_rt_filter_button_visual_locked(ctx);

	if (ctx->rt_filter_cb != NULL) {
		ctx->rt_filter_cb(ctx->filter_rt, ctx->rt_filter_user_data);
	}

	ctx->force_log_refresh = true;
}

static void apply_pause_button_visual_locked(struct midimon_ui_ctx *ctx)
{
	if (ctx->paused) {
		update_label_if_changed(ctx->pause_btn_label, "RESUME");
		lv_obj_set_style_bg_color(ctx->pause_btn,
					  lv_color_hex(MIDIMON_UI_COLOR_GREEN_DARK),
					  LV_PART_MAIN);
		lv_obj_set_style_border_color(ctx->pause_btn,
					      lv_color_hex(MIDIMON_UI_COLOR_GREEN),
					      LV_PART_MAIN);
	} else {
		update_label_if_changed(ctx->pause_btn_label, "PAUSE");
		lv_obj_set_style_bg_color(ctx->pause_btn,
					  lv_color_hex(MIDIMON_UI_COLOR_BG),
					  LV_PART_MAIN);
		lv_obj_set_style_border_color(ctx->pause_btn,
					      lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
					      LV_PART_MAIN);
	}
}

static void pause_btn_event_cb(lv_event_t *e)
{
	struct midimon_ui_ctx *ctx = (struct midimon_ui_ctx *)lv_event_get_user_data(e);

	if (ctx == NULL) {
		return;
	}

	if (ctx->paused) {
		ctx->paused = false;
		ctx->force_log_refresh = true;
		LOG_INF("MIDI monitor display resumed");
	} else {
		ctx->paused = true;
		LOG_INF("MIDI monitor display paused");
	}

	apply_pause_button_visual_locked(ctx);
}

static void clear_btn_event_cb(lv_event_t *e)
{
	struct midimon_ui_ctx *ctx = (struct midimon_ui_ctx *)lv_event_get_user_data(e);

	if (ctx == NULL) {
		return;
	}

	if (ctx->clear_cb != NULL) {
		ctx->clear_cb(ctx->clear_user_data);
	}

	ctx->force_log_refresh = true;
	LOG_INF("MIDI monitor FIFO cleared");
}

static uint32_t sbpm_to_tenths(uint16_t sbpm)
{
	return ((uint32_t)sbpm + MIDIMON_UI_BPM_TENTH_ROUND) / MIDIMON_UI_BPM_TENTH_DIV;
}

static void render_clock_locked(struct midimon_ui_ctx *ctx,
				const struct midimon_clock_status *status,
				int64_t now_ms)
{
	char header_text[MIDIMON_UI_CLOCK_TEXT_LEN];
	uint32_t colour;

	if (status->present) {
		colour = MIDIMON_UI_COLOR_GREEN;
		if (status->bpm_valid) {
			uint32_t bpm_tenths = sbpm_to_tenths(status->sbpm);
			uint32_t bpm_whole = bpm_tenths / MIDIMON_UI_BPM_TENTHS_PER_UNIT;
			uint32_t bpm_frac = bpm_tenths % MIDIMON_UI_BPM_TENTHS_PER_UNIT;

			(void)snprintf(header_text, sizeof(header_text),
				       "RT CLK  %03u.%01u BPM",
				       (unsigned int)bpm_whole,
				       (unsigned int)bpm_frac);
		} else {
			(void)snprintf(header_text, sizeof(header_text),
				       "RT CLK  SYNCING...");
		}
	} else {
		colour = MIDIMON_UI_COLOR_RED;
		(void)snprintf(header_text, sizeof(header_text),
			       "RT CLK  NO CLOCK");
	}

	lv_obj_set_style_bg_color(ctx->rt_clock_dot, lv_color_hex(colour), LV_PART_MAIN);
	lv_obj_set_style_text_color(ctx->rt_clock_label, lv_color_hex(colour), LV_PART_MAIN);
	update_label_if_changed(ctx->rt_clock_label, header_text);

	ctx->last_clock_status = *status;
	ctx->last_bpm_update_ms = now_ms;
	ctx->clock_rendered = true;
}

static void render_raw_locked(struct midimon_ui_ctx *ctx,
			      const struct midimon_last_raw *raw)
{
	char raw_text[MIDIMON_UI_RAW_TEXT_LEN];
	char val_text[MIDIMON_UI_VAL_TEXT_LEN];
	uint32_t colour;

	if (raw->valid) {
		colour = colour_for_msg_type(raw->type);
		(void)snprintf(raw_text, sizeof(raw_text), "RAW: %s", raw->raw_hex);
		lv_obj_set_style_text_color(ctx->raw_label, lv_color_hex(colour), LV_PART_MAIN);
		update_label_if_changed(ctx->raw_label, raw_text);

		if (raw->has_third_byte) {
			int32_t clamped = (int32_t)raw->third_byte;

			if (clamped > MIDIMON_UI_MIDI_VAL_MAX) {
				clamped = MIDIMON_UI_MIDI_VAL_MAX;
			}
			lv_obj_set_style_bg_color(ctx->val_bar, lv_color_hex(colour),
						  LV_PART_INDICATOR);
			lv_bar_set_value(ctx->val_bar, clamped, LV_ANIM_OFF);
			(void)snprintf(val_text, sizeof(val_text), "%03d", (int)clamped);
			lv_obj_set_style_text_color(ctx->val_label, lv_color_hex(colour),
						    LV_PART_MAIN);
			update_label_if_changed(ctx->val_label, val_text);
		} else {
			lv_bar_set_value(ctx->val_bar, MIDIMON_UI_MIDI_VAL_MIN, LV_ANIM_OFF);
			lv_obj_set_style_text_color(ctx->val_label,
						    lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
						    LV_PART_MAIN);
			update_label_if_changed(ctx->val_label, "---");
		}
	} else {
		lv_obj_set_style_text_color(ctx->raw_label,
					    lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
					    LV_PART_MAIN);
		update_label_if_changed(ctx->raw_label, "RAW: --");
		lv_bar_set_value(ctx->val_bar, MIDIMON_UI_MIDI_VAL_MIN, LV_ANIM_OFF);
		lv_obj_set_style_text_color(ctx->val_label,
					    lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
					    LV_PART_MAIN);
		update_label_if_changed(ctx->val_label, "---");
	}

	ctx->last_raw_revision = raw->revision;
	ctx->raw_rendered = true;
}

static void build_screen_locked(struct midimon_ui_ctx *ctx)
{
	struct midimon_clock_status initial_clock;
	struct midimon_last_raw initial_raw;
	size_t i;

	ctx->screen = lv_screen_active();
	lv_obj_set_style_bg_color(ctx->screen, lv_color_hex(MIDIMON_UI_COLOR_BG), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->screen, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_pad_all(ctx->screen, 0, LV_PART_MAIN);
	lv_obj_set_scrollable(ctx->screen, false);

	/* Fixed top status bar */
	ctx->header_panel = lv_obj_create(ctx->screen);
	lv_obj_set_size(ctx->header_panel, MIDIMON_UI_SCREEN_WIDTH, MIDIMON_UI_HEADER_HEIGHT_PX);
	lv_obj_set_pos(ctx->header_panel, 0, 0);
	lv_obj_set_style_bg_color(ctx->header_panel, lv_color_hex(MIDIMON_UI_COLOR_BG),
				  LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->header_panel, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(ctx->header_panel, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
				      LV_PART_MAIN);
	lv_obj_set_style_border_width(ctx->header_panel, MIDIMON_UI_BAR_BORDER_PX, LV_PART_MAIN);
	lv_obj_set_style_border_side(ctx->header_panel, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
	lv_obj_set_style_radius(ctx->header_panel, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(ctx->header_panel, 0, LV_PART_MAIN);
	lv_obj_set_scrollable(ctx->header_panel, false);

	ctx->rt_clock_dot = lv_obj_create(ctx->header_panel);
	lv_obj_set_size(ctx->rt_clock_dot, MIDIMON_UI_DOT_SIZE_PX, MIDIMON_UI_DOT_SIZE_PX);
	lv_obj_set_style_bg_color(ctx->rt_clock_dot, lv_color_hex(MIDIMON_UI_COLOR_RED),
				  LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->rt_clock_dot, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_width(ctx->rt_clock_dot, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(ctx->rt_clock_dot, MIDIMON_UI_DOT_RADIUS_PX, LV_PART_MAIN);
	lv_obj_set_style_pad_all(ctx->rt_clock_dot, 0, LV_PART_MAIN);
	lv_obj_set_scrollable(ctx->rt_clock_dot, false);
	lv_obj_align(ctx->rt_clock_dot, LV_ALIGN_LEFT_MID, MIDIMON_UI_DOT_X_OFS_PX, 0);

	ctx->rt_clock_label = lv_label_create(ctx->header_panel);
	lv_obj_set_style_text_font(ctx->rt_clock_label, &lv_font_montserrat_16, LV_PART_MAIN);
	lv_obj_align(ctx->rt_clock_label, LV_ALIGN_LEFT_MID, MIDIMON_UI_CLOCK_LBL_X_OFS_PX, 0);

	ctx->rt_filter_btn = lv_button_create(ctx->header_panel);
	ctx->rt_filter_btn_label = lv_label_create(ctx->rt_filter_btn);
	style_header_button(ctx->rt_filter_btn, ctx->rt_filter_btn_label, "RT: OFF",
			    MIDIMON_UI_RT_BTN_WIDTH_PX, MIDIMON_UI_RT_BTN_X_OFS_PX);
	lv_obj_add_event_cb(ctx->rt_filter_btn, rt_filter_btn_event_cb, LV_EVENT_CLICKED, ctx);
	apply_rt_filter_button_visual_locked(ctx);

	ctx->pause_btn = lv_button_create(ctx->header_panel);
	ctx->pause_btn_label = lv_label_create(ctx->pause_btn);
	style_header_button(ctx->pause_btn, ctx->pause_btn_label, "PAUSE",
			    MIDIMON_UI_PAUSE_BTN_WIDTH_PX, MIDIMON_UI_PAUSE_BTN_X_OFS_PX);
	lv_obj_add_event_cb(ctx->pause_btn, pause_btn_event_cb, LV_EVENT_CLICKED, ctx);

	ctx->clear_btn = lv_button_create(ctx->header_panel);
	ctx->clear_btn_label = lv_label_create(ctx->clear_btn);
	style_header_button(ctx->clear_btn, ctx->clear_btn_label, "CLEAR",
			    MIDIMON_UI_CLEAR_BTN_WIDTH_PX, MIDIMON_UI_CLEAR_BTN_X_OFS_PX);
	lv_obj_add_event_cb(ctx->clear_btn, clear_btn_event_cb, LV_EVENT_CLICKED, ctx);

	/* Scrollable flex-column viewport for up to 64 colour-coded rows */
	ctx->log_cont = lv_obj_create(ctx->screen);
	lv_obj_set_size(ctx->log_cont, MIDIMON_UI_SCREEN_WIDTH, MIDIMON_UI_LOG_HEIGHT_PX);
	lv_obj_set_pos(ctx->log_cont, 0, MIDIMON_UI_HEADER_HEIGHT_PX);
	lv_obj_set_style_bg_color(ctx->log_cont, lv_color_hex(MIDIMON_UI_COLOR_BG), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->log_cont, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_width(ctx->log_cont, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(ctx->log_cont, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_left(ctx->log_cont, MIDIMON_UI_LOG_PAD_X_PX, LV_PART_MAIN);
	lv_obj_set_style_pad_right(ctx->log_cont, MIDIMON_UI_LOG_PAD_X_PX, LV_PART_MAIN);
	lv_obj_set_style_pad_top(ctx->log_cont, MIDIMON_UI_LOG_PAD_Y_PX, LV_PART_MAIN);
	lv_obj_set_style_pad_bottom(ctx->log_cont, MIDIMON_UI_LOG_PAD_Y_PX, LV_PART_MAIN);
	lv_obj_set_style_pad_row(ctx->log_cont, MIDIMON_UI_LOG_ROW_GAP_PX, LV_PART_MAIN);
	lv_obj_set_style_bg_color(ctx->log_cont, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
				  LV_PART_SCROLLBAR);
	lv_obj_set_flex_flow(ctx->log_cont, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scroll_dir(ctx->log_cont, LV_DIR_VER);

	ctx->empty_label = lv_label_create(ctx->log_cont);
	lv_obj_set_width(ctx->empty_label, LV_PCT(100));
	lv_obj_set_style_text_font(ctx->empty_label, &lv_font_montserrat_14, LV_PART_MAIN);
	lv_obj_set_style_text_color(ctx->empty_label, lv_color_hex(MIDIMON_UI_COLOR_GREEN),
				    LV_PART_MAIN);
	lv_label_set_long_mode(ctx->empty_label, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(ctx->empty_label, MIDIMON_UI_EMPTY_MSG);

	for (i = 0U; i < MIDIMON_FIFO_CAPACITY; i++) {
		lv_obj_t *row = lv_label_create(ctx->log_cont);

		lv_obj_set_width(row, LV_PCT(100));
		lv_obj_set_style_text_font(row, &lv_font_montserrat_14, LV_PART_MAIN);
		lv_obj_set_style_text_color(row, lv_color_hex(MIDIMON_UI_COLOR_GREEN),
					    LV_PART_MAIN);
		lv_label_set_long_mode(row, LV_LABEL_LONG_MODE_WRAP);
		lv_label_set_text(row, "");
		lv_obj_set_hidden(row, true);
		ctx->row_labels[i] = row;
		ctx->row_colour_valid[i] = false;
	}

	/* Fixed bottom footer panel: last RAW hex + 3rd-byte (0..127) progress bar */
	ctx->footer_panel = lv_obj_create(ctx->screen);
	lv_obj_set_size(ctx->footer_panel, MIDIMON_UI_SCREEN_WIDTH, MIDIMON_UI_FOOTER_HEIGHT_PX);
	lv_obj_set_pos(ctx->footer_panel, 0, MIDIMON_UI_FOOTER_Y_PX);
	lv_obj_set_style_bg_color(ctx->footer_panel, lv_color_hex(MIDIMON_UI_COLOR_BG),
				  LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->footer_panel, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(ctx->footer_panel, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
				      LV_PART_MAIN);
	lv_obj_set_style_border_width(ctx->footer_panel, MIDIMON_UI_BAR_BORDER_PX, LV_PART_MAIN);
	lv_obj_set_style_border_side(ctx->footer_panel, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
	lv_obj_set_style_radius(ctx->footer_panel, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(ctx->footer_panel, 0, LV_PART_MAIN);
	lv_obj_set_scrollable(ctx->footer_panel, false);

	ctx->raw_label = lv_label_create(ctx->footer_panel);
	lv_obj_set_width(ctx->raw_label, MIDIMON_UI_RAW_LBL_WIDTH_PX);
	lv_obj_set_style_text_font(ctx->raw_label, &lv_font_montserrat_16, LV_PART_MAIN);
	lv_label_set_long_mode(ctx->raw_label, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_align(ctx->raw_label, LV_ALIGN_LEFT_MID, MIDIMON_UI_RAW_LBL_X_OFS_PX, 0);

	ctx->val_bar = lv_bar_create(ctx->footer_panel);
	lv_bar_set_range(ctx->val_bar, MIDIMON_UI_MIDI_VAL_MIN, MIDIMON_UI_MIDI_VAL_MAX);
	lv_obj_set_size(ctx->val_bar, MIDIMON_UI_VAL_BAR_WIDTH_PX, MIDIMON_UI_VAL_BAR_HEIGHT_PX);
	lv_obj_set_style_bg_color(ctx->val_bar, lv_color_hex(MIDIMON_UI_COLOR_BG), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(ctx->val_bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(ctx->val_bar, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
				      LV_PART_MAIN);
	lv_obj_set_style_border_width(ctx->val_bar, MIDIMON_UI_BAR_BORDER_PX, LV_PART_MAIN);
	lv_obj_set_style_radius(ctx->val_bar, MIDIMON_UI_VAL_BAR_RADIUS_PX, LV_PART_MAIN);
	lv_obj_set_style_bg_color(ctx->val_bar, lv_color_hex(MIDIMON_UI_COLOR_GREEN),
				  LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(ctx->val_bar, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_obj_set_style_radius(ctx->val_bar, MIDIMON_UI_VAL_IND_RADIUS_PX, LV_PART_INDICATOR);
	lv_obj_align(ctx->val_bar, LV_ALIGN_RIGHT_MID, MIDIMON_UI_VAL_BAR_X_OFS_PX, 0);

	ctx->val_label = lv_label_create(ctx->footer_panel);
	lv_obj_set_width(ctx->val_label, MIDIMON_UI_VAL_LBL_WIDTH_PX);
	lv_obj_set_style_text_font(ctx->val_label, &lv_font_montserrat_14, LV_PART_MAIN);
	lv_obj_set_style_text_align(ctx->val_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
	lv_obj_align(ctx->val_label, LV_ALIGN_RIGHT_MID, MIDIMON_UI_VAL_LBL_X_OFS_PX, 0);

	memset(&initial_clock, 0, sizeof(initial_clock));
	render_clock_locked(ctx, &initial_clock, k_uptime_get());

	memset(&initial_raw, 0, sizeof(initial_raw));
	render_raw_locked(ctx, &initial_raw);
}

int midimon_ui_init(struct midimon_ui_ctx *ctx,
		    midimon_ui_clear_cb_t clear_cb,
		    void *clear_user_data,
		    midimon_ui_rt_filter_cb_t rt_filter_cb,
		    void *rt_filter_user_data)
{
	int ret;

	if (ctx == NULL) {
		return -EINVAL;
	}

	memset(ctx, 0, sizeof(*ctx));
	ctx->clear_cb = clear_cb;
	ctx->clear_user_data = clear_user_data;
	ctx->rt_filter_cb = rt_filter_cb;
	ctx->rt_filter_user_data = rt_filter_user_data;
	ctx->filter_rt = true;

	ctx->display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	if (!device_is_ready(ctx->display_dev)) {
		LOG_ERR("Display device not ready");
		return -ENODEV;
	}

	lvgl_lock();
	build_screen_locked(ctx);
#ifndef CONFIG_LV_Z_RUN_LVGL_ON_WORKQUEUE
	lv_timer_handler();
#endif
	lvgl_unlock();

	ret = display_blanking_off(ctx->display_dev);
	if ((ret < 0) && (ret != -ENOSYS)) {
		LOG_ERR("Failed to disable display blanking (err %d)", ret);
		return ret;
	}

	return 0;
}

void midimon_ui_update_clock(struct midimon_ui_ctx *ctx,
			     const struct midimon_clock_status *status)
{
	int64_t now_ms;
	bool state_transition;
	bool bpm_changed;
	bool refresh_due;

	if ((ctx == NULL) || (status == NULL)) {
		return;
	}

	now_ms = k_uptime_get();

	lvgl_lock();
	state_transition = (!ctx->clock_rendered) ||
			   (ctx->last_clock_status.present != status->present) ||
			   (ctx->last_clock_status.bpm_valid != status->bpm_valid);
	bpm_changed = status->present && status->bpm_valid &&
		      (sbpm_to_tenths(ctx->last_clock_status.sbpm) !=
		       sbpm_to_tenths(status->sbpm));
	refresh_due = (now_ms - ctx->last_bpm_update_ms) >= (int64_t)MIDIMON_UI_BPM_REFRESH_MS;

	if (state_transition || (bpm_changed && refresh_due)) {
		render_clock_locked(ctx, status, now_ms);
	}
	lvgl_unlock();
}

void midimon_ui_update_raw(struct midimon_ui_ctx *ctx,
			   const struct midimon_last_raw *raw)
{
	if ((ctx == NULL) || (raw == NULL)) {
		return;
	}

	lvgl_lock();
	if ((!ctx->raw_rendered) || (ctx->last_raw_revision != raw->revision)) {
		render_raw_locked(ctx, raw);
	}
	lvgl_unlock();
}

bool midimon_ui_needs_log_refresh(struct midimon_ui_ctx *ctx,
				  uint32_t current_revision)
{
	bool needed;

	if (ctx == NULL) {
		return false;
	}

	lvgl_lock();
	if (ctx->force_log_refresh) {
		needed = true;
	} else if ((!ctx->paused) && (current_revision != ctx->last_rendered_revision)) {
		needed = true;
	} else {
		needed = false;
	}
	lvgl_unlock();

	return needed;
}

static bool is_rt_entry_type(enum midimon_msg_type type)
{
	if ((type == MIDIMON_MSG_REALTIME) || (type == MIDIMON_MSG_ACTIVE_SENSING)) {
		return true;
	}

	return false;
}

void midimon_ui_update_messages(struct midimon_ui_ctx *ctx,
				const struct midimon_fifo_snapshot *snapshot)
{
	size_t i;
	size_t row_idx = 0U;
	int32_t scroll_bottom;

	if ((ctx == NULL) || (snapshot == NULL)) {
		return;
	}

	lvgl_lock();

	for (i = 0U; i < snapshot->count; i++) {
		const struct midimon_fifo_entry *entry = &snapshot->entries[i];
		lv_obj_t *row;

		if (ctx->filter_rt && is_rt_entry_type(entry->type)) {
			continue;
		}

		row = ctx->row_labels[row_idx];
		if ((!ctx->row_colour_valid[row_idx]) ||
		    (ctx->row_types[row_idx] != entry->type)) {
			uint32_t colour = colour_for_msg_type(entry->type);

			lv_obj_set_style_text_color(row, lv_color_hex(colour), LV_PART_MAIN);
			ctx->row_types[row_idx] = entry->type;
			ctx->row_colour_valid[row_idx] = true;
		}
		update_label_if_changed(row, entry->text);
		set_obj_visible(row, true);
		row_idx++;
	}

	for (i = row_idx; i < MIDIMON_FIFO_CAPACITY; i++) {
		set_obj_visible(ctx->row_labels[i], false);
	}

	if (row_idx == 0U) {
		set_obj_visible(ctx->empty_label, true);
		lv_obj_update_layout(ctx->log_cont);
		lv_obj_scroll_to_y(ctx->log_cont, 0, LV_ANIM_OFF);
	} else {
		set_obj_visible(ctx->empty_label, false);
	}

	ctx->last_rendered_revision = snapshot->revision;
	ctx->force_log_refresh = false;

	if ((!ctx->paused) && (row_idx > 0U)) {
		lv_obj_update_layout(ctx->log_cont);
		scroll_bottom = lv_obj_get_scroll_bottom(ctx->log_cont);
		if (scroll_bottom != 0) {
			int32_t target_y = lv_obj_get_scroll_y(ctx->log_cont) + scroll_bottom;

			if (target_y < 0) {
				target_y = 0;
			}
			lv_obj_scroll_to_y(ctx->log_cont, target_y, LV_ANIM_OFF);
		}
	}

	lvgl_unlock();
}

uint32_t midimon_ui_process(void)
{
#ifndef CONFIG_LV_Z_RUN_LVGL_ON_WORKQUEUE
	uint32_t sleep_ms;

	lvgl_lock();
	sleep_ms = lv_timer_handler();
	lvgl_unlock();

	return sleep_ms;
#else
	return MIDIMON_UI_WORKQUEUE_SLEEP_MS;
#endif
}
