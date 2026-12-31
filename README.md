# ossys-bbc

The BBC Micro personality: a component of OSSys. It runs a BBC Micro Model B
in a window, with the user's own ROMs. The program, `beeb`, is an emulator of
our own (BSD-3-Clause, as the base is): a cycle-exact 6502, the memory map
with sixteen paged ROM slots, both 6522 VIAs, the keyboard matrix, the 6845
CRTC and video ULA drawn as the beam goes, and the SAA5050's teletext with its
character rounding.

Optional: an image built without it simply has no BBC Micro. It is for the
members of the group `bbc` ("How it plugs in", below). It builds on the
base and names nothing of it but the C bindings (`packages/c`).

## What is built (26 Dec 2026)

The plan has eleven stages for the Model B. Built: stage 1 (the 6502, the
scheduler, the assembler, the component), stage 2 (the machine to BASIC's
prompt from the user's ROMs: memory map, paged ROMs, VIAs, keyboard, CRTC and
ULA in modes 0 to 6, mode 7, the window, the ROM search and the ROMs-needed
page, the manifest, `!BBCMicro`), tried on Acorn's MOS 1.20, stage 3 (discs:
the 8271 by NMI, Acorn's DFS, `.ssd` and `.dsd` images, recognised by the
Filer and booted as Shift-Break boots them, written back), then the sound
chip, the desktop's menu with discs dropped into a running machine,
Configure ▸ BBC Micro, and save states with the resume after Suspend. Not
yet: zips, joysticks, printing, tapes, the image as a folder, the Master 128
and the Tube.

## ROMs

No ROM, disc image or other software that is not freely redistributable is in
this component or in any image built with it. The user puts their own ROMs in
`/home/!Boot/Resources/emulators/BBC/ROMs` (the constant `ROMS_DEFAULT_DIR` in
`ports/beeb/src/roms.c`), or a folder named by `beeb -roms <dir>` or
`BBC_ROMS`. Any file names will do: each file is known by the SHA-1 of its
contents, from a table whose hashes are those of MAME's BBC drivers and a few
known by their own headers. Wanted: OS 1.20 and BASIC II, and an Acorn DFS for
the 8271 (DNFS 1.20 or 1.00, DFS 0.98, 0.90 or 0.9H) to read discs. The
machine is fitted with one disc filing system, the newest Acorn one found
(CUC DOS 1.00, a third-party DFS for the same 8271, if there is no Acorn one);
the others are left out. Watford's and Opus's DFSs, the 1770 DFSs and the
Master's MOS 3.20 are known and named as not supported yet. Any other 8K or
16K file with a sideways ROM's header is put in a slot under its own name.
BASIC goes in slot 15, the DFS in 14, the others from 13 down. `beeb -list`
says what the folder holds and what each file is used for.

Without a MOS the window shows a teletext page saying what is wanted and
where; from a shell with no desktop `beeb` prints the same and ends with
status 1. `!BBCMicro`'s `!Run` makes the folder first, so that `beeb` finds it even
where the user has confined BBC Micro programs (Configure ▸ System, ADR 0138):
a confined `beeb` may only read it.

## Discs

A `.ssd` or `.dsd` image opened from the Filer (or `beeb -boot <image>`)
starts a machine with it in drive 0 (a `.dsd`'s second side is drive 2;
`-drive1 <image>` fills drive 1) and boots it as Shift-Break does. What a
program writes goes back to the image: two seconds after the last write, and
at the end, a new file is written beside it and renamed over it. An image
that cannot be written (in `/apps`, or a folder that is read-only) keeps its
changes apart in `/home/!Boot/Choices/emulators/BBC/Discs`, and they are read
again whenever the same image is opened. The policy is one constant,
`DISC_WRITES` in `ports/beeb/src/disc.c`. `-wp` puts discs in
write-protected. `ports/beeb/tools/dfsimg.ts` makes disc images (a DFS
catalogue and files) and reads their catalogues.

## Keys

Letters, digits, Space, Return, Shift, Ctrl, Caps Lock, Tab, Escape, the
arrows, Delete (Backspace) and the function keys go by place. Punctuation goes
by the character it types: `"` types `"` whatever the keyboard's layout, the
BBC's Shift held or let go for that keystroke. f0 is F10, Copy is End, Shift
Lock is Alt-Caps Lock, Break is Pause or Alt-B (with Shift, a boot; with Ctrl,
a hard reset).

## Sound

The SN76489 (`ports/beeb/src/sn76489.c`), written through the system VIA as
the MOS writes it, at 31250 samples a second, goes to `/dev/dsp`
(`src/audio.c`) with a small buffer; its writes pace the machine. Silence is
written while nothing sounds, so the device never runs dry. `-nosound` leaves
it out; `-wav <file>` writes the samples (16-bit, one channel) to a file.

## The menu

The desktop's menu, on the menu button over the window or the Menu key:
Break, Shift-Break, Ctrl-Break; Pause; Discs (each drive's disc, Insert...
from the system's file chooser (ADR 0139; a path typed only where there is
none), Eject, Write-protect, and the changes kept apart, each forgotten by
choosing it); Speed (real, or as fast as it will go); Keys (by character or
by position, and Ctrl-N, Ctrl-T and Ctrl-W, which the browser keeps); ROMs
(what each file in the folder is for); State (save and load); Mute;
Screenshot (`~/BBC/Screenshots`); Quit. A disc image dropped on the window
goes in drive 0 (drive 1 with Shift). The machine stops while its window
cannot be seen. The desktop's own keys are left to it (`TAKE_DESKTOP_KEYS` in
`src/window.c`); Ctrl-F2 reaches the BBC as Ctrl-f2.

## Configure

`ports/beeb/configure/Configure.json` is Configure ▸ BBC Micro: the disc
filing system when the folder holds several, the keyboard links (the mode at
the start, and Break or Shift-Break to boot), keys by character or position,
and the ROMs folder. They are kept as `personalities.bbc.*` in
`/home/!Boot/Choices/Boot.json`; `beeb -opt name=value` gives one from a
shell.

## States and Suspend

Save state and Load state keep one state for each disc in
`/home/!Boot/Choices/emulators/BBC/States`; `beeb -state <file>` starts from
one. A machine also keeps its state in `/tmp/beeb`, under its arguments,
every five seconds and when its window goes out of sight; after a suspended
session the Filer starts it again with the same arguments and it carries on
from there. It removes that state when it ends of itself.

## The translator

`beeb` turns the 6502 code a machine runs most into WebAssembly while it runs
(`ports/beeb/src/jit.c`; in OSSys only, where a program may load code into
itself). A block is up to 48 instructions in a row, one function that can be
entered at any of them; before each instruction it checks that the
instruction ends before the machine's next event, and otherwise hands back to
the interpreter, so translated code never runs across a timer, an interrupt
or a line of the picture and the machine is exact to the cycle either way.
Instructions that touch the I/O pages or the interrupt flag are always the
interpreter's. Pages of RAM that hold translated code are watched: a store
into an instruction drops its blocks, so code that changes itself runs what
it wrote. At most 2,048 blocks or 4 MiB of code are kept.

Configure ▸ BBC Micro's "Translate 6502 code as it runs" turns it off, as do
`beeb -opt translate=off` and `BEEB_TRANSLATE=0` in the environment.

The picture is drawn in runs: where the CRTC only counts along a line, the
line's characters are drawn together from a table of each byte's pixels;
teletext, and any character where something happens (a sync pulse, the
cursor, a line's end), go a character clock at a time as before.

Measured on 28 Dec 2026 with no window, as fast as it will go, on a
processor-bound workload of our own: 77 emulated MHz before either change,
150 with the picture's runs, 342 with the translator as well (Chromium; 72,
142 and 288 in Firefox; 77, 156 and 335 on Node). A machine at its real
2 MHz therefore takes about 0.6% of one processor for its emulation, where
it took 2.6%.

`node ports/beeb/tools/bench.ts` measures it on Node (`roms/bench.s`, a ROM
of our own with four workloads: processor-bound, screen-filling, code that
changes itself, and the picture's registers changed at random);
`beeb -nowindow -test -bench -mos <rom>` prints the speed of one run and
what the translator did, and `-dump` the state it ended in.

## How it plugs in

As every personality from a component: `ports/beeb/build.sh` builds
`/usr/systems/bbc/bin/beeb` with `ossys-cc`, marks it as the program of the
personality `bbc` (the WebAssembly custom section `ossys.confine`) and installs
`ports/beeb/personality.json` as `/usr/lib/personalities/bbc.json`.

All of it but the manifest is the group `bbc`'s, for its members alone
(`component.json`'s `image-groups`, since OSSys 1.5.2; before that it was
everyone's, and the program was `/usr/bin/beeb`): `/usr/systems/bbc` and the
application `!BBCMicro`. For a user outside the group they are not there,
Configure lists neither the personality, its confinement nor its section, and
opening a disc image says "BBC Micro programs are for members of the group
bbc". A site gives a user the BBC Micro by making the group and putting them in
it. `/usr/systems/bbc/bin` is on no search path, so `beeb` below is typed by
its whole path in the Terminal.

The manifest is of kind `confined`: it says how `beeb` is held if the user chooses
to confine BBC Micro programs (Configure ▸ System, off by default, ADR 0138).
Unconfined, as it is by default, `beeb` reaches what OSSys's own programs reach.
Confined, its `reach` gives it the Wimp, the Audio module, file locks and its
process, no network, `/home/BBC`, `/home/!Boot/Choices/emulators/BBC` and `/tmp/beeb`
read-write, `/home/!Boot/Resources/emulators/BBC` and the ROMs folder Configure
names read-only, and the discs it is lent as they are opened, dropped or chosen
(the base's ADR 0193). It recognises `.ssd` and `.dsd` files, started as
`beeb -boot <image>`. Its `desktop` gives the label "BBC Micro" (its windows
are marked so), the start `/apps/Utilities/!BBCMicro/!Boot` (its sprites) and
the extensions drawn with its own sprites (`bbc_file_ssd`, `bbc_file_dsd`),
and `configure` names its Configure section, installed in
`/usr/systems/bbc/configure`.

## Tests

`tests/bbc.test.ts` builds `beeb` with gcc and runs it natively: the 6502
against SingleStepTests' NMOS cases (MIT; a sample of 100 for each opcode,
every bus cycle compared) and Klaus Dormann's functional test (GPL-3.0; run,
never copied), both fetched into `.cache/bbc/cputests` by
`node ports/beeb/tools/cputests.ts` and skipped until then; the assembler; the
test ROM (`ports/beeb/roms/testrom.s`, ours), which sets modes 0 to 7, reads
the keyboard, counts both VIAs' timer interrupts and drives the 8271 by NMI on
a disc the test makes, reporting through a debug port only `beeb -test` has,
its frames compared by their hashes; the sound chip's pitch and level, from
a ROM of the test's own; a state saved and carried on from exactly, and the
resume; the ROMs-needed page; the manifest; what a member of the group and
someone outside it find in the image; the picture's runs against a
build that draws every character by itself (`-DVIDEO_PLAIN=0`), frame by
frame. The translator, in OSSys, against the native interpreter: what each
prints and the state each ends in after Dormann's test run on the machine
itself, the four workloads and the test ROM's timings.
`beeb -script <file>` drives the machine for the tests (`src/script.c`).
`BBC_TEST_ROMS=<dir>` (a directory outside the tree holding the user's own
ROMs) adds MOS 1.20's boot, keyboard, clocks and VIAs, a BASIC program's
picture by its hash, and, with each DFS found there, a disc booted, listed,
saved to and written back, the start's beep and SOUND's pitch, the links,
and the disc filing system chosen. In OSSys (once `pnpm ports beeb` has
built it) the sound reaches the Audio module at its pitch with no underrun.
`tests/bbc.spec.ts` opens `!BBCMicro` on the
desktop and checks its page, and runs three workloads with the translator
and without, which must end the same; with `BBC_TEST_ROMS`, it uploads the ROMs,
types at the prompt, checks the machine's pace, boots a disc by a
double-click, and opens Configure ▸ BBC Micro, the menu, and a disc dropped
on a machine.

Licence: BSD-3-Clause. NOTICE says what in it comes from others' work.
