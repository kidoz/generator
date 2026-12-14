/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "segacd/sega_cd.hpp"
#include "state_files.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace generator {

std::filesystem::path Machine::battery_path() const
{
  const std::filesystem::path dir = rom_state_dir();
  if (dir.empty()) {
    return {};
  }
  return dir / "battery.sram";
}

void Machine::setup_sram()
{
  m_bus.disable_sram();
  m_sram.clear();

  /* External-memory header: "RA" at $1B0, type at $1B2, then inclusive
   * start/end addresses at $1B4/$1B8. */
  if (m_rom.size() < 0x1BC || m_rom[0x1B0] != 'R' || m_rom[0x1B1] != 'A') {
    return;
  }
  const uint8_t sram_type = m_rom[0x1B2];
  if ((sram_type & 0x48) != 0x48) { /* not battery-backed SRAM */
    return;
  }
  const uint32_t start = (uint32_t)m_rom[0x1B4] << 24 |
                         (uint32_t)m_rom[0x1B5] << 16 |
                         (uint32_t)m_rom[0x1B6] << 8 | m_rom[0x1B7];
  const uint32_t end = (uint32_t)m_rom[0x1B8] << 24 |
                       (uint32_t)m_rom[0x1B9] << 16 |
                       (uint32_t)m_rom[0x1BA] << 8 | m_rom[0x1BB];
  if (end >= start && (uint64_t)end - start < 0x10000) {
    const uint32_t size = end - start + 1;
    m_sram.assign(size, 0);
    m_bus.enable_sram(m_sram.data(), start, size, true);
    m_logger->log(LogLevel::Verbose, "SRAM enabled");
  }
}

std::expected<void, StateError> Machine::save_sram()
{
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }
  if (!m_sega_cd && m_sram.empty()) {
    return {};
  }
  std::filesystem::path path = battery_path();
  if (m_sega_cd && !path.empty())
    path.replace_filename("backup.bram");
  const auto ram = m_sega_cd ? std::span<uint8_t>(m_sega_cd->backup_ram())
                             : std::span<uint8_t>(m_sram);
  if (path.empty()) {
    return std::unexpected(StateError::Io);
  }

  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    return std::unexpected(StateError::Io);
  }
#if !defined(_WIN32)
  std::filesystem::permissions(path.parent_path(),
                               std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, ec);
  ec.clear();
#endif

  auto written = state_write_atomic(path, ram);
  if (!written) {
    return written;
  }
  m_bus.clear_sram_dirty();
  if (m_sega_cd)
    m_sega_cd->clear_backup_ram_dirty();
  return {};
}

std::expected<void, StateError> Machine::load_sram()
{
  if (m_rom.empty()) {
    return std::unexpected(StateError::NotLoaded);
  }
  if (!m_sega_cd && m_sram.empty()) {
    return {};
  }
  std::filesystem::path path = battery_path();
  if (m_sega_cd && !path.empty())
    path.replace_filename("backup.bram");
  const auto ram = m_sega_cd ? std::span<uint8_t>(m_sega_cd->backup_ram())
                             : std::span<uint8_t>(m_sram);
  if (path.empty()) {
    return std::unexpected(StateError::Io);
  }

  std::error_code ec;
  if (!std::filesystem::exists(path, ec) || ec) {
    return std::unexpected(StateError::NoSlot);
  }
  const auto file_size = std::filesystem::file_size(path, ec);
  if (ec || file_size != ram.size()) {
    return std::unexpected(StateError::Corrupt);
  }

  std::ifstream in{path, std::ios::binary};
  if (!in) {
    return std::unexpected(StateError::Io);
  }
  std::vector<uint8_t> bytes(ram.size());
  in.read(reinterpret_cast<char *>(bytes.data()),
          (std::streamsize)bytes.size());
  if (!in) {
    return std::unexpected(StateError::Io);
  }
  std::memcpy(ram.data(), bytes.data(), bytes.size());
  m_bus.clear_sram_dirty();
  if (m_sega_cd)
    m_sega_cd->clear_backup_ram_dirty();
  return {};
}

void Machine::flush_battery()
{
  const bool dirty = m_sega_cd ? m_sega_cd->backup_ram_dirty()
                               : m_bus.sram_dirty() && !m_sram.empty();
  if (!dirty) {
    return;
  }
  /* No home directory: nothing can be persisted, and retrying every
   * frame would not create one. */
  if (battery_path().empty()) {
    m_bus.clear_sram_dirty();
    if (m_sega_cd)
      m_sega_cd->clear_backup_ram_dirty();
    return;
  }
  if (save_sram()) {
    m_bus.clear_sram_dirty();
  }
}

void Machine::restore_battery()
{
  if (!m_sega_cd && m_sram.empty()) {
    return;
  }
  const auto loaded = load_sram();
  if (!loaded && loaded.error() != StateError::NoSlot) {
    m_logger->log(LogLevel::Verbose, "SRAM image ignored");
  }
}

}  // namespace generator
