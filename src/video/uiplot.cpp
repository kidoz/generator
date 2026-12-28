/* SPDX-License-Identifier: GPL-2.0-or-later */

/* plotter routines for user interfaces - used by console and gtk */

#include <cstdio>
#include <cstdlib>

#include "generator.h"

#include "uiplot.h"

#include "xbrz_wrapper.h" /* xBRZ high-quality upscaling (self-guarded) */

/*** uiplot_render16_x1 - copy to screen with delta changes (16 bit) ***/

void uiplot_render16_x1(uint16 *linedata, uint16 *olddata, uint8 *screen,
                        unsigned int pixels)
{
  unsigned int ui;
  uint32 inval;

  for (ui = 0; ui < pixels >> 1; ui++) {
    /* do two words of input data at a time */
    inval = ((uint32 *)linedata)[ui];
    if (inval != ((uint32 *)olddata)[ui])
      ((uint32 *)screen)[ui] = inval;
  }
}

/*** uiplot_render32_x1 - copy to screen with delta changes (32 bit) ***/

void uiplot_render32_x1(uint32 *linedata, uint32 *olddata, uint8 *screen,
                        unsigned int pixels)
{
  unsigned int ui;
  uint32 inval;

  for (ui = 0; ui < pixels; ui++) {
    inval = linedata[ui];
    if (inval != olddata[ui])
      ((uint32 *)screen)[ui] = inval;
  }
}

/*** uiplot_render16_x2 - blow up screen image by two (16 bit) ***/

void uiplot_render16_x2(uint16 *linedata, uint16 *olddata, uint8 *screen,
                        unsigned int linewidth, unsigned int pixels)
{
  unsigned int ui;
  uint32 inval, outval, mask;
  uint8 *screen2 = screen + linewidth;

  mask = 0xffffffff;
  for (ui = 0; ui < pixels >> 1; ui++) {
    /* do two words of input data at a time */
    inval = ((uint32 *)linedata)[ui];
    if (olddata)
      mask = inval ^ ((uint32 *)olddata)[ui]; /* check for changed data */
    if (mask & 0xffff) {
      /* write first two words */
      outval = inval & 0xffff;
      outval |= outval << 16;
#ifdef WORDS_BIGENDIAN
      ((uint32 *)screen)[(ui << 1) + 1] = outval;
      ((uint32 *)screen2)[(ui << 1) + 1] = outval;
#else
      ((uint32 *)screen)[(ui << 1)] = outval;
      ((uint32 *)screen2)[(ui << 1)] = outval;
#endif
    }
    if (mask & 0xffff0000) {
      /* write second two words */
      outval = inval & 0xffff0000;
      outval |= outval >> 16;
#ifdef WORDS_BIGENDIAN
      ((uint32 *)screen)[(ui << 1)] = outval;
      ((uint32 *)screen2)[(ui << 1)] = outval;
#else
      ((uint32 *)screen)[(ui << 1) + 1] = outval;
      ((uint32 *)screen2)[(ui << 1) + 1] = outval;
#endif
    }
  }
}

/*** uiplot_render32_x2 - blow up screen image by two (32 bit) ***/

void uiplot_render32_x2(uint32 *linedata, uint32 *olddata, uint8 *screen,
                        unsigned int linewidth, unsigned int pixels)
{
  unsigned int ui;
  uint32 val;
  uint8 *screen2 = screen + linewidth;

  if (olddata) {
    for (ui = 0; ui < pixels; ui++) {
      val = linedata[ui];
      /* check for changed data */
      if (val != olddata[ui]) {
        ((uint32 *)screen)[(ui << 1) + 0] = val;
        ((uint32 *)screen)[(ui << 1) + 1] = val;
        ((uint32 *)screen2)[(ui << 1) + 0] = val;
        ((uint32 *)screen2)[(ui << 1) + 1] = val;
      }
    }
  } else {
    for (ui = 0; ui < pixels; ui++) {
      val = linedata[ui];
      ((uint32 *)screen)[(ui << 1) + 0] = val;
      ((uint32 *)screen)[(ui << 1) + 1] = val;
      ((uint32 *)screen2)[(ui << 1) + 0] = val;
      ((uint32 *)screen2)[(ui << 1) + 1] = val;
    }
  }
}

/*** uiplot_render16_x2h - blow up by two in horizontal direction
     only (16 bit) ***/

void uiplot_render16_x2h(uint16 *linedata, uint16 *olddata, uint8 *screen,
                         unsigned int pixels)
{
  unsigned int ui;
  uint32 inval, outval, mask;

  mask = 0xffffffff;
  for (ui = 0; ui < pixels >> 1; ui++) {
    /* do two words of input data at a time */
    inval = ((uint32 *)linedata)[ui];
    if (olddata)
      mask = inval ^ ((uint32 *)olddata)[ui]; /* check for changed data */
    if (mask & 0xffff) {
      /* write first two words */
      outval = inval & 0xffff;
      outval |= outval << 16;
#ifdef WORDS_BIGENDIAN
      ((uint32 *)screen)[(ui << 1) + 1] = outval;
#else
      ((uint32 *)screen)[(ui << 1)] = outval;
#endif
    }
    if (mask & 0xffff0000) {
      /* write second two words */
      outval = inval & 0xffff0000;
      outval |= outval >> 16;
#ifdef WORDS_BIGENDIAN
      ((uint32 *)screen)[(ui << 1)] = outval;
#else
      ((uint32 *)screen)[(ui << 1) + 1] = outval;
#endif
    }
  }
}

/*** uiplot_render32_x2h - blow up by two in horizontal direction
     only (32 bit) ***/

void uiplot_render32_x2h(uint32 *linedata, uint32 *olddata, uint8 *screen,
                         unsigned int pixels)
{
  unsigned int ui;
  uint32 val;

  for (ui = 0; ui < pixels; ui++) {
    val = linedata[ui];
    /* check for changed data */
    if (!olddata || val != olddata[ui]) {
      ((uint32 *)screen)[(ui << 1) + 0] = val;
      ((uint32 *)screen)[(ui << 1) + 1] = val;
    }
  }
}

/*** uiplot_irender16_weavefilter - take even and odd fields, filter and
     plot (16 bit) ***/

void uiplot_irender16_weavefilter(uint16 *evendata, uint16 *odddata,
                                  uint8 *screen, unsigned int pixels,
                                  int redshift, int greenshift, int blueshift)
{
  unsigned int ui;
  uint32 evenval, oddval, e_r, e_g, e_b, o_r, o_g, o_b;
  uint32 outval, w1, w2;

  for (ui = 0; ui < pixels >> 1; ui++) {
    evenval = ((uint32 *)evendata)[ui]; /* two words of input data */
    oddval = ((uint32 *)odddata)[ui];   /* two words of input data */
    e_r = (evenval >> redshift) & 0x001f001f;
    e_g = (evenval >> greenshift) & 0x001f001f;
    e_b = (evenval >> blueshift) & 0x001f001f;
    o_r = (oddval >> redshift) & 0x001f001f;
    o_g = (oddval >> greenshift) & 0x001f001f;
    o_b = (oddval >> blueshift) & 0x001f001f;
    outval = (((e_r + o_r) >> 1) & 0x001f001f) << redshift |
             (((e_g + o_g) >> 1) & 0x001f001f) << greenshift |
             (((e_b + o_b) >> 1) & 0x001f001f) << blueshift;
    w1 = (outval & 0xffff);
    w1 |= w1 << 16;
    w2 = outval & 0xffff0000;
    w2 |= w2 >> 16;
#ifdef WORDS_BIGENDIAN
    ((uint32 *)screen)[(ui << 1)] = w2;
    ((uint32 *)screen)[(ui << 1) + 1] = w1;
#else
    ((uint32 *)screen)[(ui << 1)] = w1;
    ((uint32 *)screen)[(ui << 1) + 1] = w2;
#endif
  }
}

/*** uiplot_irender32_weavefilter - take even and odd fields, filter and
     plot (32 bit) ***/

void uiplot_irender32_weavefilter(uint32 *evendata, uint32 *odddata,
                                  uint8 *screen, unsigned int pixels)
{
  unsigned int ui;
  uint32 evenval, oddval;

  for (ui = 0; ui < pixels; ui++) {
    evenval = evendata[ui];
    oddval = odddata[ui];
    /* with 32-bit data we know that there are no touching bits */
    ((uint32 *)screen)[(ui << 1) + 0] = (evenval >> 1) + (oddval >> 1);
    ((uint32 *)screen)[(ui << 1) + 1] = (evenval >> 1) + (oddval >> 1);
  }
}

/*** Scale2x/EPX Upscaling Algorithm ***/

/* Scale2x algorithm (also known as EPX or AdvMAME2x)
   Originally developed by Eric Johnston (EPX, 1992) for LucasArts
   Reimplemented as Scale2x by Andrea Mazzoleni (2001) for AdvanceMAME

   Algorithm: For each source pixel, examine its 4 neighbors (N, S, E, W)

        N
      W C E
        S

   The center pixel C generates 4 output pixels (E0, E1, E2, E3):
      E0 E1
      E2 E3

   Rules:
   - E0 = (W == N && W != S && W != E) ? W : C
   - E1 = (N == E && N != W && N != S) ? N : C
   - E2 = (W == S && W != N && W != E) ? W : C
   - E3 = (S == E && S != W && S != N) ? S : C

   This preserves diagonal edges while smoothing jaggy lines.
*/

/* Scale2x for full frame (32-bit) - processes entire 2D image at once
   src_pitch and dst_pitch are in bytes (stride of source/dest buffers) */
void uiplot_scale2x_frame32(uint32 *srcdata, uint32 *dstdata,
                            unsigned int src_width, unsigned int src_height,
                            unsigned int src_pitch, unsigned int dst_pitch)
{
  unsigned int x, y;
  uint32 *dst_line1, *dst_line2;
  uint32 N, S, E, W, C;
  uint32 E0, E1, E2, E3;
  unsigned int src_stride = src_pitch / 4; /* Convert bytes to pixels */
  unsigned int dst_stride = dst_pitch / 4;

  for (y = 0; y < src_height; y++) {
    dst_line1 = dstdata + (y * 2) * dst_stride;
    dst_line2 = dstdata + (y * 2 + 1) * dst_stride;

    for (x = 0; x < src_width; x++) {
      C = srcdata[y * src_stride + x];

      /* Get neighbors (with boundary checks) */
      N = (y > 0) ? srcdata[(y - 1) * src_stride + x] : C;
      S = (y < src_height - 1) ? srcdata[(y + 1) * src_stride + x] : C;
      W = (x > 0) ? srcdata[y * src_stride + (x - 1)] : C;
      E = (x < src_width - 1) ? srcdata[y * src_stride + (x + 1)] : C;

      /* Apply Scale2x rules */
      E0 = (W == N && W != S && W != E) ? W : C;
      E1 = (N == E && N != W && N != S) ? N : C;
      E2 = (W == S && W != N && W != E) ? W : C;
      E3 = (S == E && S != W && S != N) ? S : C;

      /* Write 2x2 output pixels */
      dst_line1[x * 2] = E0;
      dst_line1[x * 2 + 1] = E1;
      dst_line2[x * 2] = E2;
      dst_line2[x * 2 + 1] = E3;
    }
  }
}

/* Scale3x for full frame (32-bit) - EPX/Scale3x variant */
void uiplot_scale3x_frame32(uint32 *srcdata, uint32 *dstdata,
                            unsigned int src_width, unsigned int src_height,
                            unsigned int src_pitch, unsigned int dst_pitch)
{
  unsigned int x, y;
  unsigned int src_stride = src_pitch / 4; /* Convert bytes to pixels */
  uint32 *dst_line1, *dst_line2, *dst_line3;
  uint32 B, D, E, F, H;
  uint32 E0, E1, E2, E3, E4, E5, E6, E7, E8;

  for (y = 0; y < src_height; y++) {
    dst_line1 = dstdata + (y * 3) * (dst_pitch / 4);
    dst_line2 = dstdata + (y * 3 + 1) * (dst_pitch / 4);
    dst_line3 = dstdata + (y * 3 + 2) * (dst_pitch / 4);

    for (x = 0; x < src_width; x++) {
      // This variant samples the center and four direct neighbors.
      E = srcdata[y * src_stride + x];
      B = (y > 0) ? srcdata[(y - 1) * src_stride + x] : E;
      D = (x > 0) ? srcdata[y * src_stride + (x - 1)] : E;
      F = (x < src_width - 1) ? srcdata[y * src_stride + (x + 1)] : E;
      H = (y < src_height - 1) ? srcdata[(y + 1) * src_stride + x] : E;

      /* Apply Scale3x rules (simplified)
         E0 E1 E2
         E3 E4 E5
         E6 E7 E8
      */
      E0 = (D == B && D != H && D != F) ? D : E;
      E1 = ((D == B && D != H && D != F) || (B == F && B != D && B != H)) ? B
                                                                          : E;
      E2 = (B == F && B != D && B != H) ? F : E;
      E3 = ((D == B && D != H && D != F) || (D == H && D != B && D != F)) ? D
                                                                          : E;
      E4 = E;
      E5 = ((B == F && B != D && B != H) || (F == H && F != B && F != D)) ? F
                                                                          : E;
      E6 = (D == H && D != B && D != F) ? D : E;
      E7 = ((D == H && D != B && D != F) || (H == F && H != D && H != B)) ? H
                                                                          : E;
      E8 = (H == F && H != D && H != B) ? F : E;

      /* Write 3x3 output pixels */
      dst_line1[x * 3] = E0;
      dst_line1[x * 3 + 1] = E1;
      dst_line1[x * 3 + 2] = E2;
      dst_line2[x * 3] = E3;
      dst_line2[x * 3 + 1] = E4;
      dst_line2[x * 3 + 2] = E5;
      dst_line3[x * 3] = E6;
      dst_line3[x * 3 + 1] = E7;
      dst_line3[x * 3 + 2] = E8;
    }
  }
}

/* Scale4x for full frame (32-bit) - Double application of Scale2x
   temp: Pre-allocated intermediate buffer (must be at least src_width*2 *
   src_height*2 * 4 bytes) */
void uiplot_scale4x_frame32(uint32 *srcdata, uint32 *dstdata, uint32 *temp,
                            unsigned int src_width, unsigned int src_height,
                            unsigned int src_pitch, unsigned int dst_pitch)
{
  /* Scale4x = Scale2x applied twice
     First: src -> temp (2x)
     Second: temp -> dst (2x again = 4x total) */

  unsigned int temp_width = src_width * 2;
  unsigned int temp_height = src_height * 2;
  unsigned int temp_pitch = temp_width * 4; /* Temp buffer is packed */

  /* First pass: Scale2x from src to temp */
  uiplot_scale2x_frame32(srcdata, temp, src_width, src_height, src_pitch,
                         temp_pitch);

  /* Second pass: Scale2x from temp to dst */
  uiplot_scale2x_frame32(temp, dstdata, temp_width, temp_height, temp_pitch,
                         dst_pitch);
}

/*** xBRZ High-Quality Upscaling Algorithm ***/

/* xBRZ upscaling - wraps the C++ xBRZ library
   xBRZ provides significantly better quality than Scale2x/3x/4x by using:
   - Gradient analysis for smoother edges
   - Advanced edge detection with multi-directional blending
   - Color distance calculations in YCbCr color space
   - Preserves fine pixel art details while smoothing diagonals

   Trade-off: Slightly slower than Scale2x (~2-3x computational cost)
   but still maintains 60 FPS on modern CPUs */

void uiplot_xbrz_frame32(int factor, uint32 *srcdata, uint32 *dstdata,
                         unsigned int src_width, unsigned int src_height)
{
  if (factor < 2 || factor > 6) {
    return; /* Invalid scale factor */
  }

  /* Call the C++ xBRZ library through our C wrapper */
  xbrz_scale(factor, srcdata, dstdata, src_width, src_height);
}
