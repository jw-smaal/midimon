/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_fifo.c
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief Thread-safe fixed-capacity 32-message FIFO implementation.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "midimon_fifo.h"

int midimon_fifo_init(struct midimon_fifo *fifo)
{
	if (fifo == NULL) {
		return -EINVAL;
	}

	memset(fifo, 0, sizeof(*fifo));
	k_mutex_init(&fifo->lock);

	return 0;
}

int midimon_fifo_push(struct midimon_fifo *fifo,
		      enum midimon_msg_type type,
		      const char *text)
{
	size_t write_idx;

	if ((fifo == NULL) || (text == NULL)) {
		return -EINVAL;
	}

	k_mutex_lock(&fifo->lock, K_FOREVER);

	if (fifo->count < MIDIMON_FIFO_CAPACITY) {
		write_idx = (fifo->head + fifo->count) % MIDIMON_FIFO_CAPACITY;
		fifo->count++;
	} else {
		write_idx = fifo->head;
		fifo->head = (fifo->head + 1U) % MIDIMON_FIFO_CAPACITY;
	}

	fifo->entries[write_idx].type = type;
	(void)snprintf(fifo->entries[write_idx].text,
		       sizeof(fifo->entries[write_idx].text),
		       "%s", text);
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
	fifo->head = 0U;
	fifo->count = 0U;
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
	size_t i;

	if ((fifo == NULL) || (snapshot == NULL)) {
		return -EINVAL;
	}

	memset(snapshot, 0, sizeof(*snapshot));

	k_mutex_lock(&fifo->lock, K_FOREVER);

	snapshot->count = fifo->count;
	snapshot->revision = fifo->revision;
	for (i = 0U; i < fifo->count; i++) {
		size_t src_idx = (fifo->head + i) % MIDIMON_FIFO_CAPACITY;

		memcpy(&snapshot->entries[i], &fifo->entries[src_idx],
		       sizeof(snapshot->entries[i]));
	}

	k_mutex_unlock(&fifo->lock);

	return 0;
}
