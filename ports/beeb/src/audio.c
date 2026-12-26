/* The machine's sound to the computer: /dev/dsp, the Open Sound System's device, which OSSys's POSIX personality makes
 * from a stream of the Audio module (and answers for confined programs too). 31250 samples a second, one channel,
 * 16 bits, as the sound chip's model makes them; the Audio module resamples to the device's rate.
 *
 * The buffer is kept small with SNDCTL_DSP_SETFRAGMENT: four fragments of 1024 bytes (about 65 ms), so that a write
 * waits while that much is buffered. The front end writes each 20 ms frame's samples as it is made and is paced by
 * those waits, so the machine runs at the sound's own clock and what is heard is some 45 to 65 ms behind the machine.
 * Stopping (Pause, a window out of sight, as fast as it will go) drops what is buffered first, so that the stream
 * running dry is no underrun.
 * Copyright (c) 2026, the OSSys authors. BSD-3-Clause. */
#include "beeb.h"
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* <sys/soundcard.h>'s requests (_IO, _IOWR of type 'P'), which musl does not carry. */
#define DSP_SYNC 0x5001
#define DSP_SPEED 0xc0045002
#define DSP_SETFMT 0xc0045005
#define DSP_CHANNELS 0xc0045006
#define DSP_SETFRAGMENT 0xc004500a
#define AFMT_S16_LE 16
/* Four fragments of 2^10 bytes. */
#define FRAGMENTS ((4 << 16) | 10)

static int dsp = -1;

int audio_open(void) {
  if (dsp >= 0) return 0;
  int fd = open("/dev/dsp", O_WRONLY | O_CLOEXEC);
  if (fd < 0) return -1;
  int frag = FRAGMENTS, fmt = AFMT_S16_LE, ch = 1, rate = SOUND_RATE;
  if (ioctl(fd, DSP_SETFRAGMENT, &frag) < 0 || ioctl(fd, DSP_SETFMT, &fmt) < 0 || fmt != AFMT_S16_LE
      || ioctl(fd, DSP_CHANNELS, &ch) < 0 || ch != 1 || ioctl(fd, DSP_SPEED, &rate) < 0 || rate != SOUND_RATE) {
    close(fd);
    return -1;
  }
  dsp = fd;
  return 0;
}

int audio_write(const int16_t *s, int n) {
  if (dsp < 0) return -1;
  const uint8_t *p = (const uint8_t *)s;
  size_t left = (size_t)n * 2;
  while (left) {
    ssize_t w = write(dsp, p, left);
    if (w <= 0) return -1;
    p += w; left -= (size_t)w;
  }
  return 0;
}

/* Before a stop (a pause, the window out of sight, the fast speed, the end): what is buffered plays out, some 65 ms at
 * most, and the device is told it is all there is, so running dry then is no underrun. (A RESET first would drop it,
 * but leave a moment, before the SYNC, in which the device finds itself dry while it still expects more.) */
void audio_hush(void) {
  if (dsp < 0) return;
  ioctl(dsp, DSP_SYNC, 0);
}

void audio_close(void) {
  if (dsp < 0) return;
  audio_hush();
  close(dsp);
  dsp = -1;
}
