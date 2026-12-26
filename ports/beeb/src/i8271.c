/* The Intel 8271 floppy disc controller, as its data sheet describes it, at the level the Acorn DFSs use it: the
 * command, parameter, status, result and reset registers at &FE80 to &FE82, the data register at &FE84 (the BBC drives
 * the chip's DACK from address line 2, so &FE84 to &FE87 are all the data register), and its INT output on the
 * processor's NMI. The BBC has no DMA: in the non-DMA mode every byte of a transfer raises INT with the status's data
 * request bit, and the host's read or write of the data register drops them, so each byte is a new NMI.
 *
 * Commands: Specify, Write and Read Special Register, Read Drive Status, Seek, Read Data (single and multi-record, with
 * deleted data or not), Write Data (and deleted data), Verify, Read ID and Format. The scan commands are not there
 * (no DFS uses them). The disc turns at 300 revolutions a minute; a byte passes the head every 64 microseconds in FM;
 * a track is ten sectors of 256 bytes evenly spaced round it, sector 0 just after the index. A byte not taken (or given)
 * before the next comes ends the command with "late DMA", as the chip does. Seeks take the Specify command's step rate,
 * settling time and head load time: the BBC runs the chip at 2 MHz, which doubles the data sheet's times at 4 MHz.
 * Bad tracks (Specify's surface parameters) are skipped as the chip skips them; the IDs on an image's track are its
 * place in the file, so a logical track meets its sectors only where no bad track moves it.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <stdio.h>
#include <string.h>

void machine_due(machine *m);

enum { FDC_IDLE, FDC_PARAMS, FDC_SEEK, FDC_SEARCH, FDC_READ, FDC_WRITE, FDC_VERIFY, FDC_READID, FDC_FORMAT, FDC_FINISH };
enum { ST_BUSY = 0x80, ST_CMDFULL = 0x40, ST_PARFULL = 0x20, ST_RESFULL = 0x10, ST_INT = 0x08, ST_DRQ = 0x04 };
enum { R_OK = 0x00, R_LATE = 0x0a, R_NOT_READY = 0x10, R_PROTECTED = 0x12, R_NOT_FOUND = 0x18, R_DELETED = 0x20 };

#define BYTE_CYCLES 128                       /* 64 microseconds */
#define REV_CYCLES 400000                     /* 200 ms */
#define SECTOR_CYCLES (REV_CYCLES / 10)
#define MS (CYCLES_PER_SECOND / 1000)

static uint64_t now_of(fdc *f) { return f->m->now; }

static void line(fdc *f) {
  int l = (f->status & ST_INT) != 0;
  if (l && !f->line) f->m->cpu.nmi_edge = 1;     /* INT rising is the processor's NMI falling */
  f->line = l;
}

static void at(fdc *f, uint64_t when) { f->due = when; machine_due(f->m); }

void fdc_reset(fdc *f) {
  machine *m = f->m;
  uint8_t head0 = f->head[0], head1 = f->head[1];
  memset(f, 0, sizeof *f);
  f->m = m; f->head[0] = head0; f->head[1] = head1;
  f->reg[0x10] = f->reg[0x11] = f->reg[0x18] = f->reg[0x19] = 0xff;
  f->reg[0x12] = head0; f->reg[0x1a] = head1;
  f->due = NEVER;
  line(f);
}

static void finish(fdc *f, int result, int interrupt) {
  f->status &= (uint8_t)~(ST_BUSY | ST_CMDFULL | ST_PARFULL | ST_DRQ);
  if (result >= 0) { f->result = (uint8_t)result; f->status |= ST_RESFULL | (interrupt ? ST_INT : 0); }
  f->phase = FDC_IDLE;
  at(f, NEVER);
  line(f);
}

static uint8_t drive_status(fdc *f) {
  uint8_t s = 0;
  if (drives[0].loaded) s |= 0x04;              /* RDY0 */
  if (drives[1].loaded) s |= 0x40;              /* RDY1 */
  if (drives[f->unit].loaded && drives[f->unit].protect) s |= 0x08;
  if (f->head[f->unit] == 0) s |= 0x02;         /* TRK0 */
  if (now_of(f) % REV_CYCLES < 4 * MS) s |= 0x10;   /* INDEX */
  return s;
}

static int command_params(uint8_t c) {
  switch (c & 0x3f) {
  case 0x0a: case 0x0e: case 0x12: case 0x16: case 0x1e: case 0x3a: return 2;
  case 0x0b: case 0x0f: case 0x13: case 0x17: case 0x1f: case 0x1b: return 3;
  case 0x23: return 5;
  case 0x29: case 0x3d: return 1;
  case 0x35: return 4;
  case 0x00: case 0x04: return 5;               /* the scans (not carried out) */
  default: return 0;
  }
}

/* The physical track a logical one is on, past the surface's bad tracks. */
static int physical(fdc *f, int track) {
  int b = f->unit ? 0x18 : 0x10, p = track;
  if (f->reg[b] != 0xff && f->reg[b] <= track) p++;
  if (f->reg[b + 1] != 0xff && f->reg[b + 1] <= track) p++;
  return p;
}

/* Moves the selected drive's head to the logical track, and says when it is there. */
static uint64_t seek(fdc *f, int track) {
  int creg = f->unit ? 0x1a : 0x12;
  int target = track == 0 ? 0 : physical(f, track);
  int steps = track == 0 ? f->head[f->unit] : target - f->reg[creg];
  int head = track == 0 ? 0 : f->head[f->unit] + steps;
  if (head < 0) head = 0;
  if (head > 81) head = 81;
  f->head[f->unit] = (uint8_t)head;
  f->reg[creg] = (uint8_t)target;
  if (steps < 0) steps = -steps;
  uint64_t t = (uint64_t)steps * f->step * 2 * MS;
  if (steps) t += (uint64_t)f->settle * 2 * MS;
  if (!f->loaded) { t += (uint64_t)(f->load & 15) * 8 * 2 * MS; f->loaded = 1; }
  return now_of(f) + t + 1;
}

/* When sector s next starts to pass the head, after now. */
static uint64_t sector_start(uint64_t now, int s) {
  uint64_t pos = now % REV_CYCLES, start = (uint64_t)s * SECTOR_CYCLES + 600;
  return now - pos + start + (start <= pos ? REV_CYCLES : 0);
}

static uint8_t *buffer(fdc *f) {
  int t = f->head[f->unit];
  return disc_sector(f->unit, f->side, t, f->sector);
}

/* Finds the next sector of the command, or ends it: not found after two turns of the disc. */
static void search(fdc *f) {
  uint8_t c = f->cmd & 0x3f;
  if (f->done_sectors >= f->count) { f->phase = FDC_FINISH; f->result = R_OK | f->deleted; at(f, now_of(f) + 2 * BYTE_CYCLES); return; }
  if (c == 0x1b || c == 0x23) {
    /* Read ID: the next IDs as they come round; Format: from the index. */
    if (f->head[f->unit] >= 80 || !disc_sector(f->unit, f->side, f->head[f->unit], 0)) {
      if (c == 0x1b) { f->phase = FDC_FINISH; f->result = R_NOT_FOUND; at(f, now_of(f) + 2 * REV_CYCLES); return; }
    }
    if (c == 0x1b) {
      uint64_t now = now_of(f);
      int s = (int)((now % REV_CYCLES) / SECTOR_CYCLES) + 1;
      f->sector = (uint8_t)(s % 10);
      f->phase = FDC_READID; f->pos = 0; f->len = 4;
      at(f, sector_start(now, f->sector));
    } else {
      f->phase = FDC_FORMAT; f->pos = 0; f->len = (uint16_t)(4 * f->count);
      at(f, sector_start(now_of(f), 0));
    }
    return;
  }
  int ok = f->len == 256 && f->head[f->unit] == f->track && buffer(f) != NULL;
  if (!ok) { f->phase = FDC_FINISH; f->result = R_NOT_FOUND; at(f, now_of(f) + 2 * REV_CYCLES); return; }
  f->pos = 0;
  f->phase = (c & 0x30) == 0x10 ? ((c & 0x0c) == 0x0c ? FDC_VERIFY : FDC_READ) : FDC_WRITE;
  at(f, sector_start(now_of(f), f->sector));
}

static void next_sector(fdc *f) {
  if ((f->cmd & 0x3f) <= 0x0f) disc_written(f->unit, f->side, f->head[f->unit], f->sector, now_of(f));
  f->done_sectors++;
  f->sector++;
  search(f);
}

static void execute(fdc *f) {
  uint8_t c = f->cmd & 0x3f, *p = f->param;
  if (f->cmd & 0xc0) {
    f->unit = (f->cmd & 0x80) ? 1 : 0;
    f->reg[0x23] = (uint8_t)((f->reg[0x23] & 0x3f) | (f->cmd & 0xc0));
  }
  f->side = (f->reg[0x23] >> 5) & 1;
  switch (c) {
  case 0x35:                                    /* Specify */
    if (p[0] == 0x0d) { f->step = p[1]; f->settle = p[2]; f->load = p[3]; }
    else if (p[0] == 0x10 || p[0] == 0x18) { f->reg[p[0]] = p[1]; f->reg[p[0] + 1] = p[2]; f->reg[p[0] + 2] = p[3]; }
    finish(f, -1, 0);
    return;
  case 0x3a:                                    /* Write Special Register */
    f->reg[p[0] & 0x3f] = p[1];
    if ((p[0] & 0x3f) == 0x23) f->side = (p[1] >> 5) & 1;
    finish(f, -1, 0);
    return;
  case 0x3d:                                    /* Read Special Register */
    finish(f, (p[0] & 0x3f) == 0x22 ? drive_status(f) : f->reg[p[0] & 0x3f], 0);
    return;
  case 0x2c:                                    /* Read Drive Status */
    finish(f, drive_status(f), 0);
    return;
  case 0x29:                                    /* Seek */
    f->phase = FDC_SEEK;
    at(f, seek(f, p[0]));
    return;
  }
  int single = !(c & 1);
  if (!(c == 0x1b || c == 0x23 || (c >= 0x0a && c <= 0x1f && (c & 2)))) {
    fprintf(stderr, "beeb: the 8271's command %02x is not carried out\n", f->cmd);
    finish(f, R_OK, 1);
    return;
  }
  if (!drives[f->unit].loaded) { finish(f, R_NOT_READY, 1); return; }
  f->track = p[0]; f->sector = p[1]; f->done_sectors = 0; f->deleted = 0;
  if (c == 0x1b) { f->count = p[2]; f->len = 4; }
  else if (c == 0x23) { f->count = p[2] & 31; f->len = (uint16_t)(128 << (p[2] >> 5)); if (f->count > 32) f->count = 32; }
  else if (single) { f->count = 1; f->len = 128; }
  else { f->count = p[2] & 31; f->len = (uint16_t)(128 << (p[2] >> 5)); }
  if ((c <= 0x0f || c == 0x23) && drives[f->unit].protect) {
    f->phase = FDC_FINISH; f->result = R_PROTECTED;
    at(f, seek(f, f->track));
    return;
  }
  f->phase = FDC_SEEK;
  at(f, seek(f, f->track));
}

void fdc_event(fdc *f, uint64_t now) {
  (void)now;
  uint8_t c = f->cmd & 0x3f;
  switch (f->phase) {
  case FDC_SEEK:
    if (c == 0x29) finish(f, R_OK, 1);
    else search(f);
    return;
  case FDC_FINISH: finish(f, f->result, 1); return;
  case FDC_READ:
  case FDC_READID:
    if (f->pos > 0 && (f->status & ST_DRQ)) { finish(f, R_LATE, 1); return; }
    if (f->pos == f->len) {
      if (f->phase == FDC_READID) { f->done_sectors++; f->sector = (uint8_t)((f->sector + 1) % 10); f->pos = 0;
        if (f->done_sectors >= f->count) { f->phase = FDC_FINISH; f->result = R_OK; at(f, now_of(f) + 2 * BYTE_CYCLES); }
        else at(f, sector_start(now_of(f), f->sector));
        return; }
      next_sector(f);
      return;
    }
    if (f->phase == FDC_READ) f->data = buffer(f)[f->pos];
    else { const uint8_t id[4] = { f->head[f->unit], 0, f->sector, 1 }; f->data = id[f->pos]; }
    f->pos++;
    f->status |= ST_DRQ | ST_INT;
    line(f);
    at(f, now_of(f) + BYTE_CYCLES);
    return;
  case FDC_WRITE:
  case FDC_FORMAT:
    if (f->pos > 0 && (f->status & ST_DRQ)) { finish(f, R_LATE, 1); return; }
    if (f->pos == f->len) {
      if (f->phase == FDC_WRITE) { next_sector(f); return; }
      /* Format: each ID given names a sector, filled with &E5. */
      for (int i = 0; i < f->count; i++) {
        const uint8_t *id = f->ids + 4 * i;
        uint8_t *s = disc_sector(f->unit, f->side, f->head[f->unit], id[2]);
        if (!s || id[0] != f->head[f->unit] || id[3] != 1) continue;
        memset(s, 0xe5, 256);
        disc_written(f->unit, f->side, f->head[f->unit], id[2], now_of(f));
      }
      f->phase = FDC_FINISH; f->result = R_OK;
      at(f, sector_start(now_of(f), 0));
      return;
    }
    f->pos++;
    f->status |= ST_DRQ | ST_INT;
    line(f);
    at(f, now_of(f) + BYTE_CYCLES);
    return;
  case FDC_VERIFY:
    f->phase = FDC_READ;                      /* (passes the sector's bytes without giving them) */
    f->pos = f->len;
    at(f, now_of(f) + (uint64_t)f->len * BYTE_CYCLES);
    f->status &= (uint8_t)~ST_DRQ;
    return;
  }
  at(f, NEVER);
}

uint8_t fdc_read(fdc *f, int reg) {
  switch (reg & 7) {
  case 0: return f->status;
  case 1:
    f->status &= (uint8_t)~(ST_RESFULL | ST_INT);
    line(f);
    return f->result;
  case 2: case 3: return 0xff;
  default:                                      /* the data register */
    f->status &= (uint8_t)~(ST_DRQ | ST_INT);
    line(f);
    return f->data;
  }
}

void fdc_write(fdc *f, int reg, uint8_t val) {
  switch (reg & 7) {
  case 0:
    if (f->status & ST_BUSY) return;
    f->cmd = val; f->nparam = 0; f->want = (uint8_t)command_params(val);
    f->status = (uint8_t)((f->status & ST_RESFULL) | ST_BUSY);
    line(f);
    if (f->want) f->phase = FDC_PARAMS; else execute(f);
    return;
  case 1:
    if (f->phase != FDC_PARAMS) return;
    f->param[f->nparam++] = val;
    if (f->nparam == f->want) execute(f);
    return;
  case 2:
    if (val & 1) fdc_reset(f);
    return;
  case 3: return;
  default:
    f->data = val;
    if ((f->phase == FDC_WRITE || f->phase == FDC_FORMAT) && (f->status & ST_DRQ) && f->pos > 0) {
      if (f->phase == FDC_WRITE) buffer(f)[f->pos - 1] = val;
      else if (f->pos - 1 < (int)sizeof f->ids) f->ids[f->pos - 1] = val;
      f->status &= (uint8_t)~(ST_DRQ | ST_INT);
      line(f);
    }
    return;
  }
}
