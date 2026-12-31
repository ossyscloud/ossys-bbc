/* Save states, and the machine's resume after a suspended session.
 *
 * A state is the whole machine as one record: the processor, the memory and ROMs, every device's registers and
 * counters (the scheduler's times among them), and the discs in the drives by their paths (what was written to them is
 * written back first, so the images hold it). The picture is not kept: the next frame draws it again. A header names
 * the format and the record's size, so a state from another build is refused rather than misread.
 *
 * The resume (the owner's decision 6): OSSys cannot freeze this program (ADR 0084: it is built with neither Asyncify nor a wait-path list), but a suspended session puts
 * /tmp back and starts the programs the Filer started again, with the same arguments (docs/checkpoint.md, way 2). So
 * each machine keeps its state in /tmp/beeb, as an instance of its arguments: at the start it takes the first slot of
 * those arguments that no running machine holds (an advisory lock held for its life), and finds there the state a
 * machine with the same arguments left when its session was suspended. It writes that state every five seconds while
 * it runs, when its window goes out of sight or loses the keyboard, and when the session asks it to quit; it removes it
 * when it ends of itself (Quit, its window closed). So a state is left only by a machine that did not end, and at most
 * the last five seconds are lost. No kernel change is needed. Two machines started with the same arguments may come
 * back in each other's windows.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include "jit.h"
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC "BEEBSTAT"
#define VERSION 1
/* The part of the machine kept: everything before the picture. */
#define KEPT offsetof(machine, fb)

typedef struct header { char magic[8]; uint32_t version, kept, drives; } header;
typedef struct kept_drive { int32_t loaded, protect; char path[512]; } kept_drive;

int state_save(const machine *m, const char *path) {
  discs_flush_all();
  char tmp[600];
  snprintf(tmp, sizeof tmp, "%s.new", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return -1;
  header h = { "", VERSION, (uint32_t)KEPT, 2 };
  memcpy(h.magic, MAGIC, 8);
  kept_drive d[2];
  memset(d, 0, sizeof d);
  for (int u = 0; u < 2; u++) {
    d[u].loaded = drives[u].loaded; d[u].protect = drives[u].protect;
    snprintf(d[u].path, sizeof d[u].path, "%s", drives[u].path);
  }
  int ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(m, KEPT, 1, f) == 1 && fwrite(d, sizeof d, 1, f) == 1;
  ok = fflush(f) == 0 && fsync(fileno(f)) == 0 && ok;
  if (fclose(f) != 0 || !ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
  return 0;
}

/* The last disc a state named that could not be read, "" if none (one the user must put in again: a confined beeb is lent
 * a disc only as it is opened, dropped or chosen). */
char state_missing[512];

int state_load(machine *m, const char *path) {
  state_missing[0] = 0;
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  header h;
  static machine got;
  kept_drive d[2];
  int ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, MAGIC, 8) && h.version == VERSION && h.kept == KEPT && h.drives == 2
           && fread(&got, KEPT, 1, f) == 1 && fread(d, sizeof d, 1, f) == 1;
  fclose(f);
  if (!ok) return -1;
  /* What is the program's own, not the machine's, stays: the tests' port and pictures, and the pointers. */
  int test_port = m->test_port, test_exit = m->test_exit, want_hash = m->want_hash, shots = m->shots;
  const char *shot = m->shot;
  char shot_once[sizeof m->shot_once];
  memcpy(shot_once, m->shot_once, sizeof shot_once);
  memcpy(m, &got, KEPT);
  jit_flush();
  m->test_port = test_port; m->test_exit = test_exit; m->want_hash = want_hash; m->shots = shots; m->shot = shot;
  memcpy(m->shot_once, shot_once, sizeof shot_once);
  m->sysvia.m = m; m->uservia.m = m; m->vid.m = m; m->vid.fb = m->fb; m->fdc.m = m;
  machine_page_roms(m);
  for (int u = 0; u < 2; u++) {
    d[u].path[sizeof d[u].path - 1] = 0;
    if (!d[u].loaded) { if (drives[u].loaded) disc_eject(u); continue; }
    if (drives[u].loaded && !strcmp(drives[u].path, d[u].path)) { drives[u].protect = d[u].protect; continue; }
    if (disc_insert(u, d[u].path, d[u].protect)) { drives[u].loaded = 0; memcpy(state_missing, d[u].path, sizeof state_missing); }
  }
  machine_due(m);
  return 0;
}

static char state_file[600];
/* (The lock's descriptor stays open for the machine's life: closing it would let the slot go.) */
int instance_lock = -1;

/* The instance: a slot of these arguments that no running machine holds. */
int instance_claim(const char *dir, int argc, char **argv) {
  uint64_t key = 0xcbf29ce484222325ull;
  for (int i = 1; i < argc; i++) {
    for (const char *s = argv[i]; ; s++) { key ^= (uint8_t)*s; key *= 0x100000001b3ull; if (!*s) break; }
  }
  mkdir(dir, 0777);
  for (int slot = 0; slot < 16; slot++) {
    char lock[600];
    snprintf(lock, sizeof lock, "%s/%016llx-%d.lock", dir, (unsigned long long)key, slot);
    int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) return 0;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); continue; }
    instance_lock = fd;
    snprintf(state_file, sizeof state_file, "%s/%016llx-%d.state", dir, (unsigned long long)key, slot);
    return access(state_file, R_OK) == 0;
  }
  return 0;
}

const char *instance_state(void) { return state_file[0] ? state_file : NULL; }

void instance_end(void) {
  if (state_file[0]) unlink(state_file);
}
