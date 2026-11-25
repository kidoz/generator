/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2_bsc.hpp"

#include <algorithm>
#include <array>

namespace generator {

void Sh2Bsc::reset()
{
  m_bcr1 = 0x03F0;
  m_bcr2 = 0x00FC;
  m_wcr = 0xAAFF;
  m_mcr = 0;
  m_rtcsr = 0;
  m_rtcnt = 0;
  m_rtcor = 0;
  m_read_cmf = 0;
  m_clock_accumulator = 0;
  m_refresh_pending = false;
  m_last_area = 4;
  m_last_read = 0;
  m_access_gap = 2;
  m_self_refresh_release = 0;
}

uint8_t Sh2Bsc::address_area(uint32_t address)
{
  address &= 0xDFFFFFFF;
  return address < 0x08000000 ? (address >> 25) & 3 : 4;
}

bool Sh2Bsc::self_refresh_blocks(uint32_t address) const
{
  if (!self_refresh_active() && m_self_refresh_release == 0)
    return false;
  const uint8_t area = address_area(address);
  const uint8_t memory = m_bcr1 & 7;
  return (area == 2 && (memory == 4 || memory == 5)) ||
         (area == 3 && (memory == 1 || memory == 3 || memory == 5));
}

uint8_t Sh2Bsc::self_refresh_release_delay() const
{
  const uint8_t memory = m_bcr1 & 7;
  const uint8_t tras = (m_mcr >> 11) & 3;
  if (memory == 3)
    return 5 + tras + ((m_mcr >> 15) & 1);
  if (memory == 1 || memory == 4 || memory == 5)
    return 3 + tras;
  return 0;
}

uint32_t Sh2Bsc::access_wait_states(uint32_t address, bool write,
                                    uint32_t base) const
{
  const uint8_t area = address_area(address);
  if (area == 4)
    return base;

  const uint8_t memory = m_bcr1 & 7;
  const bool sdram = (area == 2 && (memory == 4 || memory == 5)) ||
                     (area == 3 && (memory == 1 || memory == 5));
  const bool dram = area == 3 && (memory == 2 || memory == 3);
  const uint8_t selection = (m_wcr >> (area * 2)) & 3;
  uint32_t programmed = 0;
  uint32_t baseline = 0;
  if (sdram) {
    programmed = selection;
    baseline = 3;
  } else if (dram) {
    programmed = std::min<uint8_t>(selection, 2);
    baseline = 2;
  } else {
    const uint8_t shift = area == 0 ? 4 : area == 1 ? 6 : 8;
    programmed = selection == 3 ? 3 + ((m_bcr1 >> shift) & 3) : selection;
    baseline = 6;
  }

  const auto idle = [&](bool reset_settings) {
    if (m_last_area == 4 || m_last_read == 0 || (!write && area == m_last_area))
      return uint32_t{0};
    uint32_t cycles = 2;
    if (!reset_settings) {
      cycles = (m_wcr >> (8 + m_last_area * 2)) & 3;
      cycles = std::min(cycles, uint32_t{2});
      if (write && cycles == 0)
        cycles = 1;
    }
    return cycles > m_access_gap ? cycles - m_access_gap : uint32_t{0};
  };
  const int64_t adjustment =
      int64_t(programmed) - baseline + idle(false) - idle(true);
  return uint32_t(std::max(int64_t{0}, int64_t(base) + adjustment));
}

void Sh2Bsc::record_access(uint32_t address, bool write)
{
  const uint8_t area = address_area(address);
  if (area == 4)
    return;
  m_last_area = area;
  m_last_read = write ? 0 : 1;
  m_access_gap = 0;
}

uint16_t Sh2Bsc::read16(uint32_t address)
{
  switch (address) {
  case 0xFFFFFFE2:
    return m_bcr1;
  case 0xFFFFFFE6:
    return m_bcr2;
  case 0xFFFFFFEA:
    return m_wcr;
  case 0xFFFFFFEE:
    return m_mcr;
  case 0xFFFFFFF2:
    m_read_cmf = m_rtcsr >> 7;
    return m_rtcsr;
  case 0xFFFFFFF6:
    return m_rtcnt;
  case 0xFFFFFFFA:
    return m_rtcor;
  default:
    return 0;
  }
}

uint32_t Sh2Bsc::read32(uint32_t address)
{
  if (address < 0xFFFFFFE0 || address > 0xFFFFFFF8 || (address & 3) != 0)
    return 0;
  return read16(address + 2);
}

void Sh2Bsc::write16(uint32_t address, uint16_t value)
{
  switch (address) {
  case 0xFFFFFFE2:
    m_bcr1 = (m_bcr1 & 0x8000) | (value & 0x1FF7);
    break;
  case 0xFFFFFFE6:
    m_bcr2 = value & 0x00FC;
    break;
  case 0xFFFFFFEA:
    m_wcr = value;
    break;
  case 0xFFFFFFEE: {
    const bool was_active = self_refresh_active();
    m_mcr = value & 0xFEFC;
    if (self_refresh_active())
      m_self_refresh_release = 0;
    else if (was_active)
      m_self_refresh_release = self_refresh_release_delay();
    break;
  }
  case 0xFFFFFFF2:
    if (m_read_cmf && !(value & 0x80))
      m_rtcsr &= ~0x80;
    m_read_cmf = 0;
    m_rtcsr = (m_rtcsr & 0x80) | (value & 0x78);
    break;
  case 0xFFFFFFF6:
    m_rtcnt = value;
    break;
  case 0xFFFFFFFA:
    m_rtcor = value;
    break;
  default:
    break;
  }
}

void Sh2Bsc::write32(uint32_t address, uint32_t value)
{
  if ((value >> 16) == 0xA55A)
    write16(address + 2, value);
}

void Sh2Bsc::compare_match()
{
  m_rtcnt = 0;
  m_rtcsr |= 0x80;
  if ((m_mcr & 0x0C) == 0x08)
    m_refresh_pending = true;
}

void Sh2Bsc::tick()
{
  if (m_rtcnt == m_rtcor) {
    compare_match();
    return;
  }
  m_rtcnt++;
  if (m_rtcnt == m_rtcor)
    compare_match();
}

void Sh2Bsc::advance(uint32_t cycles)
{
  m_self_refresh_release -= std::min<uint32_t>(m_self_refresh_release, cycles);
  m_access_gap = std::min<uint32_t>(2, m_access_gap + cycles);
  static constexpr std::array<uint16_t, 8> dividers{0,   4,    16,   64,
                                                    256, 1024, 2048, 4096};
  const uint16_t divider = dividers[(m_rtcsr >> 3) & 7];
  if (divider == 0) {
    m_clock_accumulator = 0;
    return;
  }
  m_clock_accumulator += cycles;
  while (m_clock_accumulator >= divider) {
    m_clock_accumulator -= divider;
    tick();
  }
}

bool Sh2Bsc::take_refresh_request()
{
  const bool pending = m_refresh_pending;
  m_refresh_pending = false;
  return pending;
}

}  // namespace generator
