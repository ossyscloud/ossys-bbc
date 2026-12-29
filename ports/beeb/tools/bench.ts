// Times beeb on the measuring ROM (roms/bench.s) in OSSys on Node: each program named, on each workload, in turn and
// again, so that old and new are measured alternately on a machine that is doing other things.
// Usage: node bench.ts [--programs=<label>=<file>[:<beeb's own arguments, + between>],...] [--work=0,1,2] [--reps=3]
// With no --programs: the built beeb (.cache/ports/systems/bbc/bin/beeb) with the translator on and off. Prints one line a run, as
// beeb -bench does, and at the end each program's best figure for each workload, in millions of cycles a second.
// Plain Node, with the base's test kit (the whole stack) as the component's tests have it.
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import { bootStack, root, shutDown } from "@ossys/test-kit";
import { assemble, image } from "./asm6502.ts";

const arg = (name: string, fallback: string) => process.argv.find((a) => a.startsWith(`--${name}=`))?.slice(name.length + 3) ?? fallback;
const built = new URL(".cache/ports/systems/bbc/bin/beeb", root).pathname;
const programs = arg("programs", `translated=${built},interpreted=${built}:-opt+translate=0`).split(",").map((p) => {
  const at = p.indexOf("="), [file, args] = p.slice(at + 1).split(":");
  return { label: p.slice(0, at), file: file!, args: (args ?? "").split("+").filter(Boolean).join(" ") };
});
const works = arg("work", "0,1").split(",").map(Number), reps = Number(arg("reps", "3"));

const dir = mkdtempSync(join(tmpdir(), "beeb-bench-"));
const files: Record<string, URL> = { "usr/lib/personalities/bbc.json": new URL("../personality.json", import.meta.url) };
const source = readFileSync(new URL("../roms/bench.s", import.meta.url), "utf8");
for (const w of works) {
  writeFileSync(join(dir, `bench${w}.rom`), image(assemble(`WORK = ${w}\n${source}`), 0xc000, 0x4000));
  files[`home/bench${w}.rom`] = pathToFileURL(join(dir, `bench${w}.rom`));
}
programs.forEach((p, i) => { files[`usr/bin/beeb${i}`] = pathToFileURL(p.file); });
const s = await bootStack(files);
const best = new Map<string, number>();
try {
  for (let r = 0; r < reps; r++) for (const w of works) for (const [i, p] of programs.entries()) {
    const said = await s.run(`/usr/bin/beeb${i} -nowindow -test -bench ${p.args} -mos /home/bench${w}.rom`, 600_000);
    const m = /bench (\d+) cycles \d+ instructions ([\d.]+) ms ([\d.]+) MHz/.exec(said);
    console.log(`${p.label} work ${w}: ${m ? m[0] : said.trim()}`);
    if (m) best.set(`${p.label} ${w}`, Math.max(best.get(`${p.label} ${w}`) ?? 0, Number(m[3])));
    for (const line of said.split("\n")) if (line.startsWith("translator")) console.log(`  ${line}`);
  }
} finally {
  await shutDown(s);
  rmSync(dir, { recursive: true, force: true });
}
for (const [k, v] of best) console.log(`best ${k}: ${v.toFixed(1)} MHz, ${(200 / v).toFixed(2)}% of a processor at 2 MHz`);
process.exit(0);
