// SPDX-License-Identifier: BSD-3-Clause
/* Copyright (c) 2022-2023, Stephan Gerhold <stephan@gerhold.net> */

#include <debug.h>
#include <dev/fbcon.h>
#include <fastboot.h>
#include <libfdt.h>
#include <mdp4.h>
#include <mdss_spi.h>
#include <stdint.h>
#include <string.h>
#include <target/display.h>

#include <lk2nd/init.h>

#include "device.h"

/**
 * find_panel_init() - Look up the lk2nd,panel-init stream for the detected panel.
 *
 * The same QCDT image carries device nodes for several feature phones. Search
 * all of them instead of relying on the matched device node, so the panel
 * init also works when lk2nd was forced to a compatible via the cmdline.
 * When name is NULL, the first panel node carrying an init stream is used;
 * that lets a chain-loaded diagnostic probe work without aboot panel tags.
 */
static const unsigned char *find_panel_init(const void *dtb, const char *name,
    const char **found_name, int *len)
{
  int lk2nd_node, dev_node, panel_node, node;
  const void *prop;

  if(!dtb)
    return NULL;

  lk2nd_node = fdt_path_offset(dtb, "/lk2nd");
  if(lk2nd_node < 0)
    return NULL;

  fdt_for_each_subnode(dev_node, dtb, lk2nd_node) {
    panel_node = fdt_subnode_offset(dtb, dev_node, "panel");
    if(panel_node < 0)
      continue;

    fdt_for_each_subnode(node, dtb, panel_node) {
      const char *node_name = fdt_get_name(dtb, node, NULL);

      if(name && (!node_name || strcmp(node_name, name)))
        continue;

      prop = fdt_getprop(dtb, node, "lk2nd,panel-init", len);
      if(prop && *len > 0) {
        if(found_name)
          *found_name = node_name;
        return prop;
      }
    }
  }
  return NULL;
}

static bool cmdline_flag(const char *flag)
{
  const char *p = lk2nd_dev.cmdline;
  size_t len = strlen(flag);

  if(!p)
    return false;
  while((p = strstr(p, flag))) {
    if((p == lk2nd_dev.cmdline || p[-1] == ' ') &&
       (p[len] == '\0' || p[len] == ' '))
      return true;
    p += len;
  }
  return false;
}

static void mdss_spi_flush(void)
{
  mdss_spi_on(NULL, fbcon_display());
}

static struct fbcon_config spi_fb;
static bool spi_ready;

/**
 * Bananarchy boot splash for the 240x320 RGB565 framebuffer.
 *
 * The old striped test pattern was useful to prove lk2nd owned the panel,
 * but it is not a boot screen. This draws a compact branded splash with a
 * banana crescent, wordmark and progress bar using only integer RGB565
 * writes, so it needs no image decoder, font file or extra library.
 * Deliberately does not call fbcon_flush(): flushing a full frame over SPI
 * before the bus is known to work used to wedge lk2nd before USB init.
 */
#define SPLASH_RGB(r, g, b) \
  ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define SPLASH_BG      SPLASH_RGB(8, 12, 26)
#define SPLASH_BG2     SPLASH_RGB(16, 24, 48)
#define SPLASH_YELLOW  SPLASH_RGB(250, 210, 60)
#define SPLASH_WHITE   SPLASH_RGB(235, 240, 248)
#define SPLASH_BLUE    SPLASH_RGB(90, 150, 240)
#define SPLASH_GREY    SPLASH_RGB(90, 100, 120)
#define SPLASH_BROWN   SPLASH_RGB(96, 64, 24)

struct splash_glyph {
  char ch;
  unsigned char col[5];
};

/* 5x7 column-major bitmap font: each byte is one column, bit 0 is top. */
static const struct splash_glyph splash_font[] = {
  {'A', {0x7e, 0x11, 0x11, 0x11, 0x7e}}, {'B', {0x7f, 0x49, 0x49, 0x49, 0x36}},
  {'C', {0x3e, 0x41, 0x41, 0x41, 0x22}}, {'D', {0x7f, 0x41, 0x41, 0x22, 0x1c}},
  {'E', {0x7f, 0x49, 0x49, 0x49, 0x41}}, {'F', {0x7f, 0x09, 0x09, 0x09, 0x01}},
  {'G', {0x3e, 0x41, 0x49, 0x49, 0x7a}}, {'H', {0x7f, 0x08, 0x08, 0x08, 0x7f}},
  {'I', {0x00, 0x41, 0x7f, 0x41, 0x00}}, {'J', {0x20, 0x40, 0x41, 0x3f, 0x01}},
  {'K', {0x7f, 0x08, 0x14, 0x22, 0x41}}, {'L', {0x7f, 0x40, 0x40, 0x40, 0x40}},
  {'M', {0x7f, 0x02, 0x0c, 0x02, 0x7f}}, {'N', {0x7f, 0x04, 0x08, 0x10, 0x7f}},
  {'O', {0x3e, 0x41, 0x41, 0x41, 0x3e}}, {'P', {0x7f, 0x09, 0x09, 0x09, 0x06}},
  {'Q', {0x3e, 0x41, 0x51, 0x21, 0x5e}}, {'R', {0x7f, 0x09, 0x19, 0x29, 0x46}},
  {'S', {0x46, 0x49, 0x49, 0x49, 0x31}}, {'T', {0x01, 0x01, 0x7f, 0x01, 0x01}},
  {'U', {0x3f, 0x40, 0x40, 0x40, 0x3f}}, {'V', {0x1f, 0x20, 0x40, 0x20, 0x1f}},
  {'W', {0x3f, 0x40, 0x38, 0x40, 0x3f}}, {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
  {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}}, {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},
  {'0', {0x3e, 0x51, 0x49, 0x45, 0x3e}}, {'1', {0x00, 0x42, 0x7f, 0x40, 0x00}},
  {'2', {0x42, 0x61, 0x51, 0x49, 0x46}}, {'3', {0x21, 0x41, 0x45, 0x4b, 0x31}},
  {'4', {0x18, 0x14, 0x12, 0x7f, 0x10}}, {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
  {'6', {0x3c, 0x4a, 0x49, 0x49, 0x30}}, {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
  {'8', {0x36, 0x49, 0x49, 0x49, 0x36}}, {'9', {0x06, 0x49, 0x49, 0x29, 0x1e}},
  {'.', {0x00, 0x60, 0x60, 0x00, 0x00}}, {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
  {'!', {0x00, 0x00, 0x5f, 0x00, 0x00}}, {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
};

static const unsigned char *splash_glyph(char ch)
{
  unsigned i;

  for (i = 0; i < (sizeof(splash_font) / sizeof(splash_font[0])); i++)
    if (splash_font[i].ch == ch)
      return splash_font[i].col;
  return splash_font[(sizeof(splash_font) / sizeof(splash_font[0])) - 1].col;
}

static void splash_pixel(struct fbcon_config *fb, int x, int y, uint16_t color)
{
  uint16_t *pixels = fb->base;

  if (x < 0 || y < 0 || (unsigned)x >= fb->width || (unsigned)y >= fb->height)
    return;
  pixels[y * fb->stride + x] = color;
}

static void splash_rect(struct fbcon_config *fb, int x0, int y0,
                        int x1, int y1, uint16_t color)
{
  int x, y;

  for (y = y0; y < y1; y++)
    for (x = x0; x < x1; x++)
      splash_pixel(fb, x, y, color);
}

static void splash_disc(struct fbcon_config *fb, int cx, int cy,
                        int r, uint16_t color)
{
  int dx, dy;

  for (dy = -r; dy <= r; dy++)
    for (dx = -r; dx <= r; dx++)
      if (dx * dx + dy * dy <= r * r)
        splash_pixel(fb, cx + dx, cy + dy, color);
}

static void splash_text(struct fbcon_config *fb, const char *str, int x, int y,
                        int scale, uint16_t color)
{
  const unsigned char *cols;
  int cy, i;

  while (*str) {
    cols = splash_glyph(*str++);
    for (i = 0; i < 5; i++)
      for (cy = 0; cy < 7; cy++)
        if (cols[i] & (1u << cy))
          splash_rect(fb, x + i * scale, y + cy * scale,
                      x + (i + 1) * scale, y + (cy + 1) * scale, color);
    x += 6 * scale;
  }
}

static void paint_boot_banner(struct fbcon_config *fb)
{
  unsigned x, y;

  for (y = 0; y < fb->height; y++)
    for (x = 0; x < fb->width; x++)
      splash_pixel(fb, x, y, y < 26 ? SPLASH_BG2 : SPLASH_BG);

  /* Banana crescent: a filled disc with an offset cut-out. */
  splash_disc(fb, 120, 112, 54, SPLASH_YELLOW);
  splash_disc(fb, 140, 90, 44, SPLASH_BG);
  splash_disc(fb, 73, 157, 7, SPLASH_BROWN);
  splash_disc(fb, 168, 150, 6, SPLASH_BROWN);

  splash_text(fb, "BANANARCHY", 30, 206, 3, SPLASH_WHITE);
  splash_text(fb, "LINUX", 90, 244, 2, SPLASH_BLUE);

  /* Boot progress indicator (lk2nd is only the first stage). */
  splash_rect(fb, 28, 280, 212, 293, SPLASH_BG2);
  splash_rect(fb, 30, 282, 210, 291, SPLASH_GREY);
  splash_rect(fb, 31, 283, 31 + (178 * 28) / 100, 290, SPLASH_YELLOW);
  splash_text(fb, "BOOTING...", 90, 300, 1, SPLASH_GREY);
}

/**
 * spi_display_setup() - Bring up the QUP SPI bus and the GC9305 main panel.
 *
 * Returns 0 on success. Every QUP wait is bounded (see spi_qup.c), so a
 * missing clock or a dead panel can no longer wedge lk2nd before USB init.
 */
static int spi_display_setup(void)
{
  const unsigned char *init;
  const char *panel_name = lk2nd_dev.panel.name;
  const char *found_name = NULL;
  int init_len = 0, ret;
  bool have_init;

  /* A chain-loaded lk2nd does not inherit aboot's mdss_mdp3.panel tag.
   * The beats QCDT node is authoritative: use its only panel init stream
   * and keep the known SPI interface even when fastboot boot replaced the
   * original cmdline. */
  if(lk2nd_dev.compatible &&
     (!strcmp(lk2nd_dev.compatible, "nokia,beatles") ||
      !strcmp(lk2nd_dev.compatible, "lyf,f220b")) &&
     (!lk2nd_dev.panel.intf || strcmp(lk2nd_dev.panel.intf, "spi")))
    lk2nd_dev.panel.intf = "spi";

  if(!lk2nd_dev.panel.intf || strcmp(lk2nd_dev.panel.intf, "spi"))
    return -1;

  init = find_panel_init(lk2nd_dev.dtb, panel_name, &found_name, &init_len);
  if(!panel_name && found_name) {
    lk2nd_dev.panel.name = found_name;
    fastboot_publish("lk2nd:panel", found_name);
    panel_name = found_name;
    dprintf(INFO, "SPI panel fallback from QCDT: %s\n", found_name);
  }
  have_init = init != NULL;

  if(spi_ready) {
    if(init && have_init) {
      ret = mdss_spi_panel_init_commands(init, init_len);
      if(ret)
        dprintf(CRITICAL, "Failed to reinitialize SPI panel: %d\n", ret);
    }
    return 0;
  }

  spi_fb.base = (void*)MIPI_FB_ADDR;
  spi_fb.width = 240;
  spi_fb.height = 320;
  spi_fb.stride = spi_fb.width;
  spi_fb.bpp = 16;
  spi_fb.format = FB_FORMAT_RGB565;
  spi_fb.update_start = NULL;

  ret = mdss_spi_init();
  if(ret) {
    dprintf(CRITICAL, "Failed to initialize SPI bus: %d\n", ret);
    /* Still register a RAM-only framebuffer so cont-splash does not try
     * to read MDP registers, and so "oem screenshot" works. */
    fbcon_setup(&spi_fb);
    paint_boot_banner(&spi_fb);
    return ret;
  }

  if(have_init) {
    ret = mdss_spi_panel_init_commands(init, init_len);
    if(ret)
      dprintf(CRITICAL, "Failed to initialize SPI panel: %d\n", ret);
    else
      dprintf(INFO, "Initialized SPI panel %s (%d bytes)\n",
          lk2nd_dev.panel.name, init_len);
  } else {
    dprintf(INFO, "SPI panel %s: keeping aboot continuous splash\n",
        lk2nd_dev.panel.name ? lk2nd_dev.panel.name : "unknown");
  }

  spi_fb.update_start = mdss_spi_flush;
  fbcon_setup(&spi_fb);
  paint_boot_banner(&spi_fb);
  spi_ready = true;
  dprintf(INFO, "SPI display ready\n");
  return 0;
}

static void cmd_oem_display_init(const char *arg, void *data, unsigned sz)
{
  int ret = spi_display_setup();
  if(ret) {
    fastboot_fail("SPI display init failed (see oem log)");
    return;
  }
  fbcon_flush();
  fastboot_okay("");
}
FASTBOOT_REGISTER("oem display-init", cmd_oem_display_init);

static void cmd_oem_display_test(const char *arg, void *data, unsigned sz)
{
  if(!spi_ready) {
    int ret = spi_display_setup();
    if(ret) {
      fastboot_fail("SPI display init failed (see oem log)");
      return;
    }
  }
  paint_boot_banner(&spi_fb);
  fbcon_flush();
  fastboot_okay("");
}
FASTBOOT_REGISTER("oem display-test", cmd_oem_display_test);

static void lk2nd_device2nd_init_spi_display(void)
{
  if(cmdline_flag("lk2nd.no-display")) {
    /* Proven-safe default: RAM-only framebuffer, never touch QUP SPI before
     * USB/fastboot is up. "fastboot oem display-init" enables the panel at
     * runtime. Pass lk2nd.display=on to enable it during boot instead. */
    if(!lk2nd_dev.panel.intf || strcmp(lk2nd_dev.panel.intf, "spi"))
      return;
    spi_fb.base = (void*)MIPI_FB_ADDR;
    spi_fb.width = 240;
    spi_fb.height = 320;
    spi_fb.stride = spi_fb.width;
    spi_fb.bpp = 16;
    spi_fb.format = FB_FORMAT_RGB565;
    spi_fb.update_start = NULL;
    fbcon_setup(&spi_fb);
    dprintf(INFO, "SPI display disabled by lk2nd.no-display (RAM-only fbcon)\n");
    return;
  }

  if(cmdline_flag("lk2nd.display=on")) {
    int ret = spi_display_setup();
    if(ret)
      dprintf(CRITICAL, "SPI display unavailable: %d\n", ret);
    return;
  }

  /* Default: RAM-only framebuffer so the bootloader is never wedged by SPI. */
  if(!lk2nd_dev.panel.intf || strcmp(lk2nd_dev.panel.intf, "spi"))
    return;
  spi_fb.base = (void*)MIPI_FB_ADDR;
  spi_fb.width = 240;
  spi_fb.height = 320;
  spi_fb.stride = spi_fb.width;
  spi_fb.bpp = 16;
  spi_fb.format = FB_FORMAT_RGB565;
  spi_fb.update_start = NULL;
  fbcon_setup(&spi_fb);
  dprintf(INFO, "SPI display in probe mode (use oem display-init)\n");
}
LK2ND_INIT(lk2nd_device2nd_init_spi_display);
