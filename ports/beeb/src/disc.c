/* Disc images in the drives: .ssd (one side) and .dsd (two sides, interleaved by track), each side 80 tracks of 10
 * sectors of 256 bytes at most, as the DFS formats them. An image is held whole in memory as the file's own bytes, so
 * that a sector is found by its place in the file and the file written back is the same format; a file shorter than
 * its geometry (as most are: written only to the last sector used) reads as zeros beyond its end, and grows only if a
 * sector past it is written.
 *
 * Writes (the owner's decision 5, 26 Dec 2026): DISC_WRITES below says where they go. Written through, they reach the
 * image itself when it may be written: two seconds of the machine's time after the
 * last write, at an eject and at the end, a new file is written beside it, synced, and renamed over it, so that the
 * image is never half written (where no file can be made beside it, as where a confined beeb was lent the image alone, it is
 * written in place). An image that may not be written (in /apps, on a read-only volume) keeps its changes
 * apart, in a copy in discs_apart_dir named by the SHA-1 of the original, which is read in its place whenever the same
 * original is put in again. A drive marked write-protected refuses writes, as a real one does with the notch covered.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { WRITES_THROUGH, WRITES_APART, WRITES_DISCARDED };
/* The owner's decision 5: through to the image where it can be written, else kept apart. */
#define DISC_WRITES WRITES_THROUGH
/* Where the copies kept apart go (the manifest's read-write Choices folder); beeb -apart names another (the tests). */
const char *discs_apart_dir = "/home/!Boot/Choices/emulators/BBC/Discs";
#define FLUSH_AFTER (2 * (uint64_t)CYCLES_PER_SECOND)

drive drives[2];

static const char *ext_of(const char *path) {
  const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
  return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static int ext_is(const char *path, const char *e) {
  const char *x = ext_of(path);
  if (strlen(x) != strlen(e)) return 0;
  for (; *x; x++, e++) if ((*x | 0x20) != *e) return 0;
  return 1;
}

static int mkdirs(const char *dir) {
  char p[512];
  snprintf(p, sizeof p, "%s", dir);
  for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0777); *s = '/'; }
  return mkdir(p, 0777) == 0 || errno == EEXIST ? 0 : -1;
}

/* Whether path may be written: by a new file made beside it and renamed over it, or, where its folder may not be
 * written (a confined machine is lent alone a disc dropped on its window or chosen in its menu), in place. */
static int can_write(const char *path) {
  char dir[512];
  snprintf(dir, sizeof dir, "%s", path);
  char *slash = strrchr(dir, '/');
  if (slash == dir) dir[1] = 0; else if (slash) *slash = 0; else snprintf(dir, sizeof dir, ".");
  /* (The folder of a file lent alone is read-only, though the file is not: elsewhere the two go together.) */
  if (access(path, W_OK) != 0 || (access(dir, W_OK) != 0 && errno != EROFS)) return 0;
  int fd = open(path, O_WRONLY);
  if (fd >= 0) close(fd);
  return fd >= 0;
}

static int write_file(const char *path, const uint8_t *data, size_t n) {
  char tmp[600];
  snprintf(tmp, sizeof tmp, "%s.%d.new", path, (int)getpid());
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  /* (No new file can be made there, and not for want of room: in place. An image only ever grows.) */
  int place = fd < 0 && errno != ENOSPC && errno != EDQUOT;
  if (place) fd = open(path, O_WRONLY);
  if (fd < 0) return -1;
  size_t done = 0;
  while (done < n) {
    ssize_t w = write(fd, data + done, n - done);
    if (w <= 0) { close(fd); if (!place) unlink(tmp); return -1; }
    done += (size_t)w;
  }
  if (place) return fsync(fd) != 0 || close(fd) != 0 ? -1 : 0;
  if (fsync(fd) != 0 || close(fd) != 0 || rename(tmp, path) != 0) { unlink(tmp); return -1; }
  return 0;
}

int disc_insert(int unit, const char *path, int protect) {
  drive *d = &drives[unit & 1];
  if (d->loaded) disc_eject(unit);
  int dsd = ext_is(path, "dsd");
  if (!dsd && !ext_is(path, "ssd")) { fprintf(stderr, "beeb: %s: not a disc image (.ssd or .dsd)\n", path); return -1; }
  size_t n;
  memset(d->img, 0, sizeof d->img);
  int r = load_file(path, d->img, dsd ? DISC_MAX * 2 : DISC_MAX, &n);
  if (r) { fprintf(stderr, "beeb: %s: %s\n", path, r == -2 ? "too big for a disc image" : strerror(errno)); return -1; }
  d->dsd = dsd; d->size = n; d->protect = protect; d->dirty = 0; d->loaded = 1;
  snprintf(d->path, sizeof d->path, "%s", path);
  d->target[0] = 0;
  if (DISC_WRITES == WRITES_THROUGH && can_write(path)) snprintf(d->target, sizeof d->target, "%s", path);
  else if (DISC_WRITES != WRITES_DISCARDED) {
    uint8_t h[20];
    sha1(d->img, n, h);
    int at = snprintf(d->target, sizeof d->target, "%s/", discs_apart_dir);
    for (int i = 0; i < 20; i++) at += snprintf(d->target + at, sizeof d->target - (size_t)at, "%02x", h[i]);
    snprintf(d->target + at, sizeof d->target - (size_t)at, ".%s", dsd ? "dsd" : "ssd");
    size_t m;
    static uint8_t copy[DISC_MAX * 2];
    if (!load_file(d->target, copy, sizeof copy, &m)) {
      memcpy(d->img, copy, m); if (m < n) memset(d->img + m, 0, n - m);
      d->size = m;
      fprintf(stderr, "beeb: %s: with its changes kept in %s\n", path, d->target);
    }
  }
  return 0;
}

int disc_flush(int unit) {
  drive *d = &drives[unit & 1];
  if (!d->loaded || !d->dirty) return 0;
  d->dirty = 0;
  if (!d->target[0]) return 0;
  if (strcmp(d->target, d->path)) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s", d->target);
    *strrchr(dir, '/') = 0;
    mkdirs(dir);
  }
  if (write_file(d->target, d->img, d->size)) {
    fprintf(stderr, "beeb: %s: could not be written (%s); the changes are kept while the machine runs\n", d->target, strerror(errno));
    return -1;
  }
  if (strcmp(d->target, d->path)) {
    /* (Beside a copy kept apart, the original's path, by which the menu names it.) */
    char name[600];
    snprintf(name, sizeof name, "%s.name", d->target);
    write_file(name, (const uint8_t *)d->path, strlen(d->path));
  }
  return 0;
}

int disc_forget(const char *copy) {
  char name[600];
  snprintf(name, sizeof name, "%s.name", copy);
  unlink(name);
  int r = unlink(copy);
  for (int u = 0; u < 2; u++) {
    drive *d = &drives[u];
    if (!d->loaded || strcmp(d->target, copy)) continue;
    char path[512];
    snprintf(path, sizeof path, "%s", d->path);
    d->dirty = 0;
    disc_insert(u, path, d->protect);
  }
  return r;
}

void disc_eject(int unit) {
  disc_flush(unit);
  drives[unit & 1].loaded = 0;
}

void discs_flush_all(void) { disc_flush(0); disc_flush(1); }

/* The sector's bytes, or NULL where the disc has none (no disc, a side a .ssd has not, past track 79 or sector 9). */
uint8_t *disc_sector(int unit, int side, int track, int sector) {
  drive *d = &drives[unit & 1];
  if (!d->loaded || track < 0 || track >= 80 || sector < 0 || sector >= 10 || (side && !d->dsd)) return NULL;
  size_t off = ((size_t)(d->dsd ? track * 2 + side : track) * 10 + (size_t)sector) * 256;
  return d->img + off;
}

void disc_written(int unit, int side, int track, int sector, uint64_t now) {
  drive *d = &drives[unit & 1];
  size_t end = ((size_t)(d->dsd ? track * 2 + side : track) * 10 + (size_t)sector + 1) * 256;
  if (end > d->size) d->size = end;
  d->dirty = 1;
  d->last_write = now;
}

void discs_tick(uint64_t now) {
  for (int u = 0; u < 2; u++) if (drives[u].dirty && now - drives[u].last_write >= FLUSH_AFTER) disc_flush(u);
}
