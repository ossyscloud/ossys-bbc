# ossys-bbc

The BBC Micro personality: a component of OSSys. It runs a BBC Micro Model B
in a window, with the user's own ROMs. The program, `beeb`, is an emulator of
our own (BSD-3-Clause, as the base is): a cycle-exact 6502, the memory map
with sixteen paged ROM slots, both 6522 VIAs, the keyboard matrix, the 6845
CRTC and video ULA drawn as the beam goes, and the SAA5050's teletext with its
character rounding.

Optional: an image built without it simply has no BBC Micro. It builds on the
base and names nothing of it but the C bindings (`packages/c`).

## What is built (26 Dec 2026)

The plan has eleven stages for the Model B. Built: stage 1 (the 6502, the
scheduler, the assembler, the component) and stage 2 (the machine to its first
BASIC prompt from the user's ROMs: memory map, paged ROMs, VIAs, keyboard,
CRTC and ULA in modes 0 to 6, mode 7, the window, the ROM search and the
ROMs-needed page, the manifest, `!BBCMicro`). Not yet: discs (the 8271 and
DFS, `.ssd`/`.dsd`, the recognition rules, write-back), sound, the menu,
Configure ▸ BBC Micro, joysticks, printing, save states and the resume after
Suspend, tapes, the image as a folder, the Master 128 and the Tube. The
manifest recognises no files until discs are read.

## ROMs

No ROM, disc image or other software that is not freely redistributable is in
this component or in any image built with it. The user puts their own ROMs in
`/home/!Boot/Resources/emulators/BBC/ROMs` (the constant `ROMS_DEFAULT_DIR` in
`ports/beeb/src/roms.c`), or a folder named by `beeb -roms <dir>` or
`BBC_ROMS`. Any file names will do: each file is known by the SHA-1 of its
contents, from a table whose hashes are those of MAME's BBC drivers. Wanted:
OS 1.20 and BASIC II, and an Acorn DFS for the 8271 (0.90, 0.98, DNFS 1.00 or
1.20) to read discs once discs are read. Watford's and Opus's DFSs, the 1770
DFSs and the Master's MOS 3.20 are known and named as not supported yet. Any
other 8K or 16K file with a sideways ROM's header is put in a slot under its
own name. BASIC goes in slot 15, the DFS in 14, the others from 13 down.

Without a MOS the window shows a teletext page saying what is wanted and
where; from a shell with no desktop `beeb` prints the same and ends with
status 1. `!BBCMicro`'s `!Run` makes the folder first: `beeb`, being confined,
may only read it.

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
`/host/dropped`. Its `desktop` gives the label "BBC Micro" (its windows are
marked so) and the start `/apps/Utilities/!BBCMicro/!Boot` (its sprite).

## Tests

`tests/bbc.test.ts` builds `beeb` with gcc and runs it natively: the 6502
against SingleStepTests' NMOS cases (MIT; a sample of 100 for each opcode,
every bus cycle compared) and Klaus Dormann's functional test (GPL-3.0; run,
never copied), both fetched into `.cache/bbc/cputests` by
`node ports/beeb/tools/cputests.ts` and skipped until then; the assembler; the
test ROM (`ports/beeb/roms/testrom.s`, ours), which sets modes 0 to 7 and
reports through a debug port only `beeb -test` has, its frames compared by
their hashes; the ROMs-needed page; the manifest. `BBC_TEST_ROMS=<dir>` (a
directory outside the tree holding the user's own OS 1.20 and BASIC II) adds a
boot to BASIC and `PRINT 2+2`. `tests/bbc.spec.ts` opens `!BBCMicro` on the
desktop and checks its page.

Licence: BSD-3-Clause. NOTICE says what in it comes from others' work.
