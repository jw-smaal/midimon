# Copyright 2026 Jan-Willem Smaal <usenet@gispen.org>
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(midimon)

target_sources(app PRIVATE
	src/main.c
	src/midimon_fifo.c
	src/midimon_midi.c
	src/midimon_ui.c
)
