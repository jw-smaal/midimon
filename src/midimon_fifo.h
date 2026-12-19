/*
 * Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file midimon_fifo.h
 * @author Jan-Willem Smaal <usenet@gispen.org>
 * @date 2026-12-03
 * @brief Thread-safe fixed-capacity 64-message FIFO for the MIDI monitor.
 */

#ifndef MIDIMON_FIFO_H_
#define MIDIMON_FIFO_H_

#include <stddef.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>

/** @brief Maximum number of MIDI messages retained in the FIFO history. */
#define MIDIMON_FIFO_CAPACITY		100U

/** @brief Maximum length in bytes of a single formatted message line, including NUL. */
#define MIDIMON_FIFO_LINE_MAX_LEN	70U
/* #define MIDIMON_FIFO_LINE_MAX_LEN	56U */

/**
 * @brief MIDI 1.0 message category used for display colour coding.
 */
enum midimon_msg_type {
	MIDIMON_MSG_NOTE_ON = 0,
	MIDIMON_MSG_NOTE_OFF,
	MIDIMON_MSG_CONTROL_CHANGE,
	MIDIMON_MSG_CHANNEL_MODE,
	MIDIMON_MSG_PROGRAM_CHANGE,
	MIDIMON_MSG_PITCH_WHEEL,
	MIDIMON_MSG_AFTERTOUCH,
	MIDIMON_MSG_SYSTEM_COMMON,
	MIDIMON_MSG_SYSEX,
	MIDIMON_MSG_REALTIME,
	MIDIMON_MSG_ACTIVE_SENSING
};

/**
 * @brief Single formatted MIDI monitor entry stored in the FIFO.
 */
struct midimon_fifo_entry {
	/** @brief Message category determining the text colour on screen. */
	enum midimon_msg_type type;
	/** @brief Null-terminated decoded MIDI message text. */
	char text[MIDIMON_FIFO_LINE_MAX_LEN];
};

/** @brief Backing byte storage size for MIDIMON_FIFO_CAPACITY entries. */
#define MIDIMON_FIFO_STORAGE_BYTES	(MIDIMON_FIFO_CAPACITY * sizeof(struct midimon_fifo_entry))

/**
 * @brief Encapsulated bounded FIFO holding at most MIDIMON_FIFO_CAPACITY entries.
 *
 * Backed by Zephyr's ring_buf API. When full, pushing a new entry discards the
 * oldest entry so history never exceeds MIDIMON_FIFO_CAPACITY messages.
 */
struct midimon_fifo {
	/** @brief Mutex protecting concurrent access between MIDI RX and UI threads. */
	struct k_mutex lock;
	/** @brief Zephyr ring buffer managing the bounded circular message history. */
	struct ring_buf rb;
	/** @brief Backing byte storage for up to MIDIMON_FIFO_CAPACITY entries. */
	uint8_t storage[MIDIMON_FIFO_STORAGE_BYTES];
	/** @brief Monotonic revision counter incremented on every push or clear. */
	uint32_t revision;
};

/**
 * @brief Chronological snapshot of the FIFO contents for UI rendering.
 */
struct midimon_fifo_snapshot {
	/** @brief Entries ordered from oldest (index 0) to newest (index count - 1). */
	struct midimon_fifo_entry entries[MIDIMON_FIFO_CAPACITY];
	/** @brief Number of valid entries in @ref entries. */
	size_t count;
	/** @brief FIFO revision counter at the moment the snapshot was captured. */
	uint32_t revision;
};

/**
 * @brief Initialise a MIDI monitor FIFO instance.
 *
 * @param fifo Pointer to the FIFO context to initialise.
 * @return 0 on success, or -EINVAL if @p fifo is NULL.
 */
int midimon_fifo_init(struct midimon_fifo *fifo);

/**
 * @brief Append a formatted MIDI message line to the FIFO.
 *
 * If the FIFO already holds MIDIMON_FIFO_CAPACITY messages, the oldest message
 * is discarded to make room for the new entry.
 *
 * @param fifo Pointer to the initialised FIFO context.
 * @param type Message category for display colour coding.
 * @param text Null-terminated message string to store.
 * @return 0 on success, -EINVAL if @p fifo or @p text is NULL, or -ENOSPC if
 *         the underlying ring buffer could not accept the entry.
 */
int midimon_fifo_push(struct midimon_fifo *fifo,
		      enum midimon_msg_type type,
		      const char *text);

/**
 * @brief Remove all entries from the FIFO.
 *
 * @param fifo Pointer to the initialised FIFO context.
 */
void midimon_fifo_clear(struct midimon_fifo *fifo);

/**
 * @brief Return the current FIFO revision counter.
 *
 * @param fifo Pointer to the initialised FIFO context.
 * @return Current monotonic revision counter, or 0 if @p fifo is NULL.
 */
uint32_t midimon_fifo_get_revision(struct midimon_fifo *fifo);

/**
 * @brief Capture an ordered snapshot of all entries currently in the FIFO.
 *
 * @param fifo Pointer to the initialised FIFO context.
 * @param snapshot Destination structure receiving entries oldest-to-newest.
 * @return 0 on success, or -EINVAL if @p fifo or @p snapshot is NULL.
 */
int midimon_fifo_snapshot(struct midimon_fifo *fifo,
			  struct midimon_fifo_snapshot *snapshot);

#endif /* MIDIMON_FIFO_H_ */
