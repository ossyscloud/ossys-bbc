// The BBC Micro personality (ports/beeb), built for this machine with gcc and run natively: the 6502 against the test
// suites (SingleStepTests' NMOS cases, a sample of 100 an opcode, and Klaus Dormann's functional test, each fetched
// into .cache/bbc/cputests by ports/beeb/tools/cputests.ts, never into the tree: skipped until fetched), the
// assembler, the component's own test ROM (modes 0 to 7 by their frames' hashes, the keyboard matrix and its
// interrupt, both VIAs' timer interrupts), the ROMs-needed page, and the manifest. With the user's own ROMs in a
// directory named by BBC_TEST_ROMS (never in the tree), the machine boots to BASIC and answers PRINT 2+2.
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { beforeAll, describe, expect, it } from "vitest";
import { parseManifest, root } from "@ossys/test-kit";
import { AsmError, assemble, image } from "../ports/beeb/tools/asm6502.ts";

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

describe.skipIf(!haveGcc)("the 6502", () => {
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

describe.skipIf(!haveGcc)("the machine, on the test ROM", () => {
  it("draws modes 0 to 7, reads the keyboard, and takes both VIAs' timer interrupts", () => {
    const r = run(["-test", "-mos", testrom, "-hold", "41"]);
    expect(r.status).toBe(0);
    expect(r.stdout).toBe([
      "testrom 1",
      // Each mode's frame, by its hash: each was looked at when it was made (modes 0 to 6 the pattern, mode 3 and 6
      // with their blank lines between rows; mode 7's page with double height, colours, mosaics and backgrounds).
      "M0", "frame 7be10d731579bb25",
      "M1", "frame 57ae4f025c977325",
      "M2", "frame 915e65a682b62325",
      "M3", "frame 30d4be8bdcad87a5",
      "M4", "frame 1a5d08e785fb6325",
      "M5", "frame 0ca4b5515272f325",
      "M6", "frame 13ffb58fd60f35a5",
      "M7", "frame 02b79cb2755f5c45",
      // A held (the test holds it), X not; the keyboard's interrupt raised by A while it scans by itself.
      "K41=01", "K42=00", "CA2=01",
      // 16 underflows of a 1248 microsecond timer in a frame of 312 lines of 64; the one-shot timer's one.
      "T1=10 T2=01", "",
    ].join("\n"));
  });
});

describe.skipIf(!haveGcc)("the user's ROMs", () => {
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

  // The user's ROMs, never in the tree: BBC_TEST_ROMS names a directory holding OS 1.20 and BASIC II (any names).
  const roms = process.env.BBC_TEST_ROMS;
  it.skipIf(!roms)("boots to BASIC with them, and answers PRINT 2+2", () => {
    const r = run(["-roms", roms!, "-frames", "400", "-type", "PRINT 2+2\r", "-screen"], 120_000);
    expect(r.stdout).toContain("|BBC Computer 32K");
    expect(r.stdout).toContain("|BASIC");
    expect(r.stdout).toMatch(/\|>PRINT 2\+2\n\| +4\n\|>/);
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
  });
});

mkdirSync(cache, { recursive: true });
