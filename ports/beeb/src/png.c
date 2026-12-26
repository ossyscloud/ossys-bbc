/* A PNG writer for the machine's picture (640 x 512, 24-bit): the image data in deflate's stored blocks, so that no
 * compression library is needed. Used by -shot (the tests) and, later, Save screen.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t crc_table[256];
static void crc_init(void) {
  for (uint32_t n = 0; n < 256; n++) {
    uint32_t c = n;
    for (int k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    crc_table[n] = c;
  }
}
static uint32_t crc(uint32_t c, const uint8_t *p, size_t n) { c ^= 0xffffffffu; while (n--) c = crc_table[(c ^ *p++) & 255] ^ (c >> 8); return c ^ 0xffffffffu; }

static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void chunk(FILE *f, const char *type, const uint8_t *data, size_t n) {
  uint8_t head[8];
  be32(head, (uint32_t)n);
  for (int i = 0; i < 4; i++) head[4 + i] = (uint8_t)type[i];
  fwrite(head, 1, 8, f);
  if (n) fwrite(data, 1, n, f);
  uint32_t c = crc(0, head + 4, 4);
  c = crc(c, data, n);
  uint8_t t[4]; be32(t, c); fwrite(t, 1, 4, f);
}

int png_write(const char *path, const uint32_t *fb, int w, int h) {
  crc_init();
  size_t raw_len = (size_t)h * (size_t)(1 + 3 * w);
  uint8_t *raw = malloc(raw_len);
  if (!raw) return -1;
  for (int y = 0; y < h; y++) {
    uint8_t *r = raw + (size_t)y * (size_t)(1 + 3 * w);
    r[0] = 0;
    for (int x = 0; x < w; x++) { uint32_t p = fb[(size_t)y * (size_t)w + (size_t)x]; r[1 + 3 * x] = (uint8_t)p; r[2 + 3 * x] = (uint8_t)(p >> 8); r[3 + 3 * x] = (uint8_t)(p >> 16); }
  }
  size_t blocks = (raw_len + 65534) / 65535;
  size_t z_len = 2 + raw_len + blocks * 5 + 4;
  uint8_t *z = malloc(z_len);
  if (!z) { free(raw); return -1; }
  size_t o = 0;
  z[o++] = 0x78; z[o++] = 0x01;
  uint32_t a = 1, b = 0;
  for (size_t at = 0; at < raw_len;) {
    size_t n = raw_len - at > 65535 ? 65535 : raw_len - at;
    z[o++] = at + n == raw_len ? 1 : 0;
    z[o++] = (uint8_t)n; z[o++] = (uint8_t)(n >> 8); z[o++] = (uint8_t)~n; z[o++] = (uint8_t)(~n >> 8);
    for (size_t i = 0; i < n; i++) { uint8_t c = raw[at + i]; z[o++] = c; a = (a + c) % 65521; b = (b + a) % 65521; }
    at += n;
  }
  be32(z + o, (b << 16) | a); o += 4;
  FILE *f = fopen(path, "wb");
  if (!f) { free(raw); free(z); return -1; }
  static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
  fwrite(sig, 1, 8, f);
  uint8_t ihdr[13];
  be32(ihdr, (uint32_t)w); be32(ihdr + 4, (uint32_t)h);
  ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
  chunk(f, "IHDR", ihdr, 13);
  chunk(f, "IDAT", z, o);
  chunk(f, "IEND", NULL, 0);
  int bad = ferror(f);
  fclose(f);
  free(raw); free(z);
  return bad ? -1 : 0;
}
