/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_ui.h
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-05
 * @brief LVGL MIDI monitor user interface for LCD-PAR-S035 (480x320).
 */

#ifndef MIDIMON_UI_H_
#define MIDIMON_UI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <lvgl.h>
#include <zephyr/device.h>

#include "midimon_fifo.h"
#include "midimon_midi.h"

/** @brief Display horizontal resolution in pixels (LCD-PAR-S035 landscape). */
#define MIDIMON_UI_SCREEN_WIDTH		480

/** @brief Display vertical resolution in pixels (LCD-PAR-S035 landscape). */
#define MIDIMON_UI_SCREEN_HEIGHT	320

/** @brief Default sleep interval in milliseconds when LVGL runs on a workqueue. */
#define MIDIMON_UI_WORKQUEUE_SLEEP_MS	50U

/** @brief Minimum interval in milliseconds between steady-state BPM text redraws. */
#define MIDIMON_UI_BPM_REFRESH_MS	500U

/**
 * @brief Callback invoked when the user taps the CLEAR button on the touch screen.
 *
 * @param user_data Opaque caller context pointer registered in midimon_ui_init().
 */
typedef void (*midimon_ui_clear_cb_t)(void *user_data);

/**
 * @brief Callback invoked when the user toggles the Realtime filter touch button.
 *
 * @param filter_rt True when Realtime and Active Sensing messages should be filtered.
 * @param user_data Opaque caller context pointer registered in midimon_ui_init().
 */
typedef void (*midimon_ui_rt_filter_cb_t)(bool filter_rt, void *user_data);

/**
 * @brief Encapsulated LVGL state and widget handles for the MIDI monitor screen.
 */
struct midimon_ui_ctx {
	/** @brief Zephyr display device handle. */
	const struct device *display_dev;
	/** @brief Active LVGL root screen object. */
	lv_obj_t *screen;
	/** @brief Fixed top status bar container. */
	lv_obj_t *header_panel;
	/** @brief Coloured indicator dot showing RT clock presence (RED or GREEN). */
	lv_obj_t *rt_clock_dot;
	/** @brief Label showing "RT CLK" status and calculated BPM. */
	lv_obj_t *rt_clock_label;
	/** @brief Touch button toggling Realtime and Active Sensing log filtering. */
	lv_obj_t *rt_filter_btn;
	/** @brief Label inside the Realtime filter button. */
	lv_obj_t *rt_filter_btn_label;
	/** @brief Touch button toggling message viewport pause/resume. */
	lv_obj_t *pause_btn;
	/** @brief Label inside the pause/resume button. */
	lv_obj_t *pause_btn_label;
	/** @brief Touch button clearing the 64-message FIFO, viewport, and footer. */
	lv_obj_t *clear_btn;
	/** @brief Label inside the clear button. */
	lv_obj_t *clear_btn_label;
	/** @brief Vertically scrollable flex container for the 64-message log viewport. */
	lv_obj_t *log_cont;
	/** @brief Placeholder label shown when the 64-message FIFO is empty. */
	lv_obj_t *empty_label;
	/** @brief Pre-allocated per-message labels for colour-coded FIFO rendering. */
	lv_obj_t *row_labels[MIDIMON_FIFO_CAPACITY];
	/** @brief Last rendered message type per row to avoid redundant style updates. */
	enum midimon_msg_type row_types[MIDIMON_FIFO_CAPACITY];
	/** @brief Flags indicating whether @ref row_types holds a valid colour state. */
	bool row_colour_valid[MIDIMON_FIFO_CAPACITY];
	/** @brief Fixed bottom footer panel showing RAW hex and 3rd-byte bar. */
	lv_obj_t *footer_panel;
	/** @brief Label showing the last non-clock RAW MIDI message in hexadecimal. */
	lv_obj_t *raw_label;
	/** @brief Progress bar (0..127) displaying the 3rd byte of 3-byte MIDI messages. */
	lv_obj_t *val_bar;
	/** @brief Numeric value readout (000..127 or "---") beside @ref val_bar. */
	lv_obj_t *val_label;
	/** @brief Callback invoked when the CLEAR button is clicked. */
	midimon_ui_clear_cb_t clear_cb;
	/** @brief Opaque user data passed to @ref clear_cb. */
	void *clear_user_data;
	/** @brief Callback invoked when the Realtime filter button is toggled. */
	midimon_ui_rt_filter_cb_t rt_filter_cb;
	/** @brief Opaque user data passed to @ref rt_filter_cb. */
	void *rt_filter_user_data;
	/** @brief True when Realtime and Active Sensing messages are filtered from the viewport. */
	bool filter_rt;
	/** @brief True when automatic viewport updates are paused by the user. */
	bool paused;
	/** @brief True when a resume or clear event requires an immediate redraw. */
	bool force_log_refresh;
	/** @brief True once the RT clock header has been rendered at least once. */
	bool clock_rendered;
	/** @brief Last rendered RT clock status used to avoid redundant LVGL updates. */
	struct midimon_clock_status last_clock_status;
	/** @brief Uptime in milliseconds of the last rendered BPM numeric value. */
	int64_t last_bpm_update_ms;
	/** @brief True once the bottom RAW footer has been rendered at least once. */
	bool raw_rendered;
	/** @brief Last RAW revision rendered into @ref footer_panel. */
	uint32_t last_raw_revision;
	/** @brief Last FIFO revision rendered into @ref row_labels. */
	uint32_t last_rendered_revision;
};

/**
 * @brief Initialise the display device and build the MIDI monitor LVGL screen.
 *
 * @param ctx Pointer to the UI context to initialise.
 * @param clear_cb Optional callback invoked when the CLEAR touch button is pressed.
 * @param clear_user_data Opaque user data passed to @p clear_cb.
 * @param rt_filter_cb Optional callback invoked when the Realtime filter button is toggled.
 * @param rt_filter_user_data Opaque user data passed to @p rt_filter_cb.
 * @return 0 on success, -EINVAL if @p ctx is NULL, -ENODEV if the display is
 *         not ready, or a negative errno from display_blanking_off().
 */
int midimon_ui_init(struct midimon_ui_ctx *ctx,
		    midimon_ui_clear_cb_t clear_cb,
		    void *clear_user_data,
		    midimon_ui_rt_filter_cb_t rt_filter_cb,
		    void *rt_filter_user_data);

/**
 * @brief Update the RT CLOCK RX indicator and BPM readout in the header bar.
 *
 * Displays GREEN text and indicator dot when RT clock is present, and RED when
 * no RT clock is present. Presence and sync state changes take effect
 * immediately; steady-state numeric BPM updates are throttled to
 * MIDIMON_UI_BPM_REFRESH_MS.
 *
 * @param ctx Pointer to the initialised UI context.
 * @param status Pointer to the current RT clock status snapshot.
 */
void midimon_ui_update_clock(struct midimon_ui_ctx *ctx,
			     const struct midimon_clock_status *status);

/**
 * @brief Update the bottom footer with the last non-clock RAW hex bytes and 3rd-byte bar.
 *
 * Skips LVGL work when @p raw->revision matches the last rendered revision.
 *
 * @param ctx Pointer to the initialised UI context.
 * @param raw Pointer to the latest non-clock RAW MIDI message snapshot.
 */
void midimon_ui_update_raw(struct midimon_ui_ctx *ctx,
			   const struct midimon_last_raw *raw);

/**
 * @brief Determine whether the message viewport should be refreshed from the FIFO.
 *
 * @param ctx Pointer to the initialised UI context.
 * @param current_revision Current monotonic revision reported by the FIFO.
 * @return True if the viewport should be redrawn, false otherwise.
 */
bool midimon_ui_needs_log_refresh(struct midimon_ui_ctx *ctx,
				  uint32_t current_revision);

/**
 * @brief Render the 64-message FIFO snapshot into the scrollable colour-coded viewport.
 *
 * Automatically scrolls to the newest message at the bottom unless the viewport
 * is currently paused.
 *
 * @param ctx Pointer to the initialised UI context.
 * @param snapshot Chronological snapshot of the FIFO contents.
 */
void midimon_ui_update_messages(struct midimon_ui_ctx *ctx,
				const struct midimon_fifo_snapshot *snapshot);

/**
 * @brief Run one iteration of LVGL's timer and input handler.
 *
 * @return Suggested sleep duration in milliseconds before the next call.
 */
uint32_t midimon_ui_process(void);

#endif /* MIDIMON_UI_H_ */
