/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <vector>

namespace generator {

enum class FileReadError {
  Io,
  TooLarge
};

std::expected<std::vector<uint8_t>, FileReadError>
read_bounded_file(const std::filesystem::path &path, std::size_t limit);

}  // namespace generator
