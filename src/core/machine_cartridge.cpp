/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "machine.hpp"
#include "media_detect.hpp"

#include "state_files.hpp"
#include "segacd/sega_cd.hpp"
#include <algorithm>
#include <cstring>
#include <utility>

namespace generator {

namespace {
constexpr std::uintmax_t kMaxRomBytes = 32u * 1024u * 1024u;
constexpr size_t kMinRomBytes = 0x200;

bool has_rom_signature(std::span<const uint8_t> image, size_t offset)
{
  if (offset + 4 > image.size()) {
    return false;
  }
  const auto *signature = image.data() + offset;
  return std::memcmp(signature, "SEGA", 4) == 0 ||
         std::memcmp(signature, "ESAG", 4) == 0;
}

std::expected<std::vector<uint8_t>, std::string>
accept_rom(std::vector<uint8_t> rom)
{
  /* The copier-header strip can shrink a file that already passed the
   * input-size check. parse_rom_header reads through 0x1FF, so anything
   * shorter is rejected here instead of walking off the buffer. */
  if (rom.size() < kMinRomBytes) {
    return std::unexpected("ROM image is too small");
  }
  if (rom.size() > kMaxRomBytes) {
    return std::unexpected("ROM image is too large");
  }
  return rom;
}

std::expected<std::vector<uint8_t>, std::string>
normalize_rom(std::span<const uint8_t> image)
{
  if (image.size() > kMaxRomBytes) {
    return std::unexpected("ROM image is too large");
  }
  if (image.size() < kMinRomBytes) {
    return std::unexpected("ROM image is too small");
  }
  if (image[0] == 'P' && image[1] == 'K' &&
      ((image[2] == 0x03 && image[3] == 0x04) ||
       (image[2] == 0x05 && image[3] == 0x06) ||
       (image[2] == 0x07 && image[3] == 0x08))) {
    return std::unexpected(
        "ZIP archives are not supported; extract the ROM before loading");
  }

  const bool smd_header = image.size() > 10 && image[8] == 0xAA &&
                          image[9] == 0xBB && image[10] == 0x06;
  const bool smd_signature = image.size() > 0x2281 && image[0x280] == 'E' &&
                             image[0x281] == 'A' && image[0x2280] == 'S' &&
                             image[0x2281] == 'G';

  if (smd_header || smd_signature) {
    constexpr size_t kHeaderSize = 512;
    constexpr size_t kBlockSize = 16384;
    constexpr size_t kHalfBlock = kBlockSize / 2;
    if (image.size() < kHeaderSize + kBlockSize ||
        (image.size() - kHeaderSize) % kBlockSize != 0) {
      return std::unexpected("SMD ROM image is corrupt");
    }

    std::vector<uint8_t> rom(image.size() - kHeaderSize);
    const size_t blocks = rom.size() / kBlockSize;
    for (size_t block = 0; block < blocks; block++) {
      const size_t source = kHeaderSize + block * kBlockSize;
      const size_t target = block * kBlockSize;
      for (size_t byte = 0; byte < kHalfBlock; byte++) {
        rom[target + byte * 2] = image[source + kHalfBlock + byte];
        rom[target + byte * 2 + 1] = image[source + byte];
      }
    }
    return accept_rom(std::move(rom));
  }

  size_t offset = 0;
  if (image.size() > 0x300 && has_rom_signature(image, 0x300) &&
      !has_rom_signature(image, 0x100)) {
    offset = 512;
  }
  std::vector<uint8_t> rom(image.begin() + (std::ptrdiff_t)offset, image.end());

  if (rom.size() < kMinRomBytes) {
    return std::unexpected("ROM image is too small");
  }
  if (has_rom_signature(rom, 0x100) &&
      std::memcmp(rom.data() + 0x100, "ESAG", 4) == 0) {
    for (size_t byte = 0; byte + 1 < rom.size(); byte += 2) {
      std::swap(rom[byte], rom[byte + 1]);
    }
  }
  return accept_rom(std::move(rom));
}

void header_text(char *out, size_t out_size, const uint8_t *rom, size_t field,
                 size_t field_size)
{
  size_t end = field_size;
  while (end > 0 &&
         (rom[field + end - 1] == ' ' || rom[field + end - 1] == 0)) {
    end--;
  }
  size_t n = std::min(end, out_size - 1);
  std::memcpy(out, rom + field, n);
  out[n] = '\0';
}


struct CartridgeRam {
  uint32_t start = 0;
  std::vector<uint8_t> bytes;
};

CartridgeRam cartridge_ram(std::span<const uint8_t> rom)
{
  /* External-memory header: "RA" at $1B0, type at $1B2, then inclusive
   * start/end addresses at $1B4/$1B8. */
  if (rom.size() < 0x1BC || rom[0x1B0] != 'R' || rom[0x1B1] != 'A') {
    return {};
  }
  const uint8_t sram_type = rom[0x1B2];
  if ((sram_type & 0x48) != 0x48) { /* not battery-backed SRAM */
    return {};
  }
  const uint32_t start = (uint32_t)rom[0x1B4] << 24 |
                         (uint32_t)rom[0x1B5] << 16 |
                         (uint32_t)rom[0x1B6] << 8 | rom[0x1B7];
  const uint32_t end = (uint32_t)rom[0x1B8] << 24 | (uint32_t)rom[0x1B9] << 16 |
                       (uint32_t)rom[0x1BA] << 8 | rom[0x1BB];
  if (end >= start && (uint64_t)end - start < 0x10000) {
    const uint32_t size = end - start + 1;
    return {start, std::vector<uint8_t>(size)};
  }
  return {};
}
}  // namespace

std::expected<void, std::string> Machine::load_rom(std::string_view filename)
{
  auto data = read_media_file(filename);
  if (!data)
    return std::unexpected(data.error());
  return load_rom_mem(*data, filename);
}

std::expected<void, std::string>
Machine::load_rom_mem(std::span<const uint8_t> rom_data,
                      std::string_view filename)
{
  auto normalized = normalize_rom(rom_data);
  if (!normalized) {
    return std::unexpected(normalized.error());
  }

  if (!flush_battery())
    return std::unexpected("Could not save battery RAM for the current game");

  const auto id = state_fnv1a64(*normalized);
  auto ram = cartridge_ram(*normalized);
  auto target = m_sega_cd ? std::span<uint8_t>(m_sega_cd->backup_ram())
                          : std::span<uint8_t>(ram.bytes);
  if (!target.empty()) {
    const auto path =
        state_battery_file(id, m_sega_cd ? "backup.bram" : "battery.sram");
    auto restored = read_battery(path, target);
    if (!restored && restored.error() != StateError::NoSlot)
      return std::unexpected("Cannot restore battery RAM from " +
                             path.string());
  }

  /* Detach borrowed storage before either vector can reallocate. The new
   * cartridge starts from a cold machine on the next frame. */
  m_bus.attach_rom(nullptr, 0);
  m_bus.disable_sram();
  m_sram = std::move(ram.bytes);
  m_rom_id = id;
  m_rom = std::move(*normalized);
  parse_rom_header();
  if (!m_sram.empty())
    m_bus.enable_sram(m_sram.data(), ram.start, m_sram.size(), true);
  clear_battery_dirty();
  m_leafname = {};
  m_powered = false;
  m_halted = false;
  m_mclk_total = 0;
  m_frames = 0;
  if (!filename.empty()) {
    const std::string name(filename);
    const size_t slash = name.find_last_of("/\\");
    std::snprintf(m_leafname.data(), m_leafname.size(), "%s",
                  slash == std::string::npos ? name.c_str()
                                             : name.c_str() + slash + 1);
  }
  return {};
}

std::expected<void, StateError> Machine::unload_rom()
{
  if (auto saved = flush_battery(); !saved)
    return saved;
  m_rom_id = 0;
  m_bus.attach_rom(nullptr, 0);
  m_bus.disable_sram();
  m_sram.clear();
  m_rom.clear();
  m_cartinfo = {};
  m_leafname = {};
  m_powered = false;
  m_halted = false;
  return {};
}

bool Machine::rom_loaded() const
{
  return !m_rom.empty();
}

uint64_t Machine::rom_id() const
{
  return m_rom_id;
}

void Machine::parse_rom_header()
{
  const uint8_t *rom = m_rom.data();
  m_cartinfo = {};

  header_text(m_cartinfo.console, sizeof(m_cartinfo.console), rom, 0x100, 16);
  header_text(m_cartinfo.copyright, sizeof(m_cartinfo.copyright), rom, 0x110,
              16);
  header_text(m_cartinfo.name_domestic, sizeof(m_cartinfo.name_domestic), rom,
              0x120, 48);
  header_text(m_cartinfo.name_overseas, sizeof(m_cartinfo.name_overseas), rom,
              0x150, 48);

  if (rom[0x180] == 'G' && rom[0x181] == 'M') {
    m_cartinfo.prodtype = pt_game;
  } else if (rom[0x180] == 'A' && rom[0x181] == 'I') {
    m_cartinfo.prodtype = pt_education;
  } else {
    m_cartinfo.prodtype = pt_unknown;
  }

  header_text(m_cartinfo.version, sizeof(m_cartinfo.version), rom, 0x182, 12);
  m_cartinfo.checksum = (uint16_t)((uint16_t)rom[0x18E] << 8 | rom[0x18F]);
  header_text(m_cartinfo.memo, sizeof(m_cartinfo.memo), rom, 0x1C8, 28);

  for (size_t i = 0x1F0; i < 0x1FF; i++) {
    if (rom[i] == 'J') {
      m_cartinfo.flag_japan = 1;
    }
    if (rom[i] == 'U') {
      m_cartinfo.flag_usa = 1;
    }
    if (rom[i] == 'E') {
      m_cartinfo.flag_europe = 1;
    }
  }
  if (rom[0x1F0] >= '1' && rom[0x1F0] <= '9') {
    m_cartinfo.hardware = rom[0x1F0] - '0';
  } else if (rom[0x1F0] >= 'A' && rom[0x1F0] <= 'F') {
    m_cartinfo.hardware = rom[0x1F0] - 'A' + 10;
  }

  char *p = m_cartinfo.country;
  for (size_t i = 0x1F0;
       i < 0x200 && p < m_cartinfo.country + sizeof(m_cartinfo.country) - 1;
       i++) {
    if (rom[i] != 0 && rom[i] != 32) {
      *p++ = (char)rom[i];
    }
  }
  *p = '\0';

  /* Region: Europe-only headers boot as PAL; anything else as NTSC.
   * Japan-only headers boot on a domestic machine. */
  m_pal = m_cartinfo.flag_europe != 0 && m_cartinfo.flag_japan == 0 &&
          m_cartinfo.flag_usa == 0;
  m_domestic = m_cartinfo.flag_japan != 0 && m_cartinfo.flag_usa == 0 &&
               m_cartinfo.flag_europe == 0;
}

}  // namespace generator
