/* The user's ROMs. None is ever in OSSys: the user puts their own in a folder (ROMS_DEFAULT_DIR, or another named by
 * -roms, BBC_ROMS or Configure), where they are known by the SHA-1 of their contents, whatever their names.
 *
 * The table's hashes are those of MAME's BBC drivers (BSD-3-Clause; NOTICE), each with the file and line it came from.
 * An Acorn DFS for the 8271 is used; the others it knows (Watford's, Opus's, the 1770 DFSs, the Master's MOS) are
 * named as not supported yet. A file it does not know that has a sideways ROM's header ("(C)" where byte 7 points) is
 * used as a sideways ROM under its own name.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Where the user's ROMs are looked for unless something names another folder: the owner's decision 3. */
const char *const ROMS_DEFAULT_DIR = "/home/!Boot/Resources/emulators/BBC/ROMs";
/* The disc filing system the user chose, by its name in the table ("" or NULL: the rule below). */
const char *roms_dfs_wanted;

/* The table. `rank` orders the filing systems for the 8271: the machine is fitted with one, the highest ranked found
 * (Acorn's newest), and the others found are listed and left out, as a real machine has one disc filing system ROM.
 * That rule is here and in roms_scan() alone. */
static const struct { const char *sha1; int kind; int supported; const char *name; int rank; } TABLE[] = {
  /* src/mame/acorn/bbcb.cpp, line 781 */
  { "0d9bcaf6a393c9ce2359ed700ddb53c232c2c45d", ROMK_MOS12, 1, "OS 1.20", 0 },
  /* src/mame/acorn/bbcb.cpp, line 848 */
  { "4a7393f3a45ea309f744441c16723e2ef447a281", ROMK_BASIC2, 1, "BASIC II", 0 },
  /* src/devices/bus/bbc/fdc/acorn.cpp, lines 57, 60, 63 and 65: Acorn's DFSs for the 8271 */
  { "5cc0f14b8f46855c70eaa653cca4ad079b458732", ROMK_DFS, 1, "DFS 0.90", 20 },
  { "6df3552d5426f3a4625b9a0c7829bdba03f05e84", ROMK_DFS, 1, "DFS 0.98", 30 },
  { "161f585dc45665ea77433c84afd2f95049f7f5a0", ROMK_DFS, 1, "DNFS 1.00", 40 },
  { "7e3c536baeae84d6498a14e8405319e01ee78232", ROMK_DFS, 1, "DNFS 1.20", 50 },
  /* Not in MAME's table, each known by its own header and strings, its hash the owner's copy's (26 Dec 2026):
   * DNFS 1.20 with NFS 3.60 (title "DFS,NET"; "DFS 1.20" and "NFS 3.60" within), another build of the DNFS above;
   * Acorn's DFS 0.9H, an 8K build of 0.90's line ("DFS", "0.9H"). Both drive the 8271 at &FE80 to &FE84. */
  { "5c1fc9363b23d5e798477ee0017045c3417c71a1", ROMK_DFS, 1, "DNFS 1.20 (NFS 3.60)", 50 },
  { "a5548f339e31382898ff4fa74e2a806f18bac5b9", ROMK_DFS, 1, "DFS 0.9H", 20 },
  /* Not Acorn's: CUC DOS 1.00 (title "DOS", 8K), a disc filing system for the same 8271 at the same addresses,
   * fitted only when no Acorn DFS is there. */
  { "ca3c1f9e89799459b6fd5197304129441443ca54", ROMK_DFS, 1, "CUC DOS 1.00", 10 },
  /* acorn.cpp, lines 68 to 76: Watford's DFSs, which need their own disc interface */
  { "01455e8762fe21a5fbb0c383793bcc6e9c34904c", ROMK_OTHER_DFS, 0, "Watford DFS 1.30", 0 },
  { "4f3984ebb35709b39369cb516440dd0589920337", ROMK_OTHER_DFS, 0, "Watford DFS 1.41", 0 },
  { "0caee270eddd8feb3fa75f721775e9b80f853358", ROMK_OTHER_DFS, 0, "Watford DFS 1.42", 0 },
  { "69bc258880b8e163ff85a293a25e5f00931d030b", ROMK_OTHER_DFS, 0, "Watford DFS 1.43", 0 },
  { "387d2468c6e1360f5b531784ce95d5f71a50c2b5", ROMK_OTHER_DFS, 0, "Watford DFS 1.44", 0 },
  /* acorn.cpp, lines 84 to 92: Acorn's DFSs for the 1770 */
  { "112a315e1598cb4db2abcfe9d89fcd97444b276d", ROMK_OTHER_DFS, 0, "Acorn 1770 DFS 2.10", 0 },
  { "d72f11af35756ac648095ba1992211cf6741dd80", ROMK_OTHER_DFS, 0, "Acorn 1770 DFS 2.20", 0 },
  { "0d7ed0b0b3852cb61970ada1993244f2896896aa", ROMK_OTHER_DFS, 0, "Acorn 1770 DFS 2.23", 0 },
  { "f11271748e6303c60182955e5fa478624b616fcf", ROMK_OTHER_DFS, 0, "Acorn 1770 DFS 2.25", 0 },
  { "cf2ebc422a8d24ec6f1a0320520c38a0e704109a", ROMK_OTHER_DFS, 0, "Acorn 1770 DFS 2.26", 0 },
  /* src/mame/acorn/bbcm.cpp, line 1095 */
  { "eacacbec3892dc4809ad5800e6c8299ff9eb528f", ROMK_MOS320, 0, "Master MOS 3.20", 0 },
};

/* ---- SHA-1 (FIPS 180-4) ---- */
static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
void sha1(const uint8_t *data, size_t n, uint8_t out[20]) {
  uint32_t h[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
  size_t total = ((n + 8) / 64 + 1) * 64;
  for (size_t off = 0; off < total; off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
      uint32_t word = 0;
      for (int k = 0; k < 4; k++) {
        size_t at = off + (size_t)i * 4 + (size_t)k;
        uint8_t b = at < n ? data[at] : at == n ? 0x80 : 0;
        if (at >= total - 8) b = (uint8_t)(((uint64_t)n * 8) >> (8 * (total - 1 - at)));
        word = (word << 8) | b;
      }
      w[i] = word;
    }
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
      else { f = b ^ c ^ d; k = 0xca62c1d6; }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  for (int i = 0; i < 20; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

static void hex(const uint8_t d[20], char out[41]) {
  for (int i = 0; i < 20; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

int load_file(const char *path, uint8_t *buf, size_t max, size_t *got) {
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  size_t n = fread(buf, 1, max, f);
  int more = fgetc(f) != EOF;
  fclose(f);
  if (more) return -2;
  *got = n;
  return 0;
}

/* The folder to look in: the one given, else BBC_ROMS, else the usual place. */
const char *roms_dir(const char *given) {
  if (given && *given) return given;
  const char *env = getenv("BBC_ROMS");
  if (env && *env) return env;
  return ROMS_DEFAULT_DIR;
}

static int by_name(const void *a, const void *b) { return strcmp(((const rom_found *)a)->path, ((const rom_found *)b)->path); }

int roms_scan(rom_set *s, const char *dir) {
  memset(s, 0, sizeof *s);
  s->mos = s->basic = s->dfs = -1;
  snprintf(s->dir, sizeof s->dir, "%s", dir);
  DIR *d = opendir(dir);
  if (!d) return -1;
  struct dirent *e;
  static uint8_t buf[0x8000];
  while ((e = readdir(d)) && s->n < ROMS_MAX) {
    if (e->d_name[0] == '.') continue;
    rom_found *f = &s->f[s->n];
    snprintf(f->path, sizeof f->path, "%s/%s", dir, e->d_name);
    struct stat st;
    if (stat(f->path, &st) || !S_ISREG(st.st_mode) || st.st_size == 0 || st.st_size > 0x8000) continue;
    size_t n;
    if (load_file(f->path, buf, sizeof buf, &n) || (n != 0x2000 && n != 0x4000)) continue;
    f->size = n;
    uint8_t digest[20];
    char h[41];
    sha1(buf, n, digest); hex(digest, h);
    char h8[41] = "";
    if (n == 0x4000 && !memcmp(buf, buf + 0x2000, 0x2000)) { sha1(buf, 0x2000, digest); hex(digest, h8); }
    f->kind = ROMK_UNKNOWN;
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
      if (strcmp(TABLE[i].sha1, h) && strcmp(TABLE[i].sha1, h8)) continue;
      f->kind = TABLE[i].kind; f->supported = TABLE[i].supported; f->rank = TABLE[i].rank;
      snprintf(f->name, sizeof f->name, "%s", TABLE[i].name);
      break;
    }
    if (f->kind == ROMK_UNKNOWN) {
      /* A sideways ROM's header: its type at byte 6, the offset of "\0(C)" at byte 7. */
      uint8_t off = buf[7];
      if (off + 4 > (int)n || memcmp(buf + off, "\0(C)", 4)) continue;
      f->kind = (buf[6] & 0x40) ? ROMK_LANGUAGE : ROMK_UNKNOWN;
      f->supported = 1;
      snprintf(f->name, sizeof f->name, "%s", e->d_name);
    }
    s->n++;
  }
  closedir(d);
  qsort(s->f, (size_t)s->n, sizeof s->f[0], by_name);
  for (int i = 0; i < s->n; i++) {
    if (s->f[i].kind == ROMK_MOS12 && s->mos < 0) s->mos = i;
    if (s->f[i].kind == ROMK_BASIC2 && s->basic < 0) s->basic = i;
    /* Of the filing systems for the 8271, the one ranked highest (the first by name of equals). */
    if (s->f[i].kind == ROMK_DFS && (s->dfs < 0 || s->f[i].rank > s->f[s->dfs].rank)) s->dfs = i;
  }
  /* Unless the user chose one of those found (Configure ▸ BBC Micro): it is fitted in its place. */
  if (roms_dfs_wanted && *roms_dfs_wanted)
    for (int i = 0; i < s->n; i++) if (s->f[i].kind == ROMK_DFS && !strcmp(s->f[i].name, roms_dfs_wanted)) { s->dfs = i; break; }
  /* The slots: BASIC in 15, the disc filing system in 14, other sideways ROMs from 13 down; the rest none (-1). */
  int slot = 13;
  for (int i = 0; i < s->n; i++) {
    rom_found *f = &s->f[i];
    if (i == s->basic) f->slot = 15;
    else if (i == s->dfs) f->slot = 14;
    else if ((f->kind == ROMK_UNKNOWN || f->kind == ROMK_LANGUAGE) && f->supported && slot >= 0) f->slot = slot--;
    else f->slot = -1;
  }
  return 0;
}

/* What was found and what is done with each (beeb -list). */
void roms_list(const rom_set *s, FILE *to) {
  fprintf(to, "%s:\n", s->dir);
  for (int i = 0; i < s->n; i++) {
    const rom_found *f = &s->f[i];
    const char *leaf = strrchr(f->path, '/');
    leaf = leaf ? leaf + 1 : f->path;
    fprintf(to, "  %s: %s", leaf, f->kind == ROMK_UNKNOWN || f->kind == ROMK_LANGUAGE ? "a sideways ROM" : f->name);
    if (i == s->mos) fprintf(to, ", the MOS\n");
    else if (f->slot >= 0) fprintf(to, ", slot %d\n", f->slot);
    else if (!f->supported) fprintf(to, ", not supported yet\n");
    else if (f->kind == ROMK_DFS) fprintf(to, ", left out (the machine has one disc filing system: %s)\n", s->f[s->dfs].name);
    else fprintf(to, ", left out (another is used)\n");
  }
}

/* Puts what was found into the machine: the MOS, and the sideways ROMs in the slots roms_scan chose. */
int roms_load(machine *m, const rom_set *s) {
  size_t n;
  if (s->mos < 0 || load_file(s->f[s->mos].path, m->mos, sizeof m->mos, &n) || n != 0x4000) return -1;
  memset(m->rom_kind, 0, sizeof m->rom_kind);
  for (int i = 0; i < s->n; i++) {
    const rom_found *f = &s->f[i];
    if (f->slot < 0 || load_file(f->path, m->roms[f->slot], 0x4000, &n)) continue;
    if (n == 0x2000) memcpy(m->roms[f->slot] + 0x2000, m->roms[f->slot], 0x2000);
    m->rom_kind[f->slot] = ROM_ROM;
  }
  machine_page_roms(m);
  return 0;
}
