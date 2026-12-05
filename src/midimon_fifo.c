/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_fifo.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief Thread-safe fixed-capacity 64-message FIFO backed by Zephyr ring_buf.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/toolchain.h>

#include "midimon_fifo.h"

BUILD_ASSERT(MIDIMON_FIFO_STORAGE_BYTES <= RING_BUFFER_MAX_SIZE,
	     "MIDIMON_FIFO_STORAGE_BYTES exceeds RING_BUFFER_MAX_SIZE");

int midimon_fifo_init(struct midimon_fifo *fifo)
{
	if (fifo == NULL) {
		return -EINVAL;
	}

	memset(fifo, 0, sizeof(*fifo));
	k_mutex_init(&fifo->lock);
	ring_buf_init(&fifo->rb, sizeof(fifo->storage), fifo->storage);

	return 0;
}

int midimon_fifo_push(struct midimon_fifo *fifo,
		      enum midimon_msg_type type,
		      const char *text)
{
	struct midimon_fifo_entry entry;
	uint32_t written;

	if ((fifo == NULL) || (text == NULL)) {
		return -EINVAL;
	}

	memset(&entry, 0, sizeof(entry));
	entry.type = type;
	(void)snprintf(entry.text, sizeof(entry.text), "%s", text);

	k_mutex_lock(&fifo->lock, K_FOREVER);

	if (ring_buf_space_get(&fifo->rb) < sizeof(entry)) {
		ring_buf_consume(&fifo->rb, sizeof(entry));
	}

	written = ring_buf_put(&fifo->rb, (const uint8_t *)&entry, sizeof(entry));
	if (written != sizeof(entry)) {
		k_mutex_unlock(&fifo->lock);
		return -ENOSPC;
	}

	fifo->revision++;

	k_mutex_unlock(&fifo->lock);

	return 0;
}

void midimon_fifo_clear(struct midimon_fifo *fifo)
{
	if (fifo == NULL) {
		return;
	}

	k_mutex_lock(&fifo->lock, K_FOREVER);
	ring_buf_reset(&fifo->rb);
	fifo->revision++;
	k_mutex_unlock(&fifo->lock);
}

uint32_t midimon_fifo_get_revision(struct midimon_fifo *fifo)
{
	uint32_t rev;

	if (fifo == NULL) {
		return 0U;
	}

	k_mutex_lock(&fifo->lock, K_FOREVER);
	rev = fifo->revision;
	k_mutex_unlock(&fifo->lock);

	return rev;
}

int midimon_fifo_snapshot(struct midimon_fifo *fifo,
			  struct midimon_fifo_snapshot *snapshot)
{
	uint32_t copied;

	if ((fifo == NULL) || (snapshot == NULL)) {
		return -EINVAL;
	}

	memset(snapshot, 0, sizeof(*snapshot));

	k_mutex_lock(&fifo->lock, K_FOREVER);

	copied = ring_buf_peek(&fifo->rb,
			       (uint8_t *)snapshot->entries,
			       sizeof(snapshot->entries));
	snapshot->count = copied / sizeof(struct midimon_fifo_entry);
	snapshot->revision = fifo->revision;

	k_mutex_unlock(&fifo->lock);

	return 0;
}
