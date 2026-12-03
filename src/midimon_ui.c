/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_ui.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief LVGL MIDI monitor screen implementation (black background, green text).
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <lvgl.h>
#include <lvgl_zephyr.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/midi/midi1.h>
#include <zephyr/logging/log.h>

#include "midimon_ui.h"

LOG_MODULE_REGISTER(midimon_ui, CONFIG_LOG_DEFAULT_LEVEL);

/** @brief Background colour (pure black, 24-bit RGB). */
#define MIDIMON_UI_COLOR_BG		0x000000U

/** @brief Primary monitor text and active RT clock colour (green, 24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN		0x00FF00U

/** @brief Muted green colour for borders and scrollbar (24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN_DIM	0x008000U

/** @brief Dark green fill for active/pressed buttons (24-bit RGB). */
#define MIDIMON_UI_COLOR_GREEN_DARK	0x003800U

/** @brief Absent RT clock indicator colour (red, 24-bit RGB). */
#define MIDIMON_UI_COLOR_RED		0xFF2020U

/** @brief Fixed top header bar height in pixels. */
#define MIDIMON_UI_HEADER_HEIGHT_PX	44

/** @brief Divider border thickness along the bottom edge of the header in pixels. */
#define MIDIMON_UI_HEADER_BORDER_PX	1

/** @brief Scrollable message viewport height in pixels. */
#define MIDIMON_UI_LOG_HEIGHT_PX	(MIDIMON_UI_SCREEN_HEIGHT - MIDIMON_UI_HEADER_HEIGHT_PX)

/** @brief Horizontal padding inside the message viewport in pixels. */
#define MIDIMON_UI_LOG_PAD_X_PX		8

/** @brief Vertical padding inside the message viewport in pixels. */
#define MIDIMON_UI_LOG_PAD_Y_PX		6

/** @brief Line spacing in pixels between message rows. */
#define MIDIMON_UI_LOG_LINE_SPACE_PX	3

/** @brief Diameter of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_SIZE_PX		12

/** @brief Corner radius of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_RADIUS_PX	6

/** @brief Horizontal offset of the RT clock indicator dot in pixels. */
#define MIDIMON_UI_DOT_X_OFS_PX		10

/** @brief Horizontal offset of the RT clock status text in pixels. */
#define MIDIMON_UI_CLOCK_LBL_X_OFS_PX	28

/** @brief Width of the CLEAR touch button in pixels. */
#define MIDIMON_UI_CLEAR_BTN_WIDTH_PX	76

/** @brief Width of the PAUSE/RESUME touch button in pixels. */
#define MIDIMON_UI_PAUSE_BTN_WIDTH_PX	86

/** @brief Height of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_HEIGHT_PX	32

/** @brief Border width of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_BORDER_PX	1

/** @brief Corner radius of header touch buttons in pixels. */
#define MIDIMON_UI_BTN_RADIUS_PX	4

/** @brief Right margin of the CLEAR button in pixels. */
#define MIDIMON_UI_CLEAR_BTN_X_OFS_PX	(-8)

/** @brief Horizontal offset of the PAUSE button from the right edge in pixels. */
#define MIDIMON_UI_PAUSE_BTN_X_OFS_PX	(-92)

/** @brief Buffer length for the formatted BPM number (e.g. "120.00"). */
#define MIDIMON_UI_BPM_STR_LEN		16U

/** @brief Buffer length for the full header RT clock label text. */
#define MIDIMON_UI_CLOCK_TEXT_LEN	40U

/** @brief Placeholder text displayed when the 32-message FIFO is empty. */
#define MIDIMON_UI_EMPTY_MSG		"Waiting for MIDI messages on LPUART2 (31250 baud)..."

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

static void render_clock_locked(struct midimon_ui_ctx *ctx,
				const struct midimon_clock_status *status)
{
	char bpm_str[MIDIMON_UI_BPM_STR_LEN];
	char header_text[MIDIMON_UI_CLOCK_TEXT_LEN];
	uint32_t colour;

	if (status->present) {
		colour = MIDIMON_UI_COLOR_GREEN;
		if (status->bpm_valid) {
			(void)sbpm_to_str(status->sbpm, bpm_str, sizeof(bpm_str));
			(void)snprintf(header_text, sizeof(header_text),
				       "RT CLOCK RX  %s BPM", bpm_str);
		} else {
			(void)snprintf(header_text, sizeof(header_text),
				       "RT CLOCK RX  SYNCING...");
		}
	} else {
		colour = MIDIMON_UI_COLOR_RED;
		(void)snprintf(header_text, sizeof(header_text),
			       "RT CLOCK RX  NO CLOCK");
	}

	lv_obj_set_style_bg_color(ctx->rt_clock_dot, lv_color_hex(colour), LV_PART_MAIN);
	lv_obj_set_style_text_color(ctx->rt_clock_label, lv_color_hex(colour), LV_PART_MAIN);
	update_label_if_changed(ctx->rt_clock_label, header_text);

	ctx->last_clock_status = *status;
	ctx->clock_rendered = true;
}

static void build_screen_locked(struct midimon_ui_ctx *ctx)
{
	struct midimon_clock_status initial_clock;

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
	lv_obj_set_style_border_width(ctx->header_panel, MIDIMON_UI_HEADER_BORDER_PX, LV_PART_MAIN);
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

	/* Scrollable green-on-black message viewport */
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
	lv_obj_set_style_bg_color(ctx->log_cont, lv_color_hex(MIDIMON_UI_COLOR_GREEN_DIM),
				  LV_PART_SCROLLBAR);
	lv_obj_set_scroll_dir(ctx->log_cont, LV_DIR_VER);

	ctx->log_label = lv_label_create(ctx->log_cont);
	lv_obj_set_width(ctx->log_label, LV_PCT(100));
	lv_obj_set_style_text_font(ctx->log_label, &lv_font_montserrat_14, LV_PART_MAIN);
	lv_obj_set_style_text_color(ctx->log_label, lv_color_hex(MIDIMON_UI_COLOR_GREEN),
				    LV_PART_MAIN);
	lv_obj_set_style_text_line_space(ctx->log_label, MIDIMON_UI_LOG_LINE_SPACE_PX,
					 LV_PART_MAIN);
	lv_label_set_long_mode(ctx->log_label, LV_LABEL_LONG_MODE_WRAP);
	lv_label_set_text(ctx->log_label, MIDIMON_UI_EMPTY_MSG);

	memset(&initial_clock, 0, sizeof(initial_clock));
	render_clock_locked(ctx, &initial_clock);
}

int midimon_ui_init(struct midimon_ui_ctx *ctx,
		    midimon_ui_clear_cb_t clear_cb,
		    void *clear_user_data)
{
	int ret;

	if (ctx == NULL) {
		return -EINVAL;
	}

	memset(ctx, 0, sizeof(*ctx));
	ctx->clear_cb = clear_cb;
	ctx->clear_user_data = clear_user_data;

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
	bool unchanged;

	if ((ctx == NULL) || (status == NULL)) {
		return;
	}

	lvgl_lock();
	unchanged = ctx->clock_rendered &&
		    (ctx->last_clock_status.present == status->present) &&
		    (ctx->last_clock_status.bpm_valid == status->bpm_valid) &&
		    (ctx->last_clock_status.sbpm == status->sbpm);
	if (!unchanged) {
		render_clock_locked(ctx, status);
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

void midimon_ui_update_messages(struct midimon_ui_ctx *ctx,
				const struct midimon_fifo_snapshot *snapshot)
{
	size_t offset = 0U;
	size_t i;
	int written;
	int32_t scroll_bottom;

	if ((ctx == NULL) || (snapshot == NULL)) {
		return;
	}

	lvgl_lock();

	if (snapshot->count == 0U) {
		(void)snprintf(ctx->log_buf, sizeof(ctx->log_buf), "%s", MIDIMON_UI_EMPTY_MSG);
	} else {
		ctx->log_buf[0] = '\0';
		for (i = 0U; (i < snapshot->count) && (offset < sizeof(ctx->log_buf)); i++) {
			if (i > 0U) {
				written = snprintf(&ctx->log_buf[offset],
						   sizeof(ctx->log_buf) - offset,
						   "\n%s", snapshot->entries[i].text);
			} else {
				written = snprintf(&ctx->log_buf[offset],
						   sizeof(ctx->log_buf) - offset,
						   "%s", snapshot->entries[i].text);
			}

			if (written < 0) {
				break;
			}
			offset += (size_t)written;
		}
	}

	lv_label_set_text(ctx->log_label, ctx->log_buf);
	ctx->last_rendered_revision = snapshot->revision;
	ctx->force_log_refresh = false;

	if (!ctx->paused) {
		lv_obj_update_layout(ctx->log_cont);
		scroll_bottom = lv_obj_get_scroll_bottom(ctx->log_cont);
		if (scroll_bottom > 0) {
			lv_obj_scroll_to_y(ctx->log_cont,
					   lv_obj_get_scroll_y(ctx->log_cont) + scroll_bottom,
					   LV_ANIM_OFF);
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
