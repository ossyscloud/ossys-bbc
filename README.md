# ossys-bbc

The BBC Micro personality: a component of OSSys. It runs a BBC Micro Model B
in a window, with the user's own ROMs. The program, `beeb`, is an emulator of
our own (BSD-3-Clause, as the base is): a cycle-exact 6502, the memory map
with sixteen paged ROM slots, both 6522 VIAs, the keyboard matrix, the 6845
CRTC and video ULA drawn as the beam goes, and the SAA5050's teletext with its
character rounding.

Optional: an image built without it simply has no BBC Micro. It builds on the
base and names nothing of it but the C bindings (`packages/c`).

## What is built (27 Dec 2026)

The plan has eleven stages for the Model B. Built: stage 1 (the 6502, the
scheduler, the assembler, the component), stage 2 (the machine to BASIC's
prompt from the user's ROMs: memory map, paged ROMs, VIAs, keyboard, CRTC and
ULA in modes 0 to 6, mode 7, the window, the ROM search and the ROMs-needed
page, the manifest, `!BBCMicro`), tried on Acorn's MOS 1.20, and stage 3
(discs: the 8271 by NMI, Acorn's DFS, `.ssd` and `.dsd` images, recognised by
the Filer and booted as Shift-Break boots them, written back). Not yet: sound,
the menu, drops into a running machine, zips, Configure ▸ BBC Micro, joysticks,
printing, save states and the resume after Suspend, tapes, the image as a
folder, the Master 128 and the Tube.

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
status 1. `!BBCMicro`'s `!Run` makes the folder first: `beeb`, being confined,
may only read it.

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

## How it plugs in

As every personality from a component: `ports/beeb/build.sh` builds
`/usr/bin/beeb` with `ossys-cc`, marks it as the confined personality `bbc`'s
program (the WebAssembly custom section `ossys.confine`) and installs
`ports/beeb/personality.json` as `/usr/lib/personalities/bbc.json`. The
manifest's `reach` gives it the Wimp, the Audio module and its process, no
network, `/home` read-write (its `!Boot` read-only, as every confined
program's), `/home/!Boot/Resources/emulators/BBC` read-only and
`/home/!Boot/Choices/emulators/BBC` read-write, `/tmp`, `/apps` and
`/host/dropped`. It recognises `.ssd` and `.dsd` files, started as
`beeb -boot <image>`. Its `desktop` gives the label "BBC Micro" (its windows
are marked so), the start `/apps/Utilities/!BBCMicro/!Boot` (its sprites) and
the extensions drawn with its own sprites (`bbc_file_ssd`, `bbc_file_dsd`).

## Tests

`tests/bbc.test.ts` builds `beeb` with gcc and runs it natively: the 6502
against SingleStepTests' NMOS cases (MIT; a sample of 100 for each opcode,
every bus cycle compared) and Klaus Dormann's functional test (GPL-3.0; run,
never copied), both fetched into `.cache/bbc/cputests` by
`node ports/beeb/tools/cputests.ts` and skipped until then; the assembler; the
test ROM (`ports/beeb/roms/testrom.s`, ours), which sets modes 0 to 7, reads
the keyboard, counts both VIAs' timer interrupts and drives the 8271 by NMI on
a disc the test makes, reporting through a debug port only `beeb -test` has,
its frames compared by their hashes; the ROMs-needed page; the manifest.
`beeb -script <file>` drives the machine for the tests (`src/script.c`).
`BBC_TEST_ROMS=<dir>` (a directory outside the tree holding the user's own
ROMs) adds MOS 1.20's boot, keyboard, clocks and VIAs, a BASIC program's
picture by its hash, and, with each DFS found there, a disc booted, listed,
saved to and written back. `tests/bbc.spec.ts` opens `!BBCMicro` on the
desktop and checks its page; with `BBC_TEST_ROMS`, it uploads the ROMs,
types at the prompt, checks the machine's pace, and boots a disc by a
double-click.

Licence: BSD-3-Clause. NOTICE says what in it comes from others' work.
