/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <cstdint>

namespace generator {

class Sh2Frt {
public:
  struct SavedState {
    uint16_t frc = 0;
    uint16_t ocra = 0xFFFF;
    uint16_t ocrb = 0xFFFF;
    uint16_t icr = 0;
    uint8_t tier = 1;
    uint8_t ftcsr = 0;
    uint8_t tcr = 0;
    uint8_t tocr = 0xE0;
    uint8_t temp = 0;
    uint8_t read_flags = 0;
    uint32_t clock_accumulator = 0;
  };

  void reset();
  uint8_t read(uint32_t address);
  void write(uint32_t address, uint8_t value);
  void advance(uint32_t cycles)
  {
    m_deferred += cycles;
    if (m_deferred >= m_next_event) [[unlikely]]
      flush();
  }
  uint32_t cycles_until_event() const
  {
    return m_next_event > m_deferred ? m_next_event - m_deferred : 0u;
  }

  bool compare_interrupt_pending() const
  {
    return (m_ftcsr & m_tier & 0x0C) != 0;
  }
  bool overflow_interrupt_pending() const
  {
    return (m_ftcsr & m_tier & 2) != 0;
  }
  SavedState save() const
  {
    uint16_t frc = m_frc;
    uint32_t acc = m_clock_accumulator;
    const uint32_t mode = m_tcr & 3;
    if (mode == 3) {
      acc = 0;
    } else if (m_deferred != 0) {
      const uint32_t shift = 3u + (mode << 1);
      const uint32_t sum = acc + m_deferred;
      const uint32_t ticks = sum >> shift;
      acc = sum & ((1u << shift) - 1u);
      if (is_periodic_noop())
        frc = m_ocra == 1 ? 0
                          : static_cast<uint16_t>((uint32_t(frc) + ticks) %
                                                  m_ocra);
      else
        frc = static_cast<uint16_t>(frc + ticks);
    }
    return {frc,   m_ocra, m_ocrb, m_icr,        m_tier, m_ftcsr,
            m_tcr, m_tocr, m_temp, m_read_flags, acc};
  }
  void restore(const SavedState &state)
  {
    m_frc = state.frc;
    m_ocra = state.ocra;
    m_ocrb = state.ocrb;
    m_icr = state.icr;
    m_tier = state.tier;
    m_ftcsr = state.ftcsr;
    m_tcr = state.tcr;
    m_tocr = state.tocr;
    m_temp = state.temp;
    m_read_flags = state.read_flags;
    m_clock_accumulator = state.clock_accumulator;
    m_deferred = 0;
    recompute_next_event();
  }

private:
  bool is_periodic_noop() const
  {
    return (m_ftcsr & 1) != 0 && m_ocra > 0 && m_frc < m_ocra &&
           (m_ftcsr & 8) != 0 && (m_ocrb >= m_ocra || (m_ftcsr & 4) != 0);
  }
  void tick();
  [[gnu::noinline]] void flush();
  void recompute_next_event();

  uint16_t m_frc = 0;
  uint16_t m_ocra = 0xFFFF;
  uint16_t m_ocrb = 0xFFFF;
  uint16_t m_icr = 0;
  uint8_t m_tier = 1;
  uint8_t m_ftcsr = 0;
  uint8_t m_tcr = 0;
  uint8_t m_tocr = 0xE0;
  uint8_t m_temp = 0;
  uint8_t m_read_flags = 0;
  uint32_t m_clock_accumulator = 0;
  uint32_t m_deferred = 0;
  uint32_t m_next_event = 0xFFFFu << 3;
};

}  // namespace generator
