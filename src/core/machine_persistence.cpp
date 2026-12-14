/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "segacd/sega_cd.hpp"
#include "x32/x32.hpp"
#include "state_files.hpp"

namespace generator {

std::filesystem::path Machine::battery_path() const
{
  return state_battery_file(rom_id(),
                            m_sega_cd ? "backup.bram" : "battery.sram");
}

std::span<uint8_t> Machine::battery_ram()
{
  return m_sega_cd ? std::span<uint8_t>(m_sega_cd->backup_ram())
                   : std::span<uint8_t>(m_sram);
}

void Machine::clear_battery_dirty()
{
  m_bus.clear_sram_dirty();
  if (m_sega_cd)
    m_sega_cd->clear_backup_ram_dirty();
}

std::expected<void, StateError> Machine::save_sram()
{
  if (!rom_loaded())
    return std::unexpected(StateError::NotLoaded);
  if (battery_ram().empty())
    return {};
  auto saved = write_battery(battery_path(), battery_ram());
  if (saved)
    clear_battery_dirty();
  return saved;
}

std::expected<void, StateError> Machine::load_sram()
{
  if (!rom_loaded())
    return std::unexpected(StateError::NotLoaded);
  if (battery_ram().empty())
    return {};
  auto loaded = read_battery(battery_path(), battery_ram());
  if (loaded)
    clear_battery_dirty();
  return loaded;
}

std::expected<void, StateError> Machine::flush_battery()
{
  const bool dirty =
      m_sega_cd ? m_sega_cd->backup_ram_dirty() : m_bus.sram_dirty();
  if (!dirty)
    return {};
  return save_sram();
}

}  // namespace generator
