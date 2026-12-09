/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sh2_cache.hpp"

#include "sh2.hpp"

namespace generator {

Sh2Cache::Sh2Cache(Sh2 &cpu) : m_cpu(cpu)
{
}

void Sh2Cache::reset()
{
  m_ccr = 0;
  for (auto &line : m_lines) {
    for (auto &entry : line)
      entry = Entry{};
  }
  m_wait_states = 0;
}

uint8_t Sh2Cache::read_ccr() const
{
  return m_ccr & 0xEF;
}

void Sh2Cache::write_ccr(uint8_t value)
{
  m_ccr = value & 0xEF;
  if (value & 0x10)
    purge();
}

Sh2Cache::Entry *Sh2Cache::find(uint32_t address, size_t *way)
{
  const uint32_t tag = address & 0x1FFFFE00;
  auto &line = m_lines[line_index(address)];
  const uint32_t hit = static_cast<uint32_t>(line[0].match_tag == tag) |
                       (static_cast<uint32_t>(line[1].match_tag == tag) << 1) |
                       (static_cast<uint32_t>(line[2].match_tag == tag) << 2) |
                       (static_cast<uint32_t>(line[3].match_tag == tag) << 3);
  if (hit == 0)
    return nullptr;
  const size_t found = static_cast<size_t>(std::countr_zero(hit));
  if (way != nullptr)
    *way = found;
  return &line[found];
}

bool Sh2Cache::defer_read_after_prefetch(uint32_t fetch, uint32_t address,
                                         uint32_t size)
{
  size_t way = 0;
  if (!enabled() || fetch >= 0x20000000 || !find(fetch, &way) ||
      !m_cpu.m_bus.defer_read(address, size))
    return false;
  update_lru(line_index(fetch), way);
  return true;
}

Sh2Cache::Entry &Sh2Cache::replacement(uint32_t address)
{
  auto &line = m_lines[line_index(address)];
  const uint8_t lru = line[0].lru;
  const bool two_way = (m_ccr & 8) != 0;
  if (!two_way && (lru & 0x38) == 0x38)
    return line[0];
  if (!two_way && !(lru & 0x20) && (lru & 6) == 6)
    return line[1];
  if (!(lru & 0x10) && !(lru & 4) && (lru & 1))
    return line[2];
  return line[3];
}

void Sh2Cache::fill(Entry &entry, size_t way, uint32_t address)
{
  if (m_cpu.m_dmac.blocks_cpu()) {
    m_cpu.m_cpu_bus_wait = true;
    return;
  }
  const uint32_t line = address & ~0xFu;
  const uint32_t target = address & 0xC;
  for (uint32_t offset = 0; offset < 16; offset += 4) {
    if (!m_cpu.m_bus.can_access(line + ((target + offset + 4) & 0xC), false)) {
      m_cpu.m_bus_access_count++;
      (void)m_cpu.m_bus.read32(address & ~3u);
      return;
    }
  }
  entry.tag = address & 0x1FFFFE00;
  entry.match_tag = entry.tag;
  entry.gen = next_gen();
  entry.valid = true;
  m_cpu.m_cache_filled = true;
  for (uint32_t offset = 0; offset < 16; offset += 4) {
    const uint32_t current = (target + offset + 4) & 0xC;
    const uint32_t value = m_cpu.bus_read(line + current, 4);
    for (uint32_t byte = 0; byte < 4; byte++)
      entry.data[current + byte] = value >> (24 - byte * 8);
  }
  update_lru(line_index(address), way);
  m_wait_states += 4;
}

uint32_t Sh2Cache::read_bus(uint32_t address, uint32_t size)
{
  if (size == 1)
    return m_cpu.bus_read(address, 1);
  if (size == 2)
    return m_cpu.bus_read(address, 2);
  return m_cpu.bus_read(address, 4);
}

void Sh2Cache::write_bus(uint32_t address, uint32_t size, uint32_t value)
{
  if (size == 1)
    m_cpu.bus_write(address, 1, value >> 24);
  else if (size == 2)
    m_cpu.bus_write(address, 2, value >> 16);
  else
    m_cpu.bus_write(address, 4, value);
}

uint32_t Sh2Cache::read(uint32_t address, uint32_t size, bool instruction)
{
  const uint32_t area = address >> 29;
  if (area == 6)
    return m_lines[line_index(address)][way_index(address)].data[address & 0xF];
  if (area == 2) {
    purge(address);
    return 0;
  }
  if (area == 3) {
    if (size != 4)
      return 0;
    const Entry &entry = m_lines[line_index(address)][(m_ccr >> 6) & 3];
    return entry.tag | (uint32_t(entry.lru & 0x3F) << 4) |
           (entry.valid ? 4 : 0);
  }
  if (area != 0 || !(m_ccr & 1))
    return read_bus(address, size);
  size_t way = 0;
  Entry *entry = find(address, &way);
  if (entry == nullptr) {
    const bool disabled = instruction ? (m_ccr & 2) : (m_ccr & 4);
    if (disabled)
      return read_bus(address, size);
    const size_t index = line_index(address);
    Entry &selected = replacement(address);
    const size_t selected_way =
        static_cast<size_t>(&selected - m_lines[index].data());
    fill(selected, selected_way, address);
    entry = find(address);
    if (entry == nullptr)
      return 0;
  } else {
    update_lru(line_index(address), way);
  }
  uint32_t value = 0;
  for (uint32_t byte = 0; byte < size; byte++)
    value = (value << 8) | entry->data[(address + byte) & 0xF];
  return value;
}

void Sh2Cache::write(uint32_t address, uint32_t size, uint32_t value)
{
  const uint32_t area = address >> 29;
  if (area == 6) {
    auto &entry = m_lines[line_index(address)][way_index(address)];
    auto &data = entry.data;
    for (uint32_t byte = 0; byte < size; byte++)
      data[(address + byte) & 0xF] = value >> (24 - byte * 8);
    if (entry.valid)
      entry.gen = next_gen();
    return;
  }
  if (area == 2) {
    if (size == 4) {
      purge(address);
      m_wait_states++;
    }
    return;
  }
  if (area == 3) {
    if (size == 4) {
      auto &line = m_lines[line_index(address)];
      Entry &entry = line[(m_ccr >> 6) & 3];
      entry.tag = address & 0x1FFFFE00;
      entry.lru = (value >> 4) & 0x3F;
      entry.valid = (address & 4) != 0;
      entry.match_tag = entry.valid ? entry.tag : kInvalidTag;
      entry.gen = entry.valid ? next_gen() : 0u;
      for (size_t way = 0; way < 4; way++)
        line[way].lru = entry.lru;
    }
    return;
  }
  if (m_cpu.m_dmac.blocks_cpu()) {
    m_cpu.m_cpu_bus_wait = true;
    return;
  }
  if (area == 0 && (m_ccr & 1)) {
    size_t way = 0;
    if (Entry *entry = find(address, &way)) {
      for (uint32_t byte = 0; byte < size; byte++)
        entry->data[(address + byte) & 0xF] = value >> (24 - byte * 8);
      entry->gen = next_gen();
      update_lru(line_index(address), way);
    }
  }
  write_bus(address, size, value);
}

void Sh2Cache::purge()
{
  for (auto &line : m_lines) {
    for (auto &entry : line) {
      entry.valid = false;
      entry.match_tag = kInvalidTag;
      entry.gen = 0;
      entry.lru = 0;
    }
  }
}

void Sh2Cache::purge(uint32_t address)
{
  const uint32_t tag = address & 0x1FFFFE00;
  auto &line = m_lines[line_index(address)];
  for (size_t way = 0; way < 4; way++) {
    Entry &entry = line[way];
    if (entry.match_tag == tag) {
      entry.valid = false;
      entry.match_tag = kInvalidTag;
      entry.gen = 0;
    }
  }
}

uint8_t Sh2Cache::read8_slow(uint32_t address, bool instruction)
{
  if ((address >> 29) == 6)
    return m_lines[line_index(address)][way_index(address)].data[address & 0xF];
  return read(address, 1, instruction);
}

uint16_t Sh2Cache::read16_slow(uint32_t address, bool instruction)
{
  if ((address >> 29) == 6) {
    const auto &data = m_lines[line_index(address)][way_index(address)].data;
    return (uint16_t)data[address & 0xF] << 8 | data[(address + 1) & 0xF];
  }
  return read(address, 2, instruction);
}

uint32_t Sh2Cache::read32_slow(uint32_t address, bool instruction)
{
  if ((address >> 29) == 6) {
    const auto &data = m_lines[line_index(address)][way_index(address)].data;
    return (uint32_t)data[address & 0xF] << 24 |
           (uint32_t)data[(address + 1) & 0xF] << 16 |
           (uint32_t)data[(address + 2) & 0xF] << 8 | data[(address + 3) & 0xF];
  }
  return read(address, 4, instruction);
}

void Sh2Cache::write8(uint32_t address, uint8_t value)
{
  if ((address >> 29) == 6) {
    auto &entry = m_lines[line_index(address)][way_index(address)];
    entry.data[address & 0xF] = value;
    if (entry.valid)
      entry.gen = next_gen();
    return;
  }
  write(address, 1, value << 24);
}

void Sh2Cache::write16(uint32_t address, uint16_t value)
{
  if ((address >> 29) == 6) {
    auto &entry = m_lines[line_index(address)][way_index(address)];
    auto &data = entry.data;
    data[address & 0xF] = value >> 8;
    data[(address + 1) & 0xF] = value;
    if (entry.valid)
      entry.gen = next_gen();
    return;
  }
  write(address, 2, value << 16);
}

void Sh2Cache::write32(uint32_t address, uint32_t value)
{
  if ((address >> 29) == 6) {
    auto &entry = m_lines[line_index(address)][way_index(address)];
    auto &data = entry.data;
    data[address & 0xF] = value >> 24;
    data[(address + 1) & 0xF] = value >> 16;
    data[(address + 2) & 0xF] = value >> 8;
    data[(address + 3) & 0xF] = value;
    if (entry.valid)
      entry.gen = next_gen();
    return;
  }
  write(address, 4, value);
}

}  // namespace generator
