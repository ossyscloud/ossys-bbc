/* beeb: a BBC Micro Model B, emulated. The machine (machine.c: the memory map, the bus, the scheduler), its devices
 * (via.c, video.c with teletext.c, keys.c), the user's ROMs (roms.c), and the front end (window.c, main.c).
 *
 * Time is counted in cycles of the 2 MHz processor clock (machine.now). Devices are not ticked each cycle: each keeps
 * its own state as of a time, catches up when the processor touches it, and asks the scheduler for the time of its next
 * event (a timer's underflow, the start of a scan line) by setting its due time; machine_due() recomputes the earliest.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#ifndef BEEB_BEEB_H
#define BEEB_BEEB_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "cpu6502.h"

#define BEEB_W 640                   /* the surface: 256 lines of a frame drawn twice, 40 microseconds of each */
#define BEEB_H 512
#define CYCLES_PER_SECOND 2000000
#define CYCLES_PER_FRAME 40000       /* 20 ms: a 50 Hz frame */
#define NEVER UINT64_MAX

/* ---- the 6522 VIA (via.c) ---- */
typedef struct via {
  uint8_t ora, orb, ira, irb, ddra, ddrb, acr, pcr, ifr, ier, sr;
  uint8_t ca1, ca2, cb1, cb2;        /* the input lines' levels */
  uint16_t t1l, t2l;                 /* the latches */
  /* Timer 1: its counter was c1 at tick t1at (1 MHz ticks); t1armed: its next underflow raises the interrupt (always in
   * free-running mode; once after a load in one-shot mode). Timer 2 likewise, one-shot only. */
  uint32_t c1, c2;
  uint64_t t1at, t2at;
  uint64_t t1done, t2done;           /* the last underflow whose flag was raised */
  uint8_t t1armed, t2armed, pb7;
  uint64_t due;                      /* the processor cycle of its next timer underflow, or NEVER */
  struct machine *m;
  int which;                         /* 0 the system VIA, 1 the user VIA */
} via;

void via_reset(via *v);
uint8_t via_read(via *v, int reg, uint64_t tick);
void via_write(via *v, int reg, uint8_t val, uint64_t tick);
void via_event(via *v, uint64_t tick);
void via_set_ca1(via *v, int level, uint64_t tick);
void via_set_ca2(via *v, int level, uint64_t tick);
void via_set_cb1(via *v, int level, uint64_t tick);
static inline int via_irq(const via *v) { return (v->ifr & v->ier & 0x7f) != 0; }

/* ---- the 6845 CRTC, the video ULA and the SAA5050 (video.c, teletext.c) ---- */
typedef struct video {
  uint8_t reg[18], addr;
  uint8_t ula_ctrl, palette[16];
  /* The counters, as the 6845 keeps them. */
  uint8_t hc, sl, row, adj, in_adj, vsync_left, hsync_left, odd_field, extra_line;
  uint8_t vs_phase, vs_delay, vs_fresh;  /* where in the line the vertical sync is counted from; it is to start there */
  uint16_t ma, ma_row;
  uint8_t hdisp, vdisp;              /* display enable, horizontal and vertical */
  int hs_time;                       /* half-microseconds since this line's horizontal sync began */
  int vs_line;                       /* lines since the vertical sync began */
  uint64_t at;                       /* the processor cycle the counters stand at */
  uint64_t due;                      /* the next line's start */
  uint32_t frames;                   /* frames begun (vertical sync starts) */
  int frame_done;                    /* set at each vertical sync, for the front end to present */
  uint32_t flash_count;
  /* Teletext's state along the line in progress. */
  uint8_t tt_dbl_row, tt_dbl_prev, tt_dbl_this;
  uint32_t *fb;                      /* BEEB_W x BEEB_H, 0x00BBGGRR words (RGBX) */
  struct machine *m;
} video;

void video_reset(video *v);
void video_catchup(video *v, uint64_t now);
uint8_t video_crtc_read(video *v, int a);
void video_crtc_write(video *v, int a, uint8_t val);
void video_ula_write(video *v, int a, uint8_t val);
void teletext_init(void);
/* Draws one character cell's two surface rows (y2, y2 + 1) at x for the teletext chip: code is the byte, s the scan
 * line within the character row (0 to 9), first marks the line's first character (the chip's state resets). */
void teletext_line_start(void);
void teletext_char(uint32_t *row0, uint32_t *row1, int x, uint8_t code, int s, int dbl_bottom_row, int flash_on, int *dbl_seen);
/* The front end's own teletext page (40 x 25 bytes), drawn as the chip would, for the ROMs-needed page. */
void teletext_page(uint32_t *fb, const uint8_t *page, int flash_on);

/* ---- disc images (disc.c) and the 8271 (i8271.c) ---- */
#define DISC_MAX (80 * 10 * 256)     /* a side: 80 tracks of 10 sectors of 256 bytes */
typedef struct drive {
  uint8_t img[DISC_MAX * 2];         /* the image file's bytes */
  size_t size;                       /* how many of them the file has */
  int loaded, dsd, protect, dirty;
  uint64_t last_write;
  char path[512];                    /* the image put in */
  char target[512];                  /* where its changes are written: itself, a copy kept apart, or nowhere ("") */
} drive;
extern drive drives[2];
extern const char *discs_apart_dir;
int disc_insert(int unit, const char *path, int protect);
void disc_eject(int unit);
int disc_flush(int unit);
void discs_flush_all(void);
void discs_tick(uint64_t now);
uint8_t *disc_sector(int unit, int side, int track, int sector);
void disc_written(int unit, int side, int track, int sector, uint64_t now);

typedef struct fdc {
  uint8_t status, result, data;
  uint8_t cmd, param[5], nparam, want;
  uint8_t phase;                     /* FDC_* in i8271.c */
  uint8_t unit, side;                /* the drive the command selected, and the side the drive output names */
  uint8_t head[2];                   /* each drive's head, by track */
  uint8_t loaded;                    /* the head is loaded */
  uint8_t step, settle, load;        /* the Specify command's times */
  uint8_t reg[0x40];                 /* the special registers, by their numbers */
  uint8_t track, sector, count, done_sectors, deleted;
  uint16_t pos, len;                 /* the byte in the transfer, and its length */
  uint8_t ids[4 * 32];               /* Format's IDs as the host gives them */
  int line;                          /* the INT output (to the processor's NMI) */
  uint64_t due;
  struct machine *m;
} fdc;
void fdc_reset(fdc *f);
uint8_t fdc_read(fdc *f, int reg);
void fdc_write(fdc *f, int reg, uint8_t val);
void fdc_event(fdc *f, uint64_t now);

/* ---- the SN76489 sound chip (sn76489.c) and the computer's sound device (audio.c) ---- */
#define SOUND_RATE 31250             /* a sample every 64 processor cycles, the mean of 8 of the chip's 250 kHz ticks */
#define SOUND_FRAME (SOUND_RATE / 50)  /* 625 samples a 20 ms frame */
#define PSG_BUF (SOUND_FRAME * 8)
typedef struct psg {
  uint16_t tone[3];                  /* the dividers */
  uint8_t vol[4];                    /* the attenuators (15 off) */
  uint8_t noise, latched;            /* the noise control; the register the last latch byte named */
  uint16_t count[4];                 /* the counters */
  uint8_t out[4], noise_flip;        /* each channel's output; the noise counter's own half */
  uint16_t lfsr;
  uint64_t at;                       /* the processor cycle it has run to */
  uint32_t acc; int nacc;            /* the sample being made */
  int64_t hp; int32_t last;          /* the high-pass filter */
  int nbuf;
  int16_t buf[PSG_BUF];              /* samples made and not yet taken */
} psg;
void psg_reset(psg *p);
void psg_catchup(psg *p, uint64_t now);
void psg_write(psg *p, uint8_t b, uint64_t now);
int psg_take(psg *p, int16_t *out, int max);

int audio_open(void);                /* /dev/dsp at SOUND_RATE, one channel, 16 bits, a small buffer: 0, or -1 */
int audio_write(const int16_t *s, int n);   /* waits while the device holds as much as it is let hold */
void audio_hush(void);               /* what is buffered played out, so that stopping is no underrun */
void audio_close(void);

/* ---- the machine (machine.c) ---- */
enum { ROM_EMPTY = 0, ROM_ROM, ROM_RAM };

typedef struct machine {
  cpu6502 cpu;
  uint64_t now, due;
  uint8_t ram[0x8000];
  uint8_t mos[0x4000];
  uint8_t roms[16][0x4000];
  uint8_t rom_kind[16];
  uint8_t romsel;
  uint8_t *rd_page[256];             /* where each page is read from (the I/O pages &FC to &FE are not) */
  uint8_t latch;                     /* the addressable latch's eight bits (IC32) */
  uint8_t sysa_out;                  /* what the system VIA's port A drives (the slow data bus) */
  via sysvia, uservia;
  video vid;
  fdc fdc;
  psg psg;
  /* The keyboard matrix: keys[row * 16 + column], each a count of the reasons it is held. */
  uint8_t keys[128];
  uint8_t links;                     /* the keyboard links (row 0, columns 2 to 9) */
  int key_irq_line;
  /* The analogue to digital converter (uPD7002). */
  uint8_t adc_status, adc_hi, adc_lo;
  uint16_t adc_value[4];
  uint64_t adc_due;
  /* Tests: the debug port at &FCE0 (only with -test). */
  int test_port;
  int test_exit;                     /* -1 while running, else the status the test ROM asked to end with */
  int want_hash;                     /* print the hash of the next frame completed */
  const char *shot;                  /* and write it as <shot>-<n>.png */
  int shots;
  char shot_once[512];               /* or, for a script's hash, as this file */
  uint32_t fb[BEEB_W * BEEB_H];
} machine;

void machine_init(machine *m);
void machine_power_on(machine *m);
void machine_break(machine *m);      /* the Break key: the processor alone is reset */
void machine_run(machine *m, uint64_t until);
void machine_due(machine *m);
void machine_key(machine *m, int key, int down);
void machine_page_roms(machine *m);
uint64_t frame_hash(const uint32_t *fb);
int png_write(const char *path, const uint32_t *fb, int w, int h);

/* ---- ROMs (roms.c) ---- */
typedef struct rom_found {
  char path[512];
  char name[64];                     /* what it is, as the table knows it, or the file's own name */
  int kind;                          /* ROMK_* below */
  int supported;
  int rank;                          /* a disc filing system's place in the order the machine is fitted by */
  int slot;                          /* the sideways slot it goes in, or -1 (the MOS, or left out) */
  size_t size;
} rom_found;
enum { ROMK_UNKNOWN = 0, ROMK_MOS12, ROMK_BASIC2, ROMK_DFS, ROMK_OTHER_DFS, ROMK_MOS320, ROMK_LANGUAGE };
#define ROMS_MAX 32
typedef struct rom_set {
  char dir[512];                     /* the folder looked in */
  int n;
  rom_found f[ROMS_MAX];
  int mos, basic, dfs;               /* indexes into f of those chosen, or -1 */
} rom_set;
extern const char *const ROMS_DEFAULT_DIR;
extern const char *roms_dfs_wanted;
int roms_scan(rom_set *s, const char *dir);
const char *roms_dir(const char *given);
int roms_load(machine *m, const rom_set *s);
void roms_list(const rom_set *s, FILE *to);
int load_file(const char *path, uint8_t *buf, size_t max, size_t *got);
void sha1(const uint8_t *data, size_t n, uint8_t out[20]);

/* ---- keys (keys.c) ---- */
enum { KEYS_LOGICAL = 0, KEYS_POSITIONAL = 1 };
void keys_down(machine *m, const char *code, const char *key, uint32_t mods, int mode);
void keys_up(machine *m, const char *code);
void keys_release_all(machine *m);
void keys_tick(machine *m);
int keys_break(const char *code, const char *key, uint32_t mods);
void keys_type(machine *m, char c, int down);

/* ---- scripts for the tests (script.c) ---- */
int script_load(const char *path);
int script_frame(machine *m, long frame);

/* ---- the 6502 tests (cputest.c) ---- */
int cputest_run(const char *file);
int cputest_dormann(const char *file);

/* ---- the window (window.c) ---- */
typedef struct win_event { int kind; char code[24]; char key[24]; uint32_t mods; int index, shift; char text[1024]; } win_event;
enum { WIN_NONE = 0, WIN_KEY_DOWN, WIN_KEY_UP, WIN_FOCUS_OUT, WIN_CLOSED, WIN_CLOSE_REQUEST, WIN_QUIT, WIN_MENU_BUTTON,
       WIN_MENU_CHOICE, WIN_DROP, WIN_CHOSEN };
/* A menu entry: parent is the index of the entry it hangs from (-1 the top), field the text of a field to type in. */
typedef struct menu_item { const char *text; int parent; int disabled, ticked, separator; const char *field; const char *keys; } menu_item;
int win_open(const char *title);
int win_is_open(void);
int win_hidden(void);                /* the window cannot be seen (covered by nothing: iconised, another workspace, the tab hidden) */
void win_present(const uint32_t *fb);
void win_set_title(const char *title);
void win_close(void);
void win_answer_quit(int agree);
const char *win_option(const char *name);
int win_menu(const char *title, const menu_item *items, int n);
/* Asks for a file in the system's chooser (desktop 0.39.0): the answer comes as WIN_CHOSEN (its text the path, its index
 * how many: 0 cancelled). -1 if there is no chooser (an older desktop, or none running), or it refused. */
int win_choose(const char *title, const char *start, const char *types);
int win_poll(int timeout_ms, win_event *ev, int max);

/* ---- the front end's menu (menu.c) and the settings ---- */
typedef struct front {
  int paused;                        /* Pause chosen */
  int hidden;                        /* the window out of sight (paused as well) */
  int fast;                          /* as fast as it will go */
  int muted;
  int keymode;                       /* KEYS_LOGICAL or KEYS_POSITIONAL */
  int quit;                          /* Quit chosen, or the window closed */
  int ctrl;                          /* the computer's Ctrl held, as the keys so far say */
  long frame;                        /* frames run */
  char message[128];                 /* a note shown in the title for a while (a screenshot's name) */
  long message_until;
  rom_set *roms;
} front_t;
extern front_t front;
void front_hold(machine *m, int key, int frames);   /* a BBC key held down for so many frames */
void front_tick(machine *m);
void front_title(void);
void front_loaded(const char *said);
int disc_forget(const char *copy);   /* a copy kept apart removed (and any drive using it given the original again) */
const char *option(const char *name);  /* a setting: personalities.bbc.<name>, or -opt name=value (the tests) */
void menu_show(machine *m);
void menu_chosen(machine *m, int index, const char *text);
void front_drop(machine *m, const char *paths, int shift);
void front_chosen(machine *m, const char *paths, int count);

/* ---- save states (state.c) ---- */
int state_save(const machine *m, const char *path);
int state_load(machine *m, const char *path);
extern char state_missing[512];      /* the disc the last state loaded named that could not be read, or "" */
int instance_claim(const char *dir, int argc, char **argv);   /* 1 if a state was left by this instance */
const char *instance_state(void);
void instance_end(void);

#endif
