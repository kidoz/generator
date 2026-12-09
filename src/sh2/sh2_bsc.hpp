/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace generator {

class Sh2Bsc {
public:
  struct SavedState {
    uint16_t bcr1 = 0x03F0;
    uint16_t bcr2 = 0x00FC;
    uint16_t wcr = 0xAAFF;
    uint16_t mcr = 0;
    uint8_t rtcsr = 0;
    uint8_t rtcnt = 0;
    uint8_t rtcor = 0;
    uint8_t read_cmf = 0;
    uint16_t clock_accumulator = 0;
    bool refresh_pending = false;
    uint8_t last_area = 4;
    uint8_t last_read = 0;
    uint8_t access_gap = 2;
    uint8_t self_refresh_release = 0;
  };

  struct AccessState {
    uint8_t last_area = 4;
    uint8_t last_read = 0;
    uint8_t access_gap = 2;
  };

  void reset();
  uint16_t read16(uint32_t address);
  uint32_t read32(uint32_t address);
  void write16(uint32_t address, uint16_t value);
  void write32(uint32_t address, uint32_t value);
  void advance(uint32_t cycles)
  {
    m_access_gap =
        static_cast<uint8_t>(std::min<uint32_t>(2, m_access_gap + cycles));
    m_deferred += cycles;
    if (m_deferred >= m_next_event) [[unlikely]]
      flush();
  }
  uint32_t cycles_until_event() const
  {
    return m_next_event > m_deferred ? m_next_event - m_deferred : 0u;
  }
  AccessState save_access() const
  {
    return {m_last_area, m_last_read, m_access_gap};
  }
  void restore_access(const AccessState &state)
  {
    m_last_area = state.last_area;
    m_last_read = state.last_read;
    m_access_gap = state.access_gap;
  }
  uint32_t access_wait_states(uint32_t address, bool write, uint32_t base) const
  {
    const uint8_t area = address_area(address);
    if (area == 4)
      return base;
    int32_t adjustment = m_area_wait_adj[area];
    if (m_access_gap < 2 && m_last_area != 4 && m_last_read != 0 &&
        (write || area != m_last_area)) {
      uint32_t cycles =
          std::min<uint32_t>((m_wcr >> (8 + m_last_area * 2)) & 3, 2);
      if (write && cycles == 0)
        cycles = 1;
      const uint32_t idle_false =
          cycles > m_access_gap ? cycles - m_access_gap : 0u;
      const uint32_t idle_true = 2u - m_access_gap;
      adjustment += int32_t(idle_false) - int32_t(idle_true);
    }
    const int32_t total = int32_t(base) + adjustment;
    return total > 0 ? uint32_t(total) : 0u;
  }
  void record_access(uint32_t address, bool write)
  {
    const uint8_t area = address_area(address);
    if (area == 4)
      return;
    m_last_area = area;
    m_last_read = write ? 0 : 1;
    m_access_gap = 0;
  }
  bool compare_interrupt_pending() const
  {
    return (m_rtcsr & 0xC0) == 0xC0;
  }
  bool refresh_pending() const
  {
    return m_refresh_pending;
  }
  bool self_refresh_active() const
  {
    return (m_mcr & 0x0C) == 0x0C;
  }
  uint8_t self_refresh_release_cycles() const
  {
    return m_self_refresh_release;
  }
  bool self_refresh_blocks(uint32_t address) const
  {
    if (!self_refresh_active() && m_self_refresh_release == 0) [[likely]]
      return false;
    return self_refresh_blocks_slow(address);
  }
  uint32_t precharge_cycles(bool area3, bool write) const
  {
    const uint8_t config = m_bcr1 & 7;
    uint8_t memory = 0;
    if (area3 && config <= 3)
      memory = config;
    else if (config == 5)
      memory = 1;
    else if (!area3 && config == 4)
      memory = 1;
    if (memory == 0 || (area3 && (m_mcr & 0x0200)))
      return 0;
    uint32_t cycles = 1 + ((m_mcr >> 15) & 1);
    if (write && memory == 1)
      cycles += 1 + ((m_mcr >> 13) & 1);
    return cycles;
  }
  uint32_t refresh_recovery_cycles() const
  {
    return 4 + ((m_mcr >> 11) & 3);
  }
  bool take_refresh_request();
  SavedState save() const
  {
    uint8_t rtcnt = m_rtcnt;
    uint16_t acc = m_clock_accumulator;
    const uint32_t sel = (m_rtcsr >> 3) & 7;
    if (sel == 0) {
      acc = 0;
    } else if (m_deferred != 0) {
      static constexpr std::array<uint8_t, 8> shifts{0, 2, 4, 6, 8, 10, 11, 12};
      const uint32_t shift = shifts[sel];
      const uint32_t sum = acc + m_deferred;
      rtcnt = static_cast<uint8_t>(rtcnt + (sum >> shift));
      acc = static_cast<uint16_t>(sum & ((1u << shift) - 1u));
    }
    return {m_bcr1,       m_bcr2,
            m_wcr,        m_mcr,
            m_rtcsr,      rtcnt,
            m_rtcor,      m_read_cmf,
            acc,          m_refresh_pending,
            m_last_area,  m_last_read,
            m_access_gap, m_self_refresh_release};
  }
  void restore(const SavedState &state)
  {
    const bool wait_changed = m_bcr1 != state.bcr1 || m_wcr != state.wcr;
    m_bcr1 = state.bcr1;
    m_bcr2 = state.bcr2;
    m_wcr = state.wcr;
    m_mcr = state.mcr;
    m_rtcsr = state.rtcsr;
    m_rtcnt = state.rtcnt;
    m_rtcor = state.rtcor;
    m_read_cmf = state.read_cmf;
    m_clock_accumulator = state.clock_accumulator;
    m_refresh_pending = state.refresh_pending;
    m_last_area = state.last_area;
    m_last_read = state.last_read;
    m_access_gap = state.access_gap;
    m_self_refresh_release = state.self_refresh_release;
    m_deferred = 0;
    recompute_next_event();
    if (wait_changed) [[unlikely]]
      update_wait_adjustments();
  }
  static bool valid_saved_state(const SavedState &state)
  {
    return (state.bcr1 & 0x6008) == 0 && (state.bcr2 & 0xFF03) == 0 &&
           (state.mcr & 0x0103) == 0 && (state.rtcsr & 7) == 0 &&
           state.read_cmf <= 1 && state.clock_accumulator < 4096 &&
           state.last_area <= 4 && state.last_read <= 1 &&
           state.access_gap <= 2 && state.self_refresh_release <= 8;
  }

private:
  static uint8_t address_area(uint32_t address)
  {
    address &= 0xDFFFFFFF;
    return address < 0x08000000 ? static_cast<uint8_t>((address >> 25) & 3) : 4;
  }
  uint8_t self_refresh_release_delay() const;
  bool self_refresh_blocks_slow(uint32_t address) const;
  void update_wait_adjustments();
  void recompute_next_event();
  [[gnu::noinline]] void flush();
  void tick();
  void compare_match();

  uint16_t m_bcr1 = 0x03F0;
  uint16_t m_bcr2 = 0x00FC;
  uint16_t m_wcr = 0xAAFF;
  uint16_t m_mcr = 0;
  uint8_t m_rtcsr = 0;
  uint8_t m_rtcnt = 0;
  uint8_t m_rtcor = 0;
  uint8_t m_read_cmf = 0;
  uint16_t m_clock_accumulator = 0;
  bool m_refresh_pending = false;
  uint8_t m_last_area = 4;
  uint8_t m_last_read = 0;
  uint8_t m_access_gap = 2;
  uint8_t m_self_refresh_release = 0;
  uint32_t m_deferred = 0;
  uint32_t m_next_event = 0x7FFFFFFFu;
  std::array<int8_t, 4> m_area_wait_adj{0, 0, 0, 0};
};

}  // namespace generator
