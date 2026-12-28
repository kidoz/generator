// Characterization tests for generator::ui::VdpFrameRenderer
// (src/ui/common/vdp_frame_renderer.cpp), the paletted-scanline ->
// ARGB8888 conversion the windowed UI backends share.
//
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "generator.h"
#include "ui.h"
#include "uiplot.h"
#include "uiplot_cram.h"

#include "vdp_frame_renderer.hpp"

[[noreturn]] void ui_err(const char *msg, ...)
{
  fprintf(stderr, "ui_err: %s\n", msg);
  exit(1);
}

namespace {

constexpr unsigned int kWidth = generator::ui::VdpFrameRenderer::kMaxWidth;

/* A CRAM snapshot with every entry distinct, so a conversion that picked
 * the wrong index would produce the wrong colour rather than a coincidence.
 * CRAM is 64 words of 0000BBB0GGG0RRR0. */
struct Palette {
  Palette()
  {
    for (unsigned int i = 0; i < 64; i++) {
      cram[i] = (uint16_t)(((i & 7) << 1) |        /* red */
                           (((i >> 3) & 7) << 5) | /* green */
                           (((i >> 3) & 7) << 9)); /* blue */
    }
  }

  std::array<uint16_t, 64> cram{};
};

}  // namespace

TEST_CASE("palette conversion accepts byte-aligned input and partial groups",
          "[vdp-frame-renderer]")
{
  alignas(uint32_t) std::array<uint8_t, 7> pixels{0, 1, 2, 3, 4, 5, 0};
  generator::ui::VdpPalette palette;
  std::array<uint16_t, 64> cram{};
  cram.fill(0x000e);
  SECTION("16-bit output needs only 16-bit alignment")
  {
    alignas(uint32_t) std::array<uint16_t, 7> row{};
    row.fill(0xDEAD);
    palette.update16(cram, 11, 5, 0, 6);
    palette.convert(std::span{pixels}.subspan(1, 5), row.data() + 1);
    CHECK(row.front() == 0xDEAD);
    CHECK(row.back() == 0xDEAD);
    for (unsigned int i = 1; i <= 5; i++)
      CHECK(row[i] == 0xf800u);
  }
  SECTION("32-bit output includes the final pixel")
  {
    std::array<uint32_t, 7> row{};
    row.fill(0xDEADBEEF);
    palette.update(cram);
    palette.convert(std::span{pixels}.subspan(1, 5), row.data() + 1);
    CHECK(row.front() == 0xDEADBEEF);
    CHECK(row.back() == 0xDEADBEEF);
    for (unsigned int i = 1; i <= 5; i++)
      CHECK(row[i] == 0xff0000u);
  }
}

TEST_CASE("render_pushed converts a full-width line", "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);
  std::array<uint8_t, kWidth> pixels{};
  for (unsigned int x = 0; x < kWidth; x++)
    pixels[x] = (uint8_t)(x & 0x3F);

  std::array<uint32_t, kWidth> row{};
  renderer.render_pushed(0, pixels, row.data());

  REQUIRE(renderer.field_width() == kWidth);
  REQUIRE(renderer.field_lines() == 1);
}

/* The core stores CRAM as 16-bit words, so the palette cache has to read
 * words. It used to be handed a byte pointer instead, which on a
 * little-endian host swapped red with blue and zeroed green -- a
 * whole-screen colour fault that no other test would have caught. */
TEST_CASE("render_pushed maps each CRAM channel to the right output channel",
          "[vdp-frame-renderer]")
{

  /* One pure channel each, at full level: 0000_BBB0_GGG0_RRR0. */
  std::array<uint16_t, 64> cram{};
  cram[1] = 0x000E; /* red  */
  cram[2] = 0x00E0; /* green */
  cram[3] = 0x0E00; /* blue */

  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(cram);
  std::array<uint8_t, 4> pixels{0, 1, 2, 3};
  std::array<uint32_t, 4> row{};

  renderer.render_pushed(0, pixels, row.data());

  REQUIRE((row[1] & 0x00FFFFFFU) == 0x00FF0000U); /* red only   */
  REQUIRE((row[2] & 0x00FFFFFFU) == 0x0000FF00U); /* green only */
  REQUIRE((row[3] & 0x00FFFFFFU) == 0x000000FFU); /* blue only  */
}

TEST_CASE("render_pushed expands every three-bit channel level to eight bits",
          "[vdp-frame-renderer]")
{

  std::array<uint16_t, 64> cram{};
  for (unsigned int level = 0; level < 8; level++)
    cram[level] = (uint16_t)(level << 1);

  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(cram);
  std::array<uint8_t, 8> pixels{0, 1, 2, 3, 4, 5, 6, 7};
  std::array<uint32_t, 8> row{};
  constexpr std::array<uint8_t, 8> expected{0, 36, 73, 109, 146, 182, 219, 255};

  renderer.render_pushed(0, pixels, row.data());

  for (unsigned int level = 0; level < expected.size(); level++)
    REQUIRE(((row[level] >> 16) & 0xFFU) == expected[level]);
}

TEST_CASE("render_pushed forces every converted pixel opaque",
          "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);
  std::array<uint8_t, kWidth> pixels{}; /* all index 0 -- the darkest entry */
  std::array<uint32_t, kWidth> row{};

  renderer.render_pushed(0, pixels, row.data());

  for (unsigned int x = 0; x < kWidth; x++)
    REQUIRE((row[x] & 0xFF000000U) == 0xFF000000U);
}

TEST_CASE("render_pushed takes its width from the pushed span",
          "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);

  std::array<uint8_t, 256> narrow{};
  std::array<uint32_t, kWidth> row{};
  row.fill(0xDEADBEEF);

  renderer.render_pushed(0, narrow, row.data());

  REQUIRE(renderer.field_width() == 256);

  /* Pixels past the field are the backend's to manage; the renderer must
     not touch them. */
  for (unsigned int x = 256; x < kWidth; x++)
    REQUIRE(row[x] == 0xDEADBEEF);
}

TEST_CASE("render_pushed clamps a span wider than a field",
          "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);

  std::array<uint8_t, kWidth * 2> oversized{};
  std::array<uint32_t, kWidth> row{};

  renderer.render_pushed(0, oversized, row.data());

  REQUIRE(renderer.field_width() == kWidth);
}

TEST_CASE("render_pushed tolerates a null destination and an empty span",
          "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);
  std::array<uint8_t, kWidth> pixels{};
  std::array<uint32_t, kWidth> row{};

  renderer.render_pushed(0, pixels, nullptr);
  renderer.render_pushed(0, std::span<const uint8_t>{}, row.data());

  REQUIRE(renderer.field_lines() == 0);
}

TEST_CASE("end_field reports the tallest line and resets the latch",
          "[vdp-frame-renderer]")
{
  Palette palette;
  generator::ui::VdpFrameRenderer renderer;
  renderer.set_palette(palette.cram);
  std::array<uint8_t, kWidth> pixels{};
  std::array<uint32_t, kWidth> row{};

  for (int line = 0; line < 224; line++)
    renderer.render_pushed(line, pixels, row.data());

  REQUIRE(renderer.end_field() == 224);
  REQUIRE(renderer.field_lines() == 0);
  REQUIRE(renderer.field_width() == 0);

  /* A field the core cut short publishes only the rows it produced. */
  for (int line = 0; line < 10; line++)
    renderer.render_pushed(line, pixels, row.data());

  REQUIRE(renderer.end_field() == 10);
}

TEST_CASE("render_pushed_rgba copies final colors and forces opaque alpha",
          "[vdp-frame-renderer]")
{
  generator::ui::VdpFrameRenderer renderer;
  constexpr std::array<uint32_t, 2> pixels{0x00112233, 0x80445566};
  std::array<uint32_t, 4> row{};
  row.fill(0xDEADBEEF);

  renderer.render_pushed_rgba(3, pixels, row.data());

  CHECK(row[0] == 0xFF112233);
  CHECK(row[1] == 0xFF445566);
  CHECK(row[2] == 0xDEADBEEF);
  CHECK(renderer.field_width() == 2);
  CHECK(renderer.field_lines() == 4);
  CHECK(renderer.end_field() == 4);
}

TEST_CASE("Renderers retain independent palettes between fields",
          "[vdp-frame-renderer]")
{
  generator::ui::VdpFrameRenderer red, blue;
  std::array<uint16_t, 64> cram{};
  cram[0] = 0x000e;
  red.set_palette(cram);
  cram[0] = 0x0e00;
  blue.set_palette(cram);
  const std::array<uint8_t, 3> pixels{0, 64, 128};
  std::array<uint32_t, 3> row{};
  red.render_pushed(0, pixels, row.data());
  CHECK(row[0] == 0xffff0000);
  CHECK(row[1] == 0xffff1010);
  CHECK(row[2] == 0xff7f0000);
  blue.render_pushed(0, pixels, row.data());
  CHECK(row[0] == 0xff0000ff);
}
