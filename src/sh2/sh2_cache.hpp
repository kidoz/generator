/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace generator {

class Sh2;

class Sh2Cache {
public:
  struct SavedState {
    struct Entry {
      uint32_t tag = 0;
      uint8_t lru = 0;
      bool valid = false;
      std::array<uint8_t, 16> data{};
    };
    uint8_t ccr = 0;
    std::array<std::array<Entry, 64>, 4> entries{};
  };

  explicit Sh2Cache(Sh2 &cpu);
  void reset();
  bool enabled() const
  {
    return (m_ccr & 1) != 0;
  }
  uint8_t read_ccr() const;
  void write_ccr(uint8_t value);
  bool defer_read_after_prefetch(uint32_t fetch, uint32_t address,
                                 uint32_t size);
  uint8_t read8(uint32_t address, bool instruction = false)
  {
    if ((address & 0xE0000000u) == 0 && (m_ccr & 1)) [[likely]] {
      const size_t index = line_index(address);
      const uint32_t tag = address & 0x1FFFFE00;
      auto &line = m_lines[index];
      const uint32_t hit =
          static_cast<uint32_t>(line[0].match_tag == tag) |
          (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
          (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
          (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
      if (hit != 0) [[likely]] {
        const size_t way = static_cast<size_t>(std::countr_zero(hit));
        update_lru(index, way);
        return line[way].data[address & 0xF];
      }
    }
    return read8_slow(address, instruction);
  }
  uint16_t read16(uint32_t address, bool instruction = false)
  {
    if ((address & 0xE0000001u) == 0 && (m_ccr & 1)) [[likely]] {
      const size_t index = line_index(address);
      const uint32_t tag = address & 0x1FFFFE00;
      auto &line = m_lines[index];
      const uint32_t hit =
          static_cast<uint32_t>(line[0].match_tag == tag) |
          (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
          (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
          (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
      if (hit != 0) [[likely]] {
        const size_t way = static_cast<size_t>(std::countr_zero(hit));
        update_lru(index, way);
        uint16_t raw;
        std::memcpy(&raw, line[way].data.data() + (address & 0xE), 2);
        return std::byteswap(raw);
      }
    }
    return read16_slow(address, instruction);
  }
  uint32_t read32(uint32_t address, bool instruction = false)
  {
    if ((address & 0xE0000003u) == 0 && (m_ccr & 1)) [[likely]] {
      const size_t index = line_index(address);
      const uint32_t tag = address & 0x1FFFFE00;
      auto &line = m_lines[index];
      const uint32_t hit =
          static_cast<uint32_t>(line[0].match_tag == tag) |
          (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
          (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
          (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
      if (hit != 0) [[likely]] {
        const size_t way = static_cast<size_t>(std::countr_zero(hit));
        update_lru(index, way);
        uint32_t raw;
        std::memcpy(&raw, line[way].data.data() + (address & 0xC), 4);
        return std::byteswap(raw);
      }
    }
    return read32_slow(address, instruction);
  }
  bool peek8(uint32_t address, uint8_t &out, size_t &out_index,
             size_t &out_way) const
  {
    if ((address & 0xE0000000u) != 0) [[unlikely]]
      return false;
    const size_t index = line_index(address);
    const uint32_t tag = address & 0x1FFFFE00;
    const auto &line = m_lines[index];
    const uint32_t hit =
        static_cast<uint32_t>(line[0].match_tag == tag) |
        (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
        (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
        (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
    if (hit == 0) [[unlikely]]
      return false;
    const size_t way = static_cast<size_t>(std::countr_zero(hit));
    out_index = index;
    out_way = way;
    out = line[way].data[address & 0xF];
    return true;
  }
  bool peek16(uint32_t address, uint16_t &out, size_t &out_index,
              size_t &out_way) const
  {
    if ((address & 0xE0000001u) != 0) [[unlikely]]
      return false;
    const size_t index = line_index(address);
    const uint32_t tag = address & 0x1FFFFE00;
    const auto &line = m_lines[index];
    const uint32_t hit =
        static_cast<uint32_t>(line[0].match_tag == tag) |
        (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
        (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
        (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
    if (hit == 0) [[unlikely]]
      return false;
    const size_t way = static_cast<size_t>(std::countr_zero(hit));
    out_index = index;
    out_way = way;
    uint16_t raw;
    std::memcpy(&raw, line[way].data.data() + (address & 0xE), 2);
    out = std::byteswap(raw);
    return true;
  }
  bool peek32(uint32_t address, uint32_t &out, size_t &out_index,
              size_t &out_way) const
  {
    if ((address & 0xE0000003u) != 0) [[unlikely]]
      return false;
    const size_t index = line_index(address);
    const uint32_t tag = address & 0x1FFFFE00;
    const auto &line = m_lines[index];
    const uint32_t hit =
        static_cast<uint32_t>(line[0].match_tag == tag) |
        (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
        (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
        (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
    if (hit == 0) [[unlikely]]
      return false;
    const size_t way = static_cast<size_t>(std::countr_zero(hit));
    out_index = index;
    out_way = way;
    uint32_t raw;
    std::memcpy(&raw, line[way].data.data() + (address & 0xC), 4);
    out = std::byteswap(raw);
    return true;
  }
  bool lookup_line(uint32_t address, uint8_t &out_index, uint8_t &out_way,
                   uint32_t &out_gen) const
  {
    if ((address & 0xE0000000u) != 0 || !(m_ccr & 1))
      return false;
    const size_t index = line_index(address);
    const uint32_t tag = address & 0x1FFFFE00;
    const auto &line = m_lines[index];
    const uint32_t hit =
        static_cast<uint32_t>(line[0].match_tag == tag) |
        (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
        (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
        (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
    if (hit == 0)
      return false;
    const size_t way = static_cast<size_t>(std::countr_zero(hit));
    out_index = static_cast<uint8_t>(index);
    out_way = static_cast<uint8_t>(way);
    out_gen = line[way].gen;
    return out_gen != 0;
  }
  uint32_t line_gen(size_t index, size_t way) const
  {
    return m_lines[index][way].gen;
  }
  uint32_t read32_direct(size_t index, size_t way, uint32_t offset) const
  {
    uint32_t raw;
    std::memcpy(&raw, m_lines[index][way].data.data() + (offset & 0xC), 4);
    return std::byteswap(raw);
  }
  void touch_line(size_t index, size_t way)
  {
    update_lru(index, way);
  }
  void write8(uint32_t address, uint8_t value);
  void write16(uint32_t address, uint16_t value);
  void write32(uint32_t address, uint32_t value);
  uint32_t take_wait_states()
  {
    if (m_wait_states == 0) [[likely]]
      return 0;
    const uint32_t result = m_wait_states;
    m_wait_states = 0;
    return result;
  }
  SavedState save() const
  {
    SavedState state;
    state.ccr = m_ccr;
    for (size_t way = 0; way < 4; way++) {
      for (size_t index = 0; index < 64; index++) {
        const Entry &entry = m_lines[index][way];
        state.entries[way][index] = {entry.tag, entry.lru, entry.valid,
                                     entry.data};
      }
    }
    return state;
  }
  void restore(const SavedState &state)
  {
    m_ccr = state.ccr;
    for (size_t way = 0; way < 4; way++) {
      for (size_t index = 0; index < 64; index++) {
        const auto &src = state.entries[way][index];
        m_lines[index][way] = {src.tag,
                               src.valid ? src.tag : kInvalidTag,
                               src.valid ? next_gen() : 0u,
                               src.lru,
                               src.valid,
                               src.data};
      }
    }
    m_wait_states = 0;
  }

private:
  static constexpr uint32_t kInvalidTag = 0xFFFFFFFFu;
  struct Entry {
    uint32_t tag = 0;
    uint32_t match_tag = kInvalidTag;
    uint32_t gen = 0;
    uint8_t lru = 0;
    bool valid = false;
    std::array<uint8_t, 16> data{};
  };

  uint32_t next_gen()
  {
    if (++m_gen_counter == 0) [[unlikely]] {
      m_gen_counter = 1;
      for (auto &line : m_lines) {
        for (auto &entry : line)
          entry.gen = entry.valid ? ++m_gen_counter : 0u;
      }
      return ++m_gen_counter;
    }
    return m_gen_counter;
  }

  uint8_t read8_slow(uint32_t address, bool instruction);
  uint16_t read16_slow(uint32_t address, bool instruction);
  uint32_t read32_slow(uint32_t address, bool instruction);
  uint32_t read(uint32_t address, uint32_t size, bool instruction);
  void write(uint32_t address, uint32_t size, uint32_t value);
  uint32_t read_bus(uint32_t address, uint32_t size);
  void write_bus(uint32_t address, uint32_t size, uint32_t value);
  Entry *find(uint32_t address, size_t *way = nullptr);
  Entry &replacement(uint32_t address);
  void update_lru(size_t index, size_t way)
  {
    static constexpr uint8_t kLruAnd[4] = {0xC7, 0xF9, 0xFE, 0xFF};
    static constexpr uint8_t kLruOr[4] = {0x00, 0x20, 0x14, 0x0B};
    auto &line = m_lines[index];
    const uint8_t value = (line[way].lru & kLruAnd[way]) | kLruOr[way];
    line[0].lru = value;
    line[1].lru = value;
    line[2].lru = value;
    line[3].lru = value;
  }
  void fill(Entry &entry, size_t way, uint32_t address);
  void purge();
  void purge(uint32_t address);
  static size_t way_index(uint32_t address)
  {
    return (address >> 10) & 3;
  }
  static size_t line_index(uint32_t address)
  {
    return (address >> 4) & 0x3F;
  }

  Sh2 &m_cpu;
  uint8_t m_ccr = 0;
  uint32_t m_gen_counter = 1;
  std::array<std::array<Entry, 4>, 64> m_lines{};
  uint32_t m_wait_states = 0;
};

}  // namespace generator
