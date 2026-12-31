// The BBC Micro personality (ports/beeb), built for this machine with gcc and run natively: the 6502 against the test
// suites (SingleStepTests' NMOS cases, a sample of 100 an opcode, and Klaus Dormann's functional test, each fetched
// into .cache/bbc/cputests by ports/beeb/tools/cputests.ts, never into the tree: skipped until fetched), the
// assembler, the component's own test ROM (modes 0 to 7 by their frames' hashes, the keyboard matrix and its
// interrupt, both VIAs' timer interrupts, the 8271 reading and writing a disc image the test makes), the ROMs-needed
// page, and the manifest. With the user's own ROMs in a directory named by BBC_TEST_ROMS (never in the tree; any names),
// MOS 1.20 boots to BASIC, the keyboard, the clocks and the VIAs are tried through it, a BASIC program's picture is
// compared by its hash, and each Acorn DFS (and CUC DOS) found there boots, lists, saves to and writes back a disc.
import { execFile, spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { chmodSync, copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { beforeAll, describe, expect, it } from "vitest";
import { bootStack, FakeAudio, matches, out, parseManifest, root, shutDown, type Stack } from "@ossys/test-kit";
import { AsmError, assemble, image } from "../ports/beeb/tools/asm6502.ts";
import { catalogue, dsd, readFile, ssd } from "../ports/beeb/tools/dfsimg.ts";

const here = fileURLToPath(new URL("../ports/beeb/", import.meta.url));
const cache = fileURLToPath(new URL(".cache/bbc/", root));
const cputests = join(cache, "cputests");
const haveGcc = spawnSync("gcc", ["--version"]).status === 0;
let beeb = "", testrom = "", tonerom = "", plainless = "", romdir = "";
/** The measuring ROM's workloads (roms/bench.s): processor-bound, screen-filling, code that changes itself, the picture tried. */
const WORKS = [0, 1, 2, 3];

/** A ROM of the test's own in place of the MOS: the sound chip's tone channel 0 at divider 284 (250 kHz / 568, 440.1 Hz)
 * at full level, the other channels silent, written as the MOS writes it (the byte on the system VIA's port A, the
 * addressable latch's bit 0, sound write enable, low then high); then a count in &70 and &71 for ever. */
const TONE = `
        .org $C000
reset:  SEI
        LDX #$FF
        TXS
        LDA #$FF
        STA $FE43
        LDA #$0F
        STA $FE42
        LDA #$08
        STA $FE40
        LDX #0
next:   LDA bytes,X
        BEQ loop
        STA $FE4F
        LDA #$00
        STA $FE40
        LDA #$08
        STA $FE40
        INX
        BNE next
loop:   INC $70
        BNE loop
        INC $71
        JMP loop
bytes:  .byte $8C, $11, $90, $BF, $DF, $FF, 0
        .org $FFFA
        .word reset, reset, reset
`;

/** The strongest frequency from `lo` to `hi` Hz of a signal, by a discrete Fourier transform at each whole hertz. */
function pitch(x: ArrayLike<number>, rate: number, lo = 200, hi = 1000): number {
  let best = 0, at = 0;
  for (let f = lo; f <= hi; f++) {
    let re = 0, im = 0;
    for (let i = 0; i < x.length; i++) { const a = (2 * Math.PI * f * i) / rate; re += x[i]! * Math.cos(a); im += x[i]! * Math.sin(a); }
    if (re * re + im * im > best) { best = re * re + im * im; at = f; }
  }
  return at;
}
const rms = (x: ArrayLike<number>) => { let s = 0; for (let i = 0; i < x.length; i++) s += x[i]! * x[i]!; return Math.sqrt(s / x.length); };
/** beeb -wav's samples: 16-bit, one channel, 31250 a second. */
const samples = (file: string) => { const b = readFileSync(file); return new Int16Array(b.buffer, b.byteOffset, b.length >> 1); };

beforeAll(() => {
  if (!haveGcc) return;
  const dir = mkdtempSync(join(tmpdir(), "beeb-"));
  beeb = join(dir, "beeb");
  const src = join(here, "src");
  const cc = spawnSync("gcc", ["-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-format-truncation", "-Werror", "-o", beeb,
    ...readdirSync(src).filter((f) => f.endsWith(".c")).map((f) => join(src, f))], { encoding: "utf8" });
  if (cc.status !== 0) throw new Error(cc.stderr);
  testrom = join(dir, "testrom.bin");
  writeFileSync(testrom, image(assemble(readFileSync(join(here, "roms/testrom.s"), "utf8")), 0xc000, 0x4000));
  tonerom = join(dir, "tone.rom");
  writeFileSync(tonerom, image(assemble(TONE), 0xc000, 0x4000));
  romdir = dir;
  const bench = readFileSync(join(here, "roms/bench.s"), "utf8");
  for (const w of WORKS) writeFileSync(join(dir, `bench${w}.rom`), image(assemble(`WORK = ${w}\n${bench}`), 0xc000, 0x4000));
  // (And the picture drawn a character at a time throughout, as the first builds drew it: what the plain runs must equal.)
  plainless = join(dir, "beeb-plainless");
  const cc2 = spawnSync("gcc", ["-O2", "-DVIDEO_PLAIN=0", "-o", plainless, ...readdirSync(src).filter((f) => f.endsWith(".c")).map((f) => join(src, f))], { encoding: "utf8" });
  if (cc2.status !== 0) throw new Error(cc2.stderr);
}, 120_000);

const run = (args: string[], timeout = 60_000) => spawnSync(beeb, args, { encoding: "utf8", timeout });
const text = (t: string) => new TextEncoder().encode(t);
/** A disc of our own: a title, a !BOOT that prints (run by *EXEC, boot option 3) and a second file. */
const testDisc = (title = "TESTDISC") => ssd({ title, boot: 3, files: [
  { name: "!BOOT", data: text('PRINT "BOOTED"\r') }, { name: "HELLO", data: text("hello\r"), load: 0x3000 }] });
/** Runs beeb with a script (src/script.c) and gives what it printed, the screens' blank lines left out. */
function script(args: string[], lines: string[]): string {
  const dir = mkdtempSync(join(tmpdir(), "beeb-s-"));
  try {
    writeFileSync(join(dir, "s"), `${lines.join("\n")}\nquit\n`);
    const r = run([...args, "-script", join(dir, "s")], 120_000);
    if (r.status !== 0) throw new Error(`beeb ended ${r.status}: ${r.stderr}`);
    return r.stdout.split("\n").filter((l) => l !== "|").join("\n");
  } finally { rmSync(dir, { recursive: true, force: true }); }
}

describe("the assembler", () => {
  it("encodes each addressing mode, and refuses what cannot be", () => {
    const bytes = (src: string) => [...image(assemble(`.org $1000\n${src}`), 0x1000, 0x10)].slice(0, [...assemble(`.org $1000\n${src}`).keys()].length);
    expect(bytes("LDA #$12")).toEqual([0xa9, 0x12]);
    expect(bytes("LDA $12")).toEqual([0xa5, 0x12]);
    expect(bytes("LDA $12,X")).toEqual([0xb5, 0x12]);
    expect(bytes("LDX $12,Y")).toEqual([0xb6, 0x12]);
    expect(bytes("LDA $1234")).toEqual([0xad, 0x34, 0x12]);
    expect(bytes("LDA &1234,X")).toEqual([0xbd, 0x34, 0x12]);
    expect(bytes("LDA $1234,Y")).toEqual([0xb9, 0x34, 0x12]);
    expect(bytes("LDA ($12,X)")).toEqual([0xa1, 0x12]);
    expect(bytes("LDA ($12),Y")).toEqual([0xb1, 0x12]);
    expect(bytes("JMP ($1234)")).toEqual([0x6c, 0x34, 0x12]);
    expect(bytes("ASL A")).toEqual([0x0a]);
    expect(bytes("ROL")).toEqual([0x2a]);
    expect(bytes("x: BNE x")).toEqual([0xd0, 0xfe]);
    expect(bytes("JMP fwd\nfwd: LDA #>fwd")).toEqual([0x4c, 0x03, 0x10, 0xa9, 0x10]);
    expect(bytes("v = %101 + 'A'\n.byte v, \"hi\"\n.word $BEEF")).toEqual([0x46, 0x68, 0x69, 0xef, 0xbe]);
    expect(() => assemble(".org 0\nx: BNE y\n.fill 200\ny: RTS")).toThrow(AsmError);
    expect(() => assemble("STA #1")).toThrow(/no imm form/);
  });

  it("assembles the test ROM to 16K with its vectors at the top", () => {
    const rom = image(assemble(readFileSync(join(here, "roms/testrom.s"), "utf8")), 0xc000, 0x4000);
    expect(rom.length).toBe(0x4000);
    expect(rom[0x3ffc]! | (rom[0x3ffd]! << 8)).toBe(0xc000);
  });
});

describe.skipIf(!haveGcc)("the 6502", { timeout: 60_000 }, () => {
  const sst = join(cputests, "sst-6502-100.txt"), dormann = join(cputests, "6502_functional_test.bin");
  it.skipIf(!existsSync(sst))("passes SingleStepTests' NMOS cases: registers, memory and every bus cycle", () => {
    const r = run(["--cputest", sst], 120_000);
    expect(r.stderr).toBe("");
    expect(r.stdout).toBe("cputest: 25600 passed, 0 failed\n");
  });
  it.skipIf(!existsSync(dormann))("passes Klaus Dormann's functional test", () => {
    const r = run(["--dormann", dormann], 120_000);
    expect(r.stdout).toMatch(/^dormann: stopped at 3469 /);
    expect(r.status).toBe(0);
  });
});

describe.skipIf(!haveGcc)("the machine, on the test ROM", { timeout: 60_000 }, () => {
  it("draws modes 0 to 7, reads the keyboard, takes both VIAs' timer interrupts, and reads and writes a disc", () => {
    const dir = mkdtempSync(join(tmpdir(), "beeb-d-")), disc = join(dir, "t.ssd");
    writeFileSync(disc, testDisc());
    const r = run(["-test", "-mos", testrom, "-hold", "41", disc]);
    expect(r.status).toBe(0);
    expect(r.stdout).toBe([
      "testrom 1",
      // Each mode's frame, by its hash: each was looked at when it was made (modes 0 to 6 the pattern, mode 3 and 6
      // with their blank lines between rows; mode 7's page with double height, colours, mosaics and backgrounds).
      "M0", "frame 7be10d731579bb25",
      "M1", "frame 57ae4f025c977325",
      "M2", "frame 915e65a682b62325",
      "M3", "frame 1d723eccbac987a5",
      "M4", "frame 1a5d08e785fb6325",
      "M5", "frame 0ca4b5515272f325",
      "M6", "frame 7947766f61bb35a5",
      "M7", "frame 3bd46325d1e65c45",
      // A held (the test holds it), X not; the keyboard's interrupt raised by A while it scans by itself.
      "K41=01", "K42=00", "CA2=01",
      // 16 underflows of a 1248 microsecond timer in a frame of 312 lines of 64; the one-shot timer's one.
      "T1=10 T2=01",
      // The 8271: track 0 sector 0 read (the title's first four bytes), track 1 sector 1 written and read back (the sum
      // of 0 to 255), a seek to track 5 and its track register, the drive's status (ready, not at track 0).
      "D 0054455354 00 00 80 00 05 04", "",
    ].join("\n"));
    // Written back into the image at the end: track 1 sector 1 is 0 to 255.
    expect([...readFileSync(disc).subarray(11 * 256, 12 * 256)]).toEqual([...Array(256).keys()]);
    rmSync(dir, { recursive: true, force: true });
    // With no disc in the drive, every transfer ends "not ready".
    expect(run(["-test", "-mos", testrom]).stdout).toMatch(/\nD 1000000000 10 10 00 00 05 00\n$/);
  });
});

describe.skipIf(!haveGcc)("the picture's plain runs", { timeout: 120_000 }, () => {
  it("draw what the character clock draws: the test ROM's modes, and 150 frames of registers, palette and clock rates changed at random", () => {
    for (const args of [["-test", "-mos", testrom, "-hold", "41"], ["-test", "-dump", "-mos", join(romdir, "bench3.rom")], ["-test", "-dump", "-mos", join(romdir, "bench1.rom")]]) {
      const now = run(args), was = spawnSync(plainless, args, { encoding: "utf8", timeout: 60_000 });
      expect(now.status).toBe(0);
      expect(now.stdout.split("\n").length).toBeGreaterThan(args.includes("-hold") ? 20 : args[3]!.endsWith("3.rom") ? 150 : 3);
      expect(now.stdout).toBe(was.stdout);
    }
  });
});

describe.skipIf(!haveGcc)("sound, states and the resume, on a ROM of the test's own", { timeout: 60_000 }, () => {
  it("plays the sound chip's tone at its pitch and level", () => {
    const dir = mkdtempSync(join(tmpdir(), "beeb-w-")), wav = join(dir, "t.raw");
    try {
      expect(run(["-mos", tonerom, "-frames", "50", "-wav", wav]).status).toBe(0);
      const x = samples(wav);
      expect(x.length).toBe(50 * 625);
      // (A tenth of a second from the middle: a square wave of the full level, the steady part filtered away.)
      const mid = x.subarray(15625, 15625 + 3125);
      expect(pitch(mid, 31250)).toBe(440);
      expect(rms(mid)).toBeGreaterThan(7000);
      expect(rms(mid)).toBeLessThan(9000);
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

  it("saves a state and carries on from it exactly; a machine left by a suspended session comes back, and one that ended does not", () => {
    const dir = mkdtempSync(join(tmpdir(), "beeb-st-")), st = join(dir, "m.state"), s = join(dir, "s"), inst = join(dir, "inst");
    const go = (lines: string[], args: string[] = []) => {
      writeFileSync(s, `${lines.join("\n")}\nquit\n`);
      const r = run(["-mos", tonerom, ...args, "-script", s]);
      expect(r.status, r.stderr).toBe(0);
      return r.stdout.trim().split("\n");
    };
    try {
      const a = go(["wait 20", `savestate ${st}`, "wait 30", "peek 70 2", "clock"]);
      const b = go(["wait 30", "peek 70 2", "clock"], ["-state", st]);
      expect(a[0]).toBe("savestate 0");
      expect(b).toEqual(a.slice(1));
      expect(b[1]).toMatch(/^clock 100 cs, /);
      // The instance's state (here -statedir; in OSSys /tmp/beeb): left by a machine that did not end ("die", as a
      // suspended session leaves it), taken up by the next started with the same arguments, removed when that ends.
      const args = ["-statedir", inst];
      const died = go(["wait 40", "peek 70 2", "clock", "die"], args);
      expect(died[1]).toMatch(/^clock 80 cs, /);
      expect(readdirSync(inst).filter((f) => f.endsWith(".state"))).toHaveLength(1);
      expect(go(["peek 70 2", "clock"], args)).toEqual(died);
      expect(readdirSync(inst).filter((f) => f.endsWith(".state"))).toHaveLength(0);
      expect(go(["clock"], args)[0]).toMatch(/^clock 0 cs, /);
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });
});

describe.skipIf(!haveGcc)("the user's ROMs", { timeout: 60_000 }, () => {
  it("knows ROMs by their contents, and says what is wanted and where when there is no MOS", () => {
    const dir = mkdtempSync(join(tmpdir(), "roms-"));
    try {
      // A sideways ROM of our own (a header with its copyright string) and a file that is no ROM.
      const rom = new Uint8Array(0x4000);
      rom[6] = 0x82; rom[7] = 13; rom.set(new TextEncoder().encode("TEST\0(C)OSSys"), 9);
      writeFileSync(join(dir, "mine.rom"), rom);
      writeFileSync(join(dir, "notes.txt"), "not a ROM");
      const shot = join(dir, "page");
      const r = run(["-roms", dir, "-shot", shot]);
      expect(r.status).toBe(1);
      expect(r.stderr).toBe(`BBC Micro: ROMs needed. Put OS 1.20 and BASIC II, and a DFS to read discs, in ${dir}.\n`
        + "Any file names will do: they are known by their contents.\n"
        + `  ${dir}/mine.rom: a sideways ROM\n`);
      expect(existsSync(`${shot}-roms.png`)).toBe(true);
      // SHA-1, as the table uses it (FIPS 180-4's example).
      writeFileSync(join(dir, "abc"), "abc");
      expect(run(["--sha1", join(dir, "abc")]).stdout).toBe("a9993e364706816aba3e25717850c26c9cd0d89d\n");
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

  // The user's ROMs, never in the tree: BBC_TEST_ROMS names a directory holding OS 1.20 and BASIC II (any names: the
  // owner's have spaces and brackets), and perhaps DFSs.
  const roms = process.env.BBC_TEST_ROMS;
  it.skipIf(!roms || !haveGcc)("boots to BASIC with them, and answers PRINT 2+2", () => {
    const r = run(["-roms", roms!, "-frames", "400", "-type", "PRINT 2+2\r", "-screen"], 120_000);
    expect(r.stdout).toContain("|BBC Computer 32K");
    expect(r.stdout).toContain("|BASIC");
    expect(r.stdout).toMatch(/\|>PRINT 2\+2\n\| +4\n\|>/);
  });
});

/** The owner's ROMs by what they are (their SHA-1), whatever their names. */
const KNOWN: Record<string, string> = {
  "0d9bcaf6a393c9ce2359ed700ddb53c232c2c45d": "mos", "4a7393f3a45ea309f744441c16723e2ef447a281": "basic",
  "7e3c536baeae84d6498a14e8405319e01ee78232": "dnfs", "5c1fc9363b23d5e798477ee0017045c3417c71a1": "dnfs",
  "a5548f339e31382898ff4fa74e2a806f18bac5b9": "dfs09", "5cc0f14b8f46855c70eaa653cca4ad079b458732": "dfs09",
  "ca3c1f9e89799459b6fd5197304129441443ca54": "cuc",
};
const owned = new Map<string, string>();
if (process.env.BBC_TEST_ROMS) {
  for (const f of readdirSync(process.env.BBC_TEST_ROMS)) {
    const path = join(process.env.BBC_TEST_ROMS, f), kind = KNOWN[createHash("sha1").update(readFileSync(path)).digest("hex")];
    if (kind && !owned.has(kind)) owned.set(kind, path);
  }
}
/** A folder outside the tree holding copies of the owner's ROMs of those kinds, under their own names. */
function romsOf(kinds: string[]): string {
  const dir = mkdtempSync(join(tmpdir(), "beeb-r-"));
  for (const k of kinds) copyFileSync(owned.get(k)!, join(dir, owned.get(k)!.split("/").pop()!));
  return dir;
}
const mosBasic = owned.has("mos") && owned.has("basic") && haveGcc;

describe.skipIf(!mosBasic)("MOS 1.20 and BASIC II", { timeout: 60_000 }, () => {
  it("keyboard, Escape, f-keys, Copy, Break, the clocks, the user VIA by *FX, the cursor by VDU 23", () => {
    const dir = romsOf(["mos", "basic"]);
    try {
      const out = script(["-roms", dir], [
        "wait 150", "clock",
        // 250 vertical syncs by OSBYTE 19 against TIME (the first a part); the emulated clock against the frames.
        "type T%=TIME:FOR I%=1 TO 250:A%=19:CALL &FFF4:NEXT:PRINT TIME-T%\\r", "wait 300", "clock",
        // Auto-repeat: A held 2 s (the MOS's 50 cs delay, then every 8 cs: 20 in all); Escape; Ctrl-U clears a line.
        "hold 41", "wait 100", "release 41", "type \\r", "type REPEAT:UNTIL FALSE\\r", "wait 10", "press 70",
        "type XYZ", "hold 01", "type U", "release 01",
        // f1 by *KEY; the line above copied by the cursor keys and Copy.
        "type *KEY1 PRINT \"F\"+\"1\"|M\\r", "press 71", "wait 10", "type PRINT \"COP\"+\"IED\"\\r",
        "press 39 2", "press 69 18", "type \\r",
        // The user VIA's port B by *FX151 and *FX150; the cursor off and on (R10's blink bits).
        "type *FX151,98,255\\r", "type *FX151,96,85\\r", "type A%=150:X%=96:PRINT ~USR(&FFF4)\\r",
        "type VDU 23,1,0;0;0;0;\\r", "wait 5", "video", "type VDU 23,1,1;0;0;0;\\r", "wait 5", "video", "wait 20", "screen",
        // Break keeps the program (OLD); Ctrl-Break is a hard reset (the banner with the memory's size).
        "type 10 PRINT \"KEPT\"\\r", "break", "wait 100", "type OLD\\r", "type LIST\\r", "wait 20", "screen",
        "hold 01", "break", "wait 5", "release 01", "wait 100", "screen",
      ]);
      const clocks = [...out.matchAll(/clock (\d+) cs, (\d+) frames/g)].map((m) => [Number(m[1]), Number(m[2])]);
      expect(clocks[1]![1]! - clocks[0]![1]!).toBe((clocks[1]![0]! - clocks[0]![0]!) / 2);   // 50 frames a second
      expect(out).toMatch(/4:NEXT:PRINT TIME-T%\n\| +499\n/);
      expect(out).toContain(`|>${"A".repeat(20)}\n|Mistake`);
      expect(out).toContain("|>REPEAT:UNTIL FALSE\n|Escape\n|>*KEY1");
      expect(out).toContain('|>PRINT "F"+"1"\n|F1\n');
      expect(out).toContain('|>PRINT "COP"+"IED"\n|COPIED\n|>PRINT "COP"+"IED"\n|COPIED\n');
      expect(out).toMatch(/A%=150:X%=96:PRINT ~USR\(&FFF4\)\n\| {2}B1556096\n/);
      const r10 = [...out.matchAll(/^latch .. ula .. crtc(?: ..){10} (..)/gm)].map((m) => m[1]);
      expect(r10).toEqual(["20", "72"]);
      expect(out).toMatch(/\|BBC Computer\n\|BASIC\n\|>OLD\n\|>LIST\n\| +10 PRINT "KEPT"/);
      expect(out.slice(out.lastIndexOf("KEPT"))).toContain("|BBC Computer 32K\n|BASIC\n|>");   // Ctrl-Break: a hard reset
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

  it("sounds the start's beep, and SOUND at the pitch the MOS asks of the chip; the links give the mode at the start", () => {
    const dir = romsOf(["mos", "basic"]), wav = join(dir, "s.raw");
    try {
      script(["-roms", dir, "-wav", wav], ["wait 150", "type SOUND 1,-15,89,40\\r", "wait 150"]);
      const x = samples(wav), tenth = (t: number) => x.subarray(t * 3125, (t + 1) * 3125);
      // The beep at the start, within its first second; then quiet until SOUND, two seconds (40 twentieths) of a tone.
      expect([...Array(10).keys()].some((t) => rms(tenth(t)) > 2000)).toBe(true);
      expect(rms(tenth(30))).toBeLessThan(50);
      const loud = [...Array(Math.floor(x.length / 3125)).keys()].filter((t) => t > 10 && rms(tenth(t)) > 4000);
      expect(loud.length).toBeGreaterThanOrEqual(18);
      expect(loud.length).toBeLessThanOrEqual(21);
      // Pitch 89 (the A above middle C in the User Guide's table): MOS 1.20 writes the divider 278 to the chip, which at
      // 4 MHz / 32 / 278 sounds 449.6 Hz. (So a Model B plays that note somewhat sharp, as the MOS's own table has it.)
      expect(Math.abs(pitch(tenth(loud[10]!), 31250) - 450)).toBeLessThanOrEqual(3);
      // The keyboard links (Configure's "Screen mode at the start"): mode 0's 80 columns, R1 = 80, from the start.
      const v = script(["-roms", dir, "-opt", "mode=0"], ["wait 150", "video"]);
      expect(v).toMatch(/^latch .. ula .. crtc .. 50 /m);
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

  it("runs a BASIC program: a timed loop and a mode 2 drawing, its picture by its hash", () => {
    const dir = romsOf(["mos", "basic"]);
    try {
      // Eight bars of the colours, a white diamond of lines over them, the time the drawing took (2.60 s). The
      // picture was looked at when its hash was pinned.
      const out = script(["-roms", dir], [
        "wait 150", "type 10 MODE 2:T%=TIME\\r", "type 20 FOR I%=0 TO 7:GCOL 0,I%\\r",
        "type 30 MOVE I%*160,0:MOVE I%*160+159,0\\r", "type 40 PLOT 85,I%*160,1023:PLOT 85,I%*160+159,1023:NEXT\\r",
        "type 50 GCOL 0,15:FOR R%=0 TO 300 STEP 30\\r",
        "type 60 MOVE 640+R%,512:DRAW 640,512+R%:DRAW 640-R%,512:DRAW 640,512-R%:DRAW 640+R%,512:NEXT\\r",
        "type 70 COLOUR 0:COLOUR 135:PRINT TAB(2,2);\"OSSys\";TAB(2,4);TIME-T%\\r", "type 80 GOTO 80\\r",
        "type RUN\\r", "wait 200", "hash", "wait 2",
      ]);
      expect(out.trim()).toBe("frame 35677762e8d4cef5");
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });
});

describe.skipIf(!mosBasic)("discs, with the owner's disc filing systems", { timeout: 60_000 }, () => {
  it("fits one disc filing system, the newest Acorn one, and says so", () => {
    const r = run(["-list", "-roms", process.env.BBC_TEST_ROMS!]);
    const dfs = owned.has("dnfs") ? "DNFS 1.20" : owned.has("dfs09") ? "DFS 0" : owned.has("cuc") ? "CUC DOS" : "";
    if (dfs) expect(r.stdout).toMatch(new RegExp(`: ${dfs}[^\n]*, slot 14\n`));
    expect(r.stdout.match(/, slot 14\n/g)?.length ?? 0).toBe(dfs ? 1 : 0);
  });

  for (const fs of ["dnfs", "dfs09", "cuc"]) {
    it.skipIf(!owned.has(fs))(`${fs}: boots a disc as Shift-Break does, lists it, saves to it and writes it back`, () => {
      const dir = romsOf(["mos", "basic", fs]), disc = join(dir, "t.ssd");
      writeFileSync(disc, testDisc());
      try {
        const out = script(["-roms", dir, disc], [
          "wait 250", "type *CAT\\r", "wait 100", "type 10 PRINT \"SAVED\"\\r", "type SAVE \"PROG\"\\r", "wait 100",
          "type NEW\\r", "type CHAIN \"PROG\"\\r", "wait 100", "screen",
        ]);
        expect(out).toContain('|>PRINT "BOOTED"\n|BOOTED\n');
        expect(out).toMatch(/\|TESTDISC \(00\)\n\|(S\/D )?Drive 0 +Option 3 \(EXEC\)/);   // (CUC DOS says "S/D Drive 0")
        expect(out).toContain('|>CHAIN "PROG"\n|SAVED\n');
        // Written back into the image (by a new file renamed over it) when the machine ended.
        const cat = catalogue(new Uint8Array(readFileSync(disc)));
        expect(cat.files.map((f) => f.name)).toEqual(["$.PROG", "$.HELLO", "$.!BOOT"]);
        expect(readdirSync(dir).filter((f) => f.endsWith(".new"))).toEqual([]);
      } finally { rmSync(dir, { recursive: true, force: true }); }
    });
  }

  it.skipIf(!owned.has("cuc") || (!owned.has("dnfs") && !owned.has("dfs09")))("fits the disc filing system chosen in Configure, and boots by Break where the links say so", () => {
    const dir = romsOf(["mos", "basic", "cuc", owned.has("dnfs") ? "dnfs" : "dfs09"]), disc = join(dir, "t.ssd");
    writeFileSync(disc, testDisc());
    try {
      expect(run(["-list", "-roms", dir, "-opt", "dfs=CUC DOS 1.00"]).stdout).toMatch(/: CUC DOS 1\.00, slot 14\n/);
      const out = script(["-roms", dir, "-noboot", "-opt", "dfs=CUC DOS 1.00", "-opt", "boot=break", disc], ["wait 150", "break", "wait 250", "screen"]);
      expect(out).toContain("|BBC Computer");
      expect(out).toContain('|>PRINT "BOOTED"\n|BOOTED\n');
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });

  it.skipIf(!owned.has("dnfs") && !owned.has("dfs09"))("reads a .dsd's second side as drive 2 and drive 1; a protected disc refuses; an image that cannot be written keeps its changes apart", () => {
    const dir = romsOf(["mos", "basic", owned.has("dnfs") ? "dnfs" : "dfs09"]), ro = join(dir, "ro"), apart = join(dir, "apart");
    mkdirSync(ro);
    writeFileSync(join(dir, "two.dsd"), dsd(ssd({ title: "SIDE0", files: [] }), ssd({ title: "SIDE1", files: [{ name: "B", data: text("b") }] })));
    writeFileSync(join(dir, "one.ssd"), ssd({ title: "DRIVE1", tracks: 40, files: [] }));
    writeFileSync(join(ro, "fixed.ssd"), testDisc("FIXED"));
    chmodSync(ro, 0o555);
    try {
      const out = script(["-roms", dir, "-noboot", "-wp", "-drive1", join(dir, "one.ssd"), join(dir, "two.dsd")], [
        "wait 150", "type *CAT 2\\r", "wait 100", "type *CAT 1\\r", "wait 100", "type SAVE \"P\"\\r", "wait 100", "screen",
      ]);
      expect(out).toMatch(/\|SIDE1 \(00\)\n\|Drive 2 [^]*\| +B\n/);
      expect(out).toMatch(/\|DRIVE1 \(00\)\n\|Drive 1 /);
      expect(out).toContain('|>SAVE "P"\n|Disk read only\n');
      // The image in a folder that may not be written: SAVE goes to a copy apart, which is read again next time.
      const save = ["wait 150", "type 10 PRINT \"KEPT\"\\r", "type SAVE \"K\"\\r", "wait 100"];
      script(["-roms", dir, "-noboot", "-apart", apart, join(ro, "fixed.ssd")], save);
      expect(catalogue(new Uint8Array(readFileSync(join(ro, "fixed.ssd")))).files.length).toBe(2);
      // (The copy, and beside it the original's path, by which a machine's menu names it.)
      const copies = readdirSync(apart).filter((f) => f.endsWith(".ssd"));
      expect(copies).toHaveLength(1);
      expect(readFileSync(join(apart, `${copies[0]}.name`), "utf8")).toBe(join(ro, "fixed.ssd"));
      expect(readFile(new Uint8Array(readFileSync(join(apart, copies[0]!))), "K")).toBeDefined();
      const again = script(["-roms", dir, "-noboot", "-apart", apart, join(ro, "fixed.ssd")], ["wait 150", "type CHAIN \"K\"\\r", "wait 100", "screen"]);
      expect(again).toContain('|>CHAIN "K"\n|KEPT\n');
    } finally { chmodSync(ro, 0o755); rmSync(dir, { recursive: true, force: true }); }
  });
});

// In OSSys (the whole stack in Node), beeb built with ossys-cc (pnpm ports beeb): its sound reaches the Audio module
// through /dev/dsp, at its pitch, paced by the device, with no underrun. Skipped until the port is built (BEEB_WASM=<file>
// tries another build of it).
const wasmBeeb = process.env.BEEB_WASM ? new URL(`file://${process.env.BEEB_WASM}`) : new URL(".cache/ports/systems/bbc/bin/beeb", root), bash = new URL("bin/bash", out);
// The translator exists only in the program built for OSSys, so it is tried there, against the interpreter built for
// this machine: what each prints and the state each ends in (registers, cycles, instructions, a hash of the RAM).
describe.skipIf(!existsSync(wasmBeeb) || !haveGcc)("the translator, in OSSys", { timeout: 300_000 }, () => {
  it("ends exactly where the interpreter does: the 6502 suite on the machine, work of our own, code that changes itself, the picture; and the test ROM's timings", async () => {
    const dormann = join(cputests, "6502_functional_test.bin");
    const files: Record<string, URL> = { "usr/lib/personalities/bbc.json": new URL(`file://${join(here, "personality.json")}`), "usr/systems/bbc/bin/beeb": wasmBeeb,
      "home/testrom.bin": new URL(`file://${testrom}`) };
    for (const w of WORKS) files[`home/bench${w}.rom`] = new URL(`file://${join(romdir, `bench${w}.rom`)}`);
    if (existsSync(dormann)) files["home/dormann.bin"] = new URL(`file://${dormann}`);
    // (Each: beeb's arguments, with the file it runs last.)
    const cases: [string[], string][] = [...WORKS.map((w): [string[], string] => [["-test", "-dump", "-mos"], `bench${w}.rom`]),
      [["-test", "-dump", "-hold", "41", "-mos"], "testrom.bin"]];
    if (existsSync(dormann)) cases.push([["-frames", "2500", "-dump", "-flat"], "dormann.bin"]);
    let s: Stack | undefined;
    try {
      s = await bootStack(files);
      for (const [args, file] of cases) {
        const native = run([...args, file === "dormann.bin" ? dormann : file === "testrom.bin" ? testrom : join(romdir, file)], 120_000);
        expect(native.stdout).toMatch(/(^|\n)state pc /);
        const translated = await s.run(`/usr/systems/bbc/bin/beeb -nowindow ${args.join(" ")} /home/${file}`, 120_000);
        expect(translated, file).toBe(native.stdout);
        if (file === "testrom.bin") expect(translated).toContain("\nT1=10 T2=01\n");
        if (file === "dormann.bin") expect(translated).toMatch(/^state pc 3469 /);
      }
      // It was the translator that ran them, and it dropped blocks when code changed; the setting turns it off.
      const on = await s.run("/usr/systems/bbc/bin/beeb -nowindow -test -bench -mos /home/bench2.rom", 120_000);
      const did = /translator (\d+) blocks of \d+ instructions in \d+ bytes, \d+ live in \d+ bytes, (\d+) dropped/.exec(on);
      expect(Number(did?.[1]), on).toBeGreaterThan(5);
      expect(Number(did?.[2])).toBeGreaterThan(0);
      const off = await s.run("/usr/systems/bbc/bin/beeb -nowindow -test -bench -dump -opt translate=off -mos /home/bench2.rom", 120_000);
      expect(off).toContain("translator off\n");
      expect(off.split("\n").filter((l) => !/^(bench|translator) /.test(l)).join("\n")).toBe(run(["-test", "-dump", "-mos", join(romdir, "bench2.rom")]).stdout);
    } finally {
      if (s) await shutDown(s);
    }
  });
});

describe.skipIf(!existsSync(wasmBeeb) || !existsSync(bash) || !haveGcc)("sound in OSSys", { timeout: 120_000 }, () => {
  it("goes to the audio device through /dev/dsp at its pitch, paced by it, with no underrun", async () => {
    const audio = new FakeAudio("running");
    let s: Stack | undefined;
    const dir = mkdtempSync(join(tmpdir(), "beeb-a-"));
    try {
      copyFileSync(tonerom, join(dir, "tone.rom"));
      writeFileSync(join(dir, "tone.sh"), "/usr/systems/bbc/bin/beeb -mos /home/tone.rom -sound -frames 100\necho status $?\n");
      s = await bootStack({
        "usr/lib/personalities/bbc.json": new URL(`file://${join(here, "personality.json")}`), "usr/systems/bbc/bin/beeb": wasmBeeb,
        "bin/bash": bash, "bin/sh": new URL("sh", bash), "home/tone.rom": new URL(`file://${join(dir, "tone.rom")}`), "home/tone.sh": new URL(`file://${join(dir, "tone.sh")}`),
      }, {}, { audio });
      audio.run(1);
      const began = Date.now();
      const said = await s.run("/bin/bash /home/tone.sh", 60_000);
      expect(said).toBe("status 0\n");
      const took = Date.now() - began;
      audio.stop();
      const g = [...audio.gone, ...audio.streams.values()].filter((x) => x.ring.rate === 31250 && x.ring.channels === 1);
      expect(g).toHaveLength(1);
      expect(g[0]!.ring.underruns()).toBe(0);
      // Two seconds of the machine (100 frames), played at the device's pace (the run itself takes longer to start).
      expect(took).toBeGreaterThan(1_800);
      expect(g[0]!.played.length).toBeGreaterThan(31250);
      expect(pitch(g[0]!.played.slice(31250 / 2, 31250 / 2 + 3125), 31250)).toBe(440);
    } finally {
      audio.stop();
      if (s) await shutDown(s);
      rmSync(dir, { recursive: true, force: true });
    }
  });
});

describe("the manifest", () => {
  it("is a confinable personality's, the group bbc's, starting beeb", () => {
    const m = parseManifest(readFileSync(join(here, "personality.json"), "utf8"), "bbc.json");
    if (typeof m === "string") throw new Error(m);
    expect(m.kind).toBe("confined");
    expect(m.program).toBe("/usr/systems/bbc/bin/beeb");
    expect(m.group).toBe("bbc");
    expect(m.reach?.network).toBe(false);
    // (Its own folders, and the ROMs folder the user chose; nothing else of /home, nor /tmp: the base's ADR 0193.)
    expect(m.reach?.files).toEqual({ "/home/BBC": "rw", "/home/!Boot/Choices/emulators/BBC": "rw", "/home/!Boot/Resources/emulators/BBC": "ro", "/tmp/beeb": "rw" });
    expect(m.reach?.settings).toEqual({ "personalities.bbc.roms": "ro" });
    // Disc images, by their extension in any case, started as beeb -boot <image>.
    expect(m.recognise?.some((r) => matches(r, "/home/Elite.SSD", new Uint8Array(0)))).toBe(true);
    expect(m.recognise?.some((r) => matches(r, "/home/two.dsd", new Uint8Array(0)))).toBe(true);
    expect(m.recognise?.some((r) => matches(r, "/home/disc.adf", new Uint8Array(0)))).toBe(false);
  });
});

// The image as built, by the `ossys` command, whose user is in every group the image's access map names, or in none where
// no map is beside it. Skipped without an image built with the component.
const access = fileURLToPath(new URL(".cache/img-access.json", root));
describe.skipIf(!existsSync(access) || !readFileSync(access, "utf8").includes('"bbc"'))("in the image", { timeout: 180_000 }, () => {
  it("is there for a member of the group bbc, and not for anyone else", async () => {
    const dir = mkdtempSync(join(tmpdir(), "beeb-g-"));
    const main = fileURLToPath(new URL("packages/cli/src/main.ts", root));
    const as = (img: string, confined?: string) => new Promise<string>((done) => execFile("node", [main, "run", "--no-cache", "--image", img, ...(confined ? ["--option", "personalities.confined=bbc"] : []), "--mount", `${dir}:/tmp/d`, "/bin/bash", "-c",
      confined ?? 'ls -d /apps/Utilities/!BBCMicro /usr/systems/bbc/bin/beeb /usr/systems/bbc/configure/Configure.json /usr/bin/beeb /usr/lib/personalities/bbc 2>/dev/null; /tmp/d/a.ssd | head -n 1'],
    { timeout: 170_000 }, (_, stdout, stderr) => done(stdout + stderr)));
    try {
      writeFileSync(join(dir, "a.ssd"), ssd({ files: [] }), { mode: 0o755 });
      symlinkSync(fileURLToPath(new URL(".cache/img", root)), join(dir, "img"));
      const [member, other] = await Promise.all([as(fileURLToPath(new URL(".cache/img", root))), as(join(dir, "img"))]);
      expect(member).toMatch(/^\/apps\/Utilities\/!BBCMicro\n\/usr\/systems\/bbc\/bin\/beeb\n\/usr\/systems\/bbc\/configure\/Configure\.json\n/);
      expect(member).not.toMatch(/members of the group|\/usr\/bin\/beeb|\/usr\/lib\/personalities/);
      expect(other).toBe("/tmp/d/a.ssd: BBC Micro programs are for members of the group bbc\n");
      // Confined (the base's ADR 0193): a disc lent alone, as one dropped on a machine is, is written in place; what was not lent is not there.
      writeFileSync(join(dir, "t.ssd"), testDisc());
      copyFileSync(testrom, join(dir, "test.rom"));
      const beeb = "/usr/systems/bbc/bin/beeb -nowindow -test -mos /tmp/d/test.rom -hold 41 /tmp/d/t.ssd 2>&1";
      const held = await as(fileURLToPath(new URL(".cache/img", root)), `OSSYS_LEND=/tmp/d/test.rom ${beeb} | grep -c 't.ssd: No such file'; OSSYS_LEND=/tmp/d/test.rom:/tmp/d/t.ssd ${beeb} >/dev/null; ls /tmp/d`);
      expect(held).toBe("1\na.ssd\nimg\nt.ssd\ntest.rom\n");
      expect([...readFileSync(join(dir, "t.ssd")).subarray(11 * 256, 12 * 256)]).toEqual([...Array(256).keys()]);
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });
});

mkdirSync(cache, { recursive: true });
