// Acorn DFS disc images, written and read: the catalogue in track 0's sectors 0 and 1 (eight characters of the title
// then 31 entries of a name's seven characters and its directory, the top bit marking it locked; then the title's last
// four characters, the cycle count, the entries' count times 8, the boot option in bits 4 and 5 of byte 6 with the
// disc's sector count's top two bits in bits 0 and 1, its low byte; then for each entry the load and execution
// addresses' and the length's low 16 bits, a byte of their top bits and the start sector's, and the start sector's low
// byte). Entries are kept in the order DFS keeps them, the file furthest into the disc first; files start at sector 2.
// For the component's tests (which make the discs they use: none is fetched or kept in the tree) and as a command:
//   node dfsimg.ts <out.ssd> [-title T] [-boot N] [-tracks 40|80] [<dfs name>=<file>[@load[,exec]] ...]
// A .dsd is two sides' images interleaved track by track (dsd()).
// Copyright (c) 2026, the OSSys authors. BSD-3-Clause.
import { readFileSync, writeFileSync } from "node:fs";

export interface DfsFile { name: string; load?: number; exec?: number; data: Uint8Array; locked?: boolean }
export interface DfsDisc { title?: string; boot?: number; tracks?: 40 | 80; cycle?: number; files: DfsFile[] }

const SECTOR = 256, TRACK = 10 * SECTOR;

function split(name: string): [string, string] {
  return name.length > 2 && name[1] === "." ? [name[0]!, name.slice(2)] : ["$", name];
}

/** A one-sided image (.ssd), as long as its geometry, files laid out from sector 2. */
export function ssd(disc: DfsDisc): Uint8Array {
  const tracks = disc.tracks ?? 80, sectors = tracks * 10;
  const img = new Uint8Array(tracks * TRACK);
  if (disc.files.length > 31) throw new Error("a DFS catalogue holds 31 files");
  const title = (disc.title ?? "").padEnd(12, "\0").slice(0, 12);
  for (let i = 0; i < 8; i++) img[i] = title.charCodeAt(i);
  for (let i = 0; i < 4; i++) img[SECTOR + i] = title.charCodeAt(8 + i);
  img[SECTOR + 4] = disc.cycle ?? 0;
  img[SECTOR + 5] = disc.files.length * 8;
  img[SECTOR + 6] = ((disc.boot ?? 0) & 3) << 4 | (sectors >> 8) & 3;
  img[SECTOR + 7] = sectors & 255;
  let next = 2;
  const placed = disc.files.map((f) => {
    const start = next;
    next += Math.ceil(f.data.length / SECTOR);
    if (next > sectors) throw new Error("the files do not fit on the disc");
    img.set(f.data, start * SECTOR);
    return { f, start };
  }).reverse();
  placed.forEach(({ f, start }, i) => {
    const [dir, leaf] = split(f.name);
    if (leaf.length > 7) throw new Error(`${f.name}: a DFS name has seven characters at most`);
    const name = leaf.padEnd(7, " ");
    for (let k = 0; k < 7; k++) img[8 + i * 8 + k] = name.charCodeAt(k);
    img[8 + i * 8 + 7] = dir.charCodeAt(0) | (f.locked ? 0x80 : 0);
    const load = f.load ?? 0x1900, exec = f.exec ?? load, len = f.data.length, e = SECTOR + 8 + i * 8;
    img[e] = load & 255; img[e + 1] = load >> 8 & 255;
    img[e + 2] = exec & 255; img[e + 3] = exec >> 8 & 255;
    img[e + 4] = len & 255; img[e + 5] = len >> 8 & 255;
    img[e + 6] = (exec >> 16 & 3) << 6 | (len >> 16 & 3) << 4 | (load >> 16 & 3) << 2 | (start >> 8 & 3);
    img[e + 7] = start & 255;
  });
  return img;
}

/** Two sides interleaved by track, as a .dsd holds them (side 1 is DFS's drive 2). */
export function dsd(side0: Uint8Array, side1: Uint8Array): Uint8Array {
  const tracks = Math.max(side0.length, side1.length) / TRACK;
  const img = new Uint8Array(tracks * 2 * TRACK);
  for (let t = 0; t < tracks; t++) {
    img.set(side0.subarray(t * TRACK, (t + 1) * TRACK), 2 * t * TRACK);
    img.set(side1.subarray(t * TRACK, (t + 1) * TRACK), (2 * t + 1) * TRACK);
  }
  return img;
}

export interface DfsEntry { name: string; load: number; exec: number; length: number; start: number; locked: boolean }

/** A side's catalogue (from a .ssd's bytes, or one side of a .dsd's taken apart), and a file's contents by name. */
export function catalogue(img: Uint8Array): { title: string; boot: number; sectors: number; cycle: number; files: DfsEntry[] } {
  const at = (i: number) => img[i] ?? 0;
  const text = (from: number, n: number) => String.fromCharCode(...Array.from({ length: n }, (_, i) => at(from + i)));
  const files: DfsEntry[] = [];
  for (let i = 0; i < at(SECTOR + 5) / 8; i++) {
    const e = SECTOR + 8 + i * 8, hi = at(e + 6);
    files.push({
      name: `${String.fromCharCode(at(8 + i * 8 + 7) & 0x7f)}.${text(8 + i * 8, 7).trimEnd()}`,
      load: at(e) | at(e + 1) << 8 | (hi >> 2 & 3) << 16, exec: at(e + 2) | at(e + 3) << 8 | (hi >> 6 & 3) << 16,
      length: at(e + 4) | at(e + 5) << 8 | (hi >> 4 & 3) << 16, start: at(e + 7) | (hi & 3) << 8,
      locked: (at(8 + i * 8 + 7) & 0x80) !== 0,
    });
  }
  return { title: (text(0, 8) + text(SECTOR, 4)).replace(/\0.*$/s, "").trimEnd(), boot: at(SECTOR + 6) >> 4 & 3,
    sectors: at(SECTOR + 7) | (at(SECTOR + 6) & 3) << 8, cycle: at(SECTOR + 4), files };
}

export function readFile(img: Uint8Array, name: string): Uint8Array | undefined {
  const e = catalogue(img).files.find((f) => f.name.toUpperCase() === (name.includes(".") ? name : `$.${name}`).toUpperCase());
  return e && img.slice(e.start * SECTOR, e.start * SECTOR + e.length);
}

/** One side of a .dsd, as a .ssd's bytes. */
export function side(img: Uint8Array, s: 0 | 1): Uint8Array {
  const tracks = img.length / (2 * TRACK), out = new Uint8Array(tracks * TRACK);
  for (let t = 0; t < tracks; t++) out.set(img.subarray((2 * t + s) * TRACK, (2 * t + s + 1) * TRACK), t * TRACK);
  return out;
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const [out, ...rest] = process.argv.slice(2);
  if (!out) { console.error("usage: node dfsimg.ts <out.ssd> [-title T] [-boot N] [-tracks 40|80] [<name>=<file>[@load[,exec]] ...]"); process.exit(2); }
  const disc: DfsDisc = { files: [] };
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i]!;
    if (a === "-title") disc.title = rest[++i];
    else if (a === "-boot") disc.boot = Number(rest[++i]);
    else if (a === "-tracks") disc.tracks = Number(rest[++i]) === 40 ? 40 : 80;
    else {
      const m = /^([^=]+)=([^@]+)(?:@([0-9a-fA-F]+)(?:,([0-9a-fA-F]+))?)?$/.exec(a);
      if (!m) { console.error(`dfsimg: ${a}?`); process.exit(2); }
      disc.files.push({ name: m[1]!, data: readFileSync(m[2]!), load: m[3] ? parseInt(m[3], 16) : undefined, exec: m[4] ? parseInt(m[4], 16) : undefined });
    }
  }
  writeFileSync(out, ssd(disc));
}
