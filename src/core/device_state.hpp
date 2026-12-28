/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "state_v3.hpp"

namespace generator {

// Each reader validates the same bytes in both passes. Only the second
// pass may mutate the device, after the entire state has been checked.

class M68k;
StateChunk write_device_state(const M68k &device);
bool read_device_state(ChunkReader &r, M68k &device, bool apply);

class Z80Chip;
StateChunk write_device_state(const Z80Chip &device);
bool read_device_state(ChunkReader &r, Z80Chip &device, bool apply);

class Vdp;
StateChunk write_device_state(const Vdp &device);
bool read_device_state(ChunkReader &r, Vdp &device, bool apply);

class Ym3438;
StateChunk write_device_state(const Ym3438 &device);
bool read_device_state(ChunkReader &r, Ym3438 &device, bool apply);

class Psg;
StateChunk write_device_state(const Psg &device);
bool read_device_state(ChunkReader &r, Psg &device, bool apply);

}  // namespace generator
