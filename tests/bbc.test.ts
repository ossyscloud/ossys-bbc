// The BBC Micro personality (ports/beeb), built for this machine with gcc and run natively: the 6502 against the test
// suites (SingleStepTests' NMOS cases, a sample of 100 an opcode, and Klaus Dormann's functional test, each fetched
// into .cache/bbc/cputests by ports/beeb/tools/cputests.ts, never into the tree: skipped until fetched), the
// assembler, the component's own test ROM (modes 0 to 7 by their frames' hashes, the keyboard matrix and its
// interrupt, both VIAs' timer interrupts, the 8271 reading and writing a disc image the test makes), the ROMs-needed
// page, and the manifest. With the user's own ROMs in a directory named by BBC_TEST_ROMS (never in the tree; any names),
// MOS 1.20 boots to BASIC, the keyboard, the clocks and the VIAs are tried through it, a BASIC program's picture is
// compared by its hash, and each Acorn DFS (and CUC DOS) found there boots, lists, saves to and writes back a disc.
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { chmodSync, copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { beforeAll, describe, expect, it } from "vitest";
import { matches, parseManifest, root } from "@ossys/test-kit";
import { AsmError, assemble, image } from "../ports/beeb/tools/asm6502.ts";
import { catalogue, dsd, readFile, ssd } from "../ports/beeb/tools/dfsimg.ts";

const here = fileURLToPath(new URL("../ports/beeb/", import.meta.url));
const cache = fileURLToPath(new URL(".cache/bbc/", root));
const cputests = join(cache, "cputests");
const haveGcc = spawnSync("gcc", ["--version"]).status === 0;
let beeb = "", testrom = "";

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
      const copies = readdirSync(apart);
      expect(copies).toHaveLength(1);
      expect(readFile(new Uint8Array(readFileSync(join(apart, copies[0]!))), "K")).toBeDefined();
      const again = script(["-roms", dir, "-noboot", "-apart", apart, join(ro, "fixed.ssd")], ["wait 150", "type CHAIN \"K\"\\r", "wait 100", "screen"]);
      expect(again).toContain('|>CHAIN "K"\n|KEPT\n');
    } finally { chmodSync(ro, 0o755); rmSync(dir, { recursive: true, force: true }); }
  });
});

describe("the manifest", () => {
  it("is a confined personality's, everyone's, starting beeb", () => {
    const m = parseManifest(readFileSync(join(here, "personality.json"), "utf8"), "bbc.json");
    if (typeof m === "string") throw new Error(m);
    expect(m.kind).toBe("confined");
    expect(m.program).toBe("/usr/bin/beeb");
    expect(m.group).toBeUndefined();
    expect(m.reach?.network).toBe(false);
    expect(m.reach?.files?.["/home/!Boot/Resources/emulators/BBC"]).toBe("ro");
    // Disc images, by their extension in any case, started as beeb -boot <image>.
    expect(m.recognise?.some((r) => matches(r, "/home/Elite.SSD", new Uint8Array(0)))).toBe(true);
    expect(m.recognise?.some((r) => matches(r, "/home/two.dsd", new Uint8Array(0)))).toBe(true);
    expect(m.recognise?.some((r) => matches(r, "/home/disc.adf", new Uint8Array(0)))).toBe(false);
  });
});

mkdirSync(cache, { recursive: true });
