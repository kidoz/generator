/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2_frt.hpp"

namespace generator {

void Sh2Frt::reset()
{
  m_frc = 0;
  m_ocra = 0xFFFF;
  m_ocrb = 0xFFFF;
  m_icr = 0;
  m_tier = 1;
  m_ftcsr = 0;
  m_tcr = 0;
  m_tocr = 0xE0;
  m_temp = 0;
  m_read_flags = 0;
  m_clock_accumulator = 0;
  m_deferred = 0;
  recompute_next_event();
}

uint8_t Sh2Frt::read(uint32_t address)
{
  flush();
  switch (address) {
  case 0xFFFFFE10:
    return (m_tier & 0x8F) | 1;
  case 0xFFFFFE11:
    m_read_flags = m_ftcsr & 0x8E;
    return m_ftcsr;
  case 0xFFFFFE12:
    m_temp = m_frc & 0xFF;
    return m_frc >> 8;
  case 0xFFFFFE13:
    return m_temp;
  case 0xFFFFFE14:
    return ((m_tocr & 0x10) ? m_ocrb : m_ocra) >> 8;
  case 0xFFFFFE15:
    return (m_tocr & 0x10) ? m_ocrb : m_ocra;
  case 0xFFFFFE16:
    return m_tcr & 0x83;
  case 0xFFFFFE17:
    return (m_tocr & 0x13) | 0xE0;
  case 0xFFFFFE18:
    return m_icr >> 8;
  case 0xFFFFFE19:
    return m_icr;
  default:
    return 0;
  }
}

void Sh2Frt::write(uint32_t address, uint8_t value)
{
  flush();
  switch (address) {
  case 0xFFFFFE10:
    m_tier = (value & 0x8E) | 1;
    break;
  case 0xFFFFFE11:
    m_ftcsr &= ~(m_read_flags & ~value & 0x8E);
    m_read_flags = 0;
    m_ftcsr = (m_ftcsr & 0xFE) | (value & 1);
    break;
  case 0xFFFFFE12:
    m_temp = value;
    break;
  case 0xFFFFFE13:
    m_frc = (uint16_t)m_temp << 8 | value;
    break;
  case 0xFFFFFE14:
    m_temp = value;
    break;
  case 0xFFFFFE15:
    if (m_tocr & 0x10)
      m_ocrb = (uint16_t)m_temp << 8 | value;
    else
      m_ocra = (uint16_t)m_temp << 8 | value;
    break;
  case 0xFFFFFE16:
    m_tcr = value & 0x83;
    m_clock_accumulator = 0;
    break;
  case 0xFFFFFE17:
    m_tocr = (value & 0x13) | 0xE0;
    break;
  default:
    break;
  }
  recompute_next_event();
}

void Sh2Frt::recompute_next_event()
{
  const uint32_t mode = m_tcr & 3;
  if (mode == 3 || is_periodic_noop()) {
    m_next_event = 0x7FFFFFFFu;
    return;
  }
  const uint32_t shift = 3u + (mode << 1);
  const bool cclra = (m_ftcsr & 1) != 0;
  uint32_t dist = 0x10000u;
  if (cclra || (m_ftcsr & 8) == 0)
    dist = std::min<uint32_t>(dist, static_cast<uint16_t>(m_ocra - m_frc));
  if ((m_ftcsr & 4) == 0)
    dist = std::min<uint32_t>(dist, static_cast<uint16_t>(m_ocrb - m_frc));
  if ((m_ftcsr & 2) == 0)
    dist = std::min<uint32_t>(dist, static_cast<uint16_t>(0xFFFFu - m_frc));
  if (dist == 0x10000u) {
    m_next_event = 0x7FFFFFFFu;
    return;
  }
  const uint32_t event_ticks = dist == 0 ? 1u : dist;
  const uint64_t cycles =
      (static_cast<uint64_t>(event_ticks) << shift) - m_clock_accumulator;
  m_next_event =
      cycles > 0x7FFFFFFFu ? 0x7FFFFFFFu : static_cast<uint32_t>(cycles);
}

void Sh2Frt::tick()
{
  if (m_frc == m_ocra)
    m_ftcsr |= 8;
  if (m_frc == m_ocrb)
    m_ftcsr |= 4;
  const bool overflow = m_frc == 0xFFFF;
  m_frc++;
  if (overflow)
    m_ftcsr |= 2;
  if (m_frc == m_ocra) {
    m_ftcsr |= 8;
    if (m_ftcsr & 1)
      m_frc = 0;
  }
  if (m_frc == m_ocrb)
    m_ftcsr |= 4;
}

void Sh2Frt::flush()
{
  const uint32_t cycles = m_deferred;
  m_deferred = 0;
  const uint32_t mode = m_tcr & 3;
  if (mode == 3) {
    m_clock_accumulator = 0;
    recompute_next_event();
    return;
  }
  if (cycles == 0)
    return;
  const uint32_t shift = 3u + (mode << 1);
  const uint32_t sum = m_clock_accumulator + cycles;
  uint32_t ticks = sum >> shift;
  m_clock_accumulator = sum & ((1u << shift) - 1u);
  if (ticks != 0) {
    if (is_periodic_noop()) {
      m_frc = m_ocra == 1
                  ? 0
                  : static_cast<uint16_t>((uint32_t(m_frc) + ticks) % m_ocra);
    } else {
      const bool cclra = (m_ftcsr & 1) != 0;
      uint32_t dist = 0x10000u;
      if (cclra || (m_ftcsr & 8) == 0)
        dist = std::min<uint32_t>(dist, static_cast<uint16_t>(m_ocra - m_frc));
      if ((m_ftcsr & 4) == 0)
        dist = std::min<uint32_t>(dist, static_cast<uint16_t>(m_ocrb - m_frc));
      if ((m_ftcsr & 2) == 0)
        dist = std::min<uint32_t>(dist, static_cast<uint16_t>(0xFFFFu - m_frc));
      if (dist == 0x10000u || ticks < dist) {
        m_frc = static_cast<uint16_t>(m_frc + ticks);
      } else {
        if (dist > 1) {
          m_frc = static_cast<uint16_t>(m_frc + dist - 1);
          ticks -= dist - 1;
        }
        while (ticks-- != 0) {
          tick();
          if (is_periodic_noop()) {
            m_frc = m_ocra == 1 ? 0
                                : static_cast<uint16_t>(
                                      (uint32_t(m_frc) + ticks) % m_ocra);
            break;
          }
        }
      }
    }
  }
  recompute_next_event();
}

}  // namespace generator
