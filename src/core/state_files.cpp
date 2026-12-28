/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "state_files.hpp"
#include "bounded_file.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cerrno>

#if defined(_WIN32)
#include <atomic>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace generator {

uint64_t state_fnv1a64(std::span<const uint8_t> data)
{
  uint64_t hash = 0xcbf29ce484222325ULL;
  for (const uint8_t byte : data) {
    hash ^= byte;
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

std::filesystem::path state_user_data_dir()
{
  std::filesystem::path base;
#if defined(_WIN32)
  const char *local = std::getenv("LOCALAPPDATA");
  if (local != nullptr && *local != '\0') {
    base = local;
  }
#endif
  if (base.empty()) {
    const char *xdg = std::getenv("XDG_DATA_HOME");
    if (xdg != nullptr && *xdg != '\0') {
      base = xdg;
    }
  }
  if (base.empty()) {
#if defined(_WIN32)
    const char *home = std::getenv("USERPROFILE");
    if (home != nullptr && *home != '\0') {
      base = home;
    }
#else
    const char *home = std::getenv("HOME");
    if (home != nullptr && *home != '\0') {
      base = std::filesystem::path(home) / ".local" / "share";
    }
#endif
  }
  return base;
}

std::filesystem::path state_media_dir(uint64_t media_id)
{
  const std::filesystem::path base = state_user_data_dir();
  if (base.empty()) {
    return {};
  }
  char id[17];
  std::snprintf(id, sizeof(id), "%016llx", (unsigned long long)media_id);
  return base / "generator" / "states" / id;
}

std::filesystem::path state_slot_file(uint64_t media_id, int slot)
{
  const auto dir = state_media_dir(media_id);
  if (dir.empty()) {
    return {};
  }
  return dir / ("slot" + std::to_string(slot) + ".gst");
}

std::filesystem::path state_battery_file(uint64_t media_id,
                                         std::string_view filename)
{
  const auto dir = state_media_dir(media_id);
  if (dir.empty()) {
    return {};
  }
  return dir / filename;
}

std::expected<std::vector<uint8_t>, StateError>
state_read_bounded(const std::filesystem::path &path, std::uintmax_t max_bytes)
{
  auto bytes = read_bounded_file(path, max_bytes);
  if (!bytes)
    return std::unexpected(bytes.error() == FileReadError::TooLarge
                               ? StateError::Corrupt
                               : StateError::Io);
  return std::move(*bytes);
}

std::expected<void, StateError>
state_write_atomic(const std::filesystem::path &path,
                   std::span<const uint8_t> bytes)
{
  std::filesystem::path temp;
  std::FILE *out = nullptr;
#if defined(_WIN32)
  static std::atomic<unsigned long long> sequence{0};
  do {
    temp = path;
    temp += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(sequence.fetch_add(1));
    out = _wfopen(temp.c_str(), L"wbx");
  } while (!out && errno == EEXIST);
#else
  std::string name = path.string() + ".tmp.XXXXXX";
  const int fd = ::mkstemp(name.data());
  if (fd < 0)
    return std::unexpected(StateError::Io);
  temp = name;
  out = ::fdopen(fd, "wb");
  if (!out) {
    ::close(fd);
    ::unlink(temp.c_str());
  }
#endif
  if (!out)
    return std::unexpected(StateError::Io);

  bool ok = (bytes.empty() ||
             std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size()) &&
            std::fflush(out) == 0;
#if defined(_WIN32)
  ok = ok && _commit(_fileno(out)) == 0;
#else
  ok = ok && ::fsync(fd) == 0;
#endif
  if (std::fclose(out) != 0)
    ok = false;
#if defined(_WIN32)
  if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    return {};
#else
  if (ok && ::rename(temp.c_str(), path.c_str()) == 0)
    return {};
#endif
  std::error_code ec;
  std::filesystem::remove(temp, ec);
  return std::unexpected(StateError::Io);
}

std::expected<void, StateError> read_battery(const std::filesystem::path &path,
                                             std::span<uint8_t> ram)
{
  if (path.empty())
    return std::unexpected(StateError::NoSlot);
  std::error_code ec;
  if (!std::filesystem::exists(path, ec))
    return std::unexpected(ec ? StateError::Io : StateError::NoSlot);
  auto bytes = state_read_bounded(path, ram.size());
  if (!bytes)
    return std::unexpected(bytes.error());
  if (bytes->size() != ram.size())
    return std::unexpected(StateError::Corrupt);
  std::ranges::copy(*bytes, ram.begin());
  return {};
}

std::expected<void, StateError>
prepare_state_directory(const std::filesystem::path &path)
{
  if (path.empty())
    return std::unexpected(StateError::Io);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec)
    return std::unexpected(StateError::Io);
#if !defined(_WIN32)
  std::filesystem::permissions(path.parent_path(),
                               std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, ec);
  if (ec)
    return std::unexpected(StateError::Io);
#endif
  return {};
}

std::expected<void, StateError> write_battery(const std::filesystem::path &path,
                                              std::span<const uint8_t> ram)
{
  if (auto ready = prepare_state_directory(path); !ready)
    return ready;
  return state_write_atomic(path, ram);
}

std::vector<uint8_t> state_serialize(std::span<const StateChunk> chunks)
{
  std::vector<StateChunk> with_checksum;
  with_checksum.reserve(chunks.size() + 1);
  with_checksum.insert(with_checksum.end(), chunks.begin(), chunks.end());
  with_checksum.push_back(
      StateChunk{fourcc("CHKS"), std::vector<uint8_t>(4, 0)});

  std::vector<uint8_t> blob = StateV3::serialize(with_checksum);
  const uint32_t checksum = state_crc32(
      std::span<const uint8_t>{blob.data(), blob.size() - sizeof(uint32_t)});
  const size_t checksum_at = blob.size() - sizeof(uint32_t);
  for (size_t i = 0; i < sizeof(uint32_t); i++) {
    blob[checksum_at + i] = (uint8_t)((checksum >> (8 * i)) & 0xFF);
  }
  return blob;
}

}  // namespace generator
