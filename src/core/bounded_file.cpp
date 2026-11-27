/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "bounded_file.hpp"

#include <fstream>

namespace generator {

std::expected<std::vector<uint8_t>, FileReadError>
read_bounded_file(const std::filesystem::path &path, std::size_t limit)
{
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec)
    return std::unexpected(FileReadError::Io);
  if (size > limit)
    return std::unexpected(FileReadError::TooLarge);

  std::ifstream in{path, std::ios::binary};
  if (!in)
    return std::unexpected(FileReadError::Io);
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  if (size && !in.read(reinterpret_cast<char *>(bytes.data()),
                       static_cast<std::streamsize>(size)))
    return std::unexpected(FileReadError::Io);
  // Never grow the allocation if the file changed after the size lookup.
  if (in.peek() != std::ifstream::traits_type::eof())
    return std::unexpected(size == limit ? FileReadError::TooLarge
                                         : FileReadError::Io);
  if (in.bad())
    return std::unexpected(FileReadError::Io);
  return bytes;
}

}  // namespace generator
