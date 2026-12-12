/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file main.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-05
 * @brief MIDI 1.0 monitor application for NXP FRDM boards with LCD-PAR-S035
 *        using the Zephyr MIDI device driver API (UMP).
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "midimon_fifo.h"
#include "midimon_midi.h"
#include "midimon_ui.h"

LOG_MODULE_REGISTER(app_midimon, CONFIG_LOG_DEFAULT_LEVEL);

/** @brief Maximum main loop sleep duration in milliseconds for responsive UI updates. */
#define APP_UI_MAX_SLEEP_MS	40U

/** @brief Minimum main loop sleep duration in milliseconds to avoid busy waiting. */
#define APP_UI_MIN_SLEEP_MS	1U

/**
 * @brief Encapsulated application context combining FIFO, MIDI receiver, and UI.
 */
struct midimon_app_ctx {
	struct midimon_fifo fifo;
	struct midimon_midi_ctx midi_ctx;
	struct midimon_ui_ctx ui_ctx;
};

static void on_ui_clear_requested(void *user_data)
{
	struct midimon_app_ctx *ctx = (struct midimon_app_ctx *)user_data;

	if (ctx == NULL) {
		return;
	}

	midimon_fifo_clear(&ctx->fifo);
	midimon_midi_clear_last_raw(&ctx->midi_ctx);
}

static void on_ui_rt_filter_changed(bool filter_rt, void *user_data)
{
	struct midimon_app_ctx *ctx = (struct midimon_app_ctx *)user_data;

	if (ctx == NULL) {
		return;
	}

	midimon_midi_set_rt_filter(&ctx->midi_ctx, filter_rt);
}

int main(void)
{
	static struct midimon_app_ctx app_ctx;
	static struct midimon_fifo_snapshot fifo_snapshot;
	const struct device *midi_dev;
	const struct device *clock_meas_dev;
	struct midimon_clock_status clock_status;
	struct midimon_last_raw last_raw;
	uint32_t current_rev;
	uint32_t sleep_ms;
	int ret;

	memset(&app_ctx, 0, sizeof(app_ctx));

	ret = midimon_fifo_init(&app_ctx.fifo);
	if (ret < 0) {
		LOG_ERR("FIFO initialisation failed (err %d)", ret);
		return ret;
	}

	midi_dev = DEVICE_DT_GET(DT_NODELABEL(midi0));
	clock_meas_dev = DEVICE_DT_GET(DT_NODELABEL(midi_clock_meas_0));

	ret = midimon_midi_init(&app_ctx.midi_ctx,
				midi_dev,
				clock_meas_dev,
				&app_ctx.fifo);
	if (ret < 0) {
		LOG_ERR("MIDI subsystem initialisation failed (err %d)", ret);
		return ret;
	}

	ret = midimon_ui_init(&app_ctx.ui_ctx,
			      on_ui_clear_requested,
			      &app_ctx,
			      on_ui_rt_filter_changed,
			      &app_ctx);
	if (ret < 0) {
		LOG_ERR("MIDI monitor UI initialisation failed (err %d)", ret);
		return ret;
	}

	LOG_INF("MIDI 1.0 monitor (UMP) running on %s (31250 baud)", midi_dev->name);

	while (true) {
		midimon_midi_get_clock_status(&app_ctx.midi_ctx, &clock_status);
		midimon_ui_update_clock(&app_ctx.ui_ctx, &clock_status);

		midimon_midi_get_last_raw(&app_ctx.midi_ctx, &last_raw);
		midimon_ui_update_raw(&app_ctx.ui_ctx, &last_raw);

		current_rev = midimon_fifo_get_revision(&app_ctx.fifo);
		if (midimon_ui_needs_log_refresh(&app_ctx.ui_ctx, current_rev)) {
			ret = midimon_fifo_snapshot(&app_ctx.fifo, &fifo_snapshot);
			if (ret == 0) {
				midimon_ui_update_messages(&app_ctx.ui_ctx, &fifo_snapshot);
			}
		}

		sleep_ms = midimon_ui_process();
		if (sleep_ms > APP_UI_MAX_SLEEP_MS) {
			sleep_ms = APP_UI_MAX_SLEEP_MS;
		}
		if (sleep_ms < APP_UI_MIN_SLEEP_MS) {
			sleep_ms = APP_UI_MIN_SLEEP_MS;
		}

		k_msleep(sleep_ms);
	}

	return 0;
}
