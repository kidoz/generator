/* SPDX-License-Identifier: GPL-2.0-or-later */

/* gtk options loading/saving */

#define _GNU_SOURCE 1
#define _BSD_SOURCE 1
#define __EXTENSIONS__ 1

#include <cstdio>
#include <cstring>
#include <cerrno>
#include <cstdlib>

#include "generator.h"
#include "gtkopts.h"

t_conf *gtkopts_conf = nullptr;

static const char *gtkopts_default(const char *key);

#define CONFLINELEN 1024

typedef struct {
  const char *key;
  const char *vals;
  const char *def;
  const char *desc;
} t_opts;

/* *INDENT-OFF* */

static t_opts gtkopts_opts[] = {
    {"view", "100, 200", "100", "view mode to use in percent"},
    {"region", "domestic, overseas", "overseas", "hardware region"},
    {"videostd", "ntsc, pal", "ntsc", "video standard"},
    {"autodetect", "on, off", "on", "automatic region, videostd detection"},
    {"plotter", "line, cell", "line",
     "plotter style - line is slower but much more accurate"},
    {"interlace", "bob, weave, weave-filter", "weave-filter",
     "style of de-interlacing to use in 200% view mode"},
    {"frameskip", "auto, 1..10", "auto",
     "skip frames to keep up - auto setting needs sound turned on"},
    {"hborder", "0..32", "8",
     "horizontal over-scan border surrounding main playing area"},
    {"vborder", "0..32", "8",
     "vertical retrace border surrounding main playing area"},
    {"sound", "on, off", "on",
     "sound system toggle, also turns off fm and psg (not z80)"},
    {"z80", "on, off", "on", "z80 cpu"},
    {"fm", "on, off", "on", "frequency modulation sound generation"},
    {"psg", "on, off", "on", "programmable sound generation"},
    {"sound_minfields", "integer", "5",
     "try to buffer this many fields of sound"},
    {"sound_maxfields", "integer", "10",
     "maximum buffered sound fields before blocking (waiting)"},
    {"audio_driver", "auto, pulseaudio, pipewire, alsa, jack, dummy", "auto",
     "Preferred SDL audio backend (auto = SDL default)"},
    {"audio_volume", "0-100", "100", "Playback volume in percent"},
    {"audio_mute", "on, off", "off", "Mute playback without changing volume"},
    {"sega_cd_bios", "local file path", "", "Sega CD BIOS file (128 KiB)"},
    {"sega_cd_region", "japan, north-america, europe", "japan",
     "Region of the selected Sega CD BIOS"},
    {"x32_master_boot", "local file path", "", "32X master SH-2 boot ROM"},
    {"x32_slave_boot", "local file path", "", "32X slave SH-2 boot ROM"},
    {"loglevel", "integer (0-7)", "1", "logging level"},
    {"debugsound", "on, off", "off", "extra sound debug logging"},
    {"statusbar", "on, off", "off", "status bar on main window (fps counter)"},
    {"key1_a", "gdk keysym", "a", "keyboard player 1 'A' button"},
    {"key1_b", "gdk keysym", "s", "keyboard player 1 'B' button"},
    {"key1_c", "gdk keysym", "d", "keyboard player 1 'C' button"},
    {"key1_up", "gdk keysym", "Up", "keyboard player 1 up"},
    {"key1_down", "gdk keysym", "Down", "keyboard player 1 down"},
    {"key1_left", "gdk keysym", "Left", "keyboard player 1 left"},
    {"key1_right", "gdk keysym", "Right", "keyboard player 1 right"},
    {"key1_start", "gdk keysym", "Return", "keyboard player 1 start button"},
    {"key1_x", "gdk keysym", "z", "keyboard player 1 'X' button"},
    {"key1_y", "gdk keysym", "x", "keyboard player 1 'Y' button"},
    {"key1_z", "gdk keysym", "c", "keyboard player 1 'Z' button"},
    {"key1_mode", "gdk keysym", "Tab", "keyboard player 1 mode button"},
    {"key2_a", "gdk keysym", "KP_Divide", "keyboard player 2 'A' button"},
    {"key2_b", "gdk keysym", "KP_Multiply", "keyboard player 2 'B' button"},
    {"key2_c", "gdk keysym", "KP_Subtract", "keyboard player 2 'C' button"},
    {"key2_up", "gdk keysym", "KP_8", "keyboard player 2 up"},
    {"key2_down", "gdk keysym", "KP_5", "keyboard player 2 down"},
    {"key2_left", "gdk keysym", "KP_4", "keyboard player 2 left"},
    {"key2_right", "gdk keysym", "KP_6", "keyboard player 2 right"},
    {"key2_start", "gdk keysym", "KP_Enter", "keyboard player 2 start button"},
    {"key2_x", "gdk keysym", "u", "keyboard player 2 'X' button"},
    {"key2_y", "gdk keysym", "i", "keyboard player 2 'Y' button"},
    {"key2_z", "gdk keysym", "o", "keyboard player 2 'Z' button"},
    {"key2_mode", "gdk keysym", "Shift_R", "keyboard player 2 mode button"},
    {"gp1_up", "sdl gamepad button", "dpup", "gamepad player 1 up"},
    {"gp1_down", "sdl gamepad button", "dpdown", "gamepad player 1 down"},
    {"gp1_left", "sdl gamepad button", "dpleft", "gamepad player 1 left"},
    {"gp1_right", "sdl gamepad button", "dpright", "gamepad player 1 right"},
    {"gp1_a", "sdl gamepad button", "a", "gamepad player 1 'A' button"},
    {"gp1_b", "sdl gamepad button", "b", "gamepad player 1 'B' button"},
    {"gp1_c", "sdl gamepad button", "x", "gamepad player 1 'C' button"},
    {"gp1_start", "sdl gamepad button", "start",
     "gamepad player 1 start button"},
    {"gp1_x", "sdl gamepad button", "leftshoulder",
     "gamepad player 1 'X' button"},
    {"gp1_y", "sdl gamepad button", "rightshoulder",
     "gamepad player 1 'Y' button"},
    {"gp1_z", "sdl gamepad button", "leftstick", "gamepad player 1 'Z' button"},
    {"gp1_mode", "sdl gamepad button", "rightstick",
     "gamepad player 1 mode button"},
    {"gp2_up", "sdl gamepad button", "dpup", "gamepad player 2 up"},
    {"gp2_down", "sdl gamepad button", "dpdown", "gamepad player 2 down"},
    {"gp2_left", "sdl gamepad button", "dpleft", "gamepad player 2 left"},
    {"gp2_right", "sdl gamepad button", "dpright", "gamepad player 2 right"},
    {"gp2_a", "sdl gamepad button", "a", "gamepad player 2 'A' button"},
    {"gp2_b", "sdl gamepad button", "b", "gamepad player 2 'B' button"},
    {"gp2_c", "sdl gamepad button", "x", "gamepad player 2 'C' button"},
    {"gp2_start", "sdl gamepad button", "start",
     "gamepad player 2 start button"},
    {"gp2_x", "sdl gamepad button", "leftshoulder",
     "gamepad player 2 'X' button"},
    {"gp2_y", "sdl gamepad button", "rightshoulder",
     "gamepad player 2 'Y' button"},
    {"gp2_z", "sdl gamepad button", "leftstick", "gamepad player 2 'Z' button"},
    {"gp2_mode", "sdl gamepad button", "rightstick",
     "gamepad player 2 mode button"},
    {"aviframeskip", "integer", "2", "AVI forced skip, e.g. 2 is 30fps"},
    {"aviformat", "rgb, jpeg", "jpeg", "Type of output to be written to AVI"},
    {"jpegquality", "0-100", "100",
     "JPEG quality - 100 is least compression but best picture"},
    {"lowpassfilter", "0-100", "50",
     "Low-pass sound filter - 0 turns it off, 100 filters too much"},
    {"video_aspect", "tv, pixels, stretch", "tv", "Display aspect ratio"},
    {"video_scaling", "fit, integer", "fit", "Picture scaling mode"},
    {"video_sampling", "nearest, linear", "nearest",
     "Texture sampling when resizing"},
    {"scaler",
     "none, scale2x, scale3x, scale4x, xbrz2x, xbrz3x, xbrz4x, xbrz5x, xbrz6x",
     "none", "Video upscaling filter (xBRZ is higher quality but slower)"},
    {"audio_samplerate", "44100, 48000, 96000", "48000",
     "Audio output sample rate in Hz (higher = better quality)"},
    {"audio_oversampling", "1, 2, 4", "2",
     "Internal oversampling factor (higher = less aliasing, more CPU)"},
    {"audio_hqfilter", "on, off", "on",
     "High-quality multi-stage audio filtering"},
    {"audio_dither", "none, rectangular, triangular", "triangular",
     "Dithering mode for 16-bit output (triangular recommended)"},
    {nullptr, nullptr, nullptr, nullptr}};

/* *INDENT-ON* */

int gtkopts_load(const char *file)
{
  char buffer[CONFLINELEN];
  FILE *fd;
  char *a, *p, *q, *t;
  int line = 0;
  t_conf *conf, *confi;

  if ((fd = fopen(file, "r")) == nullptr) {
    fprintf(stderr, "%s: unable to open conf '%s' for reading: %s\n", PACKAGE,
            file, strerror(errno));
    return -1;
  }
  while (fgets(buffer, CONFLINELEN, fd)) {
    line++;
    if (buffer[strlen(buffer) - 1] != '\n') {
      fprintf(stderr, "%s: line %d too long in conf file, ignoring.\n", PACKAGE,
              line);
      while ((a = fgets(buffer, CONFLINELEN, fd))) {
        if (buffer[strlen(buffer) - 1] == '\n')
          break;
      }
      if (!a)
        goto finished;
      continue;
    }
    buffer[strlen(buffer) - 1] = '\0';
    /* remove whitespace off start and end */
    p = buffer + strlen(buffer) - 1;
    while (p > buffer && *p == ' ')
      *p-- = '\0';
    p = buffer;
    while (*p == ' ')
      p++;
    /* check for comment */
    if (!*p || *p == '#' || *p == ';')
      continue;
    if ((conf = (t_conf *)malloc(sizeof(t_conf))) == nullptr) {
      fprintf(stderr, "%s: Out of memory adding to conf\n", PACKAGE);
      goto error;
    }
    q = p;
    strsep(&q, "=");
    if (q == nullptr) {
      fprintf(stderr, "%s: line %d not understood in conf file\n", PACKAGE,
              line);
      free(conf);
      goto error;
    }
    /* remove whitespace off end of p and start of q */
    t = p + strlen(p) - 1;
    while (t > p && *t == ' ')
      *t-- = '\0';
    while (*q == ' ')
      q++;
    conf->key = strdup(p);
    if (conf->key == nullptr) {
      fprintf(stderr, "%s: Out of memory building conf\n", PACKAGE);
      free(conf);
      goto error;
    }
    conf->value = strdup(q);
    if (conf->value == nullptr) {
      fprintf(stderr, "%s: Out of memory building conf\n", PACKAGE);
      free(conf->key);
      free(conf);
      goto error;
    }
    conf->next = nullptr;
    for (confi = gtkopts_conf; confi && confi->next; confi = confi->next)
      ;
    if (!confi)
      gtkopts_conf = conf;
    else
      confi->next = conf;
  }
finished:
  {
    int had_error = ferror(fd);
    if (fclose(fd) || had_error) {
      fprintf(stderr, "%s: error whilst reading conf: %s\n", PACKAGE,
              strerror(errno));
      return -1;
    }
  }
  return 0;
error:
  fclose(fd);
  return -1;
}

const char *gtkopts_getvalue(const char *key)
{
  t_conf *c;
  const char *v;

  for (c = gtkopts_conf; c; c = c->next) {
    if (!strcasecmp(key, c->key))
      return c->value;
  }
  v = gtkopts_default(key);
  if (!v)
    printf("Warning: invalid option '%s' requested.\n", key);
  return v;
}

int gtkopts_setvalue(const char *key, const char *value)
{
  t_conf *c;
  char *n;

  for (c = gtkopts_conf; c; c = c->next) {
    if (!strcasecmp(key, c->key)) {
      n = strdup(value);
      if (n == nullptr)
        return -1;
      free(c->value);
      c->value = n;
      return 0;
    }
  }
  if ((c = (t_conf *)malloc(sizeof(t_conf))) == nullptr)
    return -1;
  c->key = strdup(key);
  if (c->key == nullptr) {
    free(c);
    return -1;
  }
  c->value = strdup(value);
  if (c->value == nullptr) {
    free(c->key);
    free(c);
    return -1;
  }
  c->next = gtkopts_conf;
  gtkopts_conf = c;
  return 0;
}

int gtkopts_save(const char *file)
{
  FILE *fd;
  t_opts *o;

  if ((fd = fopen(file, "w")) == nullptr) {
    fprintf(stderr, "%s: unable to open conf '%s' for writing: %s\n", PACKAGE,
            file, strerror(errno));
    return -1;
  }
  fprintf(fd, "; Generator " VERSION " configuration file\n\n");
  fprintf(fd, "; for GTK keysyms see include/gtk-1.2/gdk/gdkkeysyms.h\n\n");
  for (o = gtkopts_opts; o->key; o++) {
    fprintf(fd, "; %s\n; values: %s\n", o->desc, o->vals);
    fprintf(fd, "%s = %s\n\n", o->key, gtkopts_getvalue(o->key));
  }
  if (fclose(fd)) {
    fprintf(stderr, "%s: error whilst writing conf: %s\n", PACKAGE,
            strerror(errno));
    return -1;
  }
  return 0;
}

static const char *gtkopts_default(const char *key)
{
  t_opts *o;

  for (o = gtkopts_opts; o->key; o++) {
    if (!strcasecmp(key, o->key))
      return o->def;
  }
  return nullptr;
}
