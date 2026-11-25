/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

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

  void reset();
  uint16_t read16(uint32_t address);
  uint32_t read32(uint32_t address);
  void write16(uint32_t address, uint16_t value);
  void write32(uint32_t address, uint32_t value);
  void advance(uint32_t cycles);
  uint32_t access_wait_states(uint32_t address, bool write,
                              uint32_t base) const;
  void record_access(uint32_t address, bool write);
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
  bool self_refresh_blocks(uint32_t address) const;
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
    return {m_bcr1,
            m_bcr2,
            m_wcr,
            m_mcr,
            m_rtcsr,
            m_rtcnt,
            m_rtcor,
            m_read_cmf,
            m_clock_accumulator,
            m_refresh_pending,
            m_last_area,
            m_last_read,
            m_access_gap,
            m_self_refresh_release};
  }
  void restore(const SavedState &state)
  {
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
  static uint8_t address_area(uint32_t address);
  uint8_t self_refresh_release_delay() const;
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
};

}  // namespace generator
