// Fetches the 6502 test suites the component's tests run, into .cache/bbc/cputests (never into the tree):
//   - SingleStepTests/65x02 (MIT, Thomas Harte et al.): the NMOS 6502's set, one file of 10,000 cases for each opcode.
//     Each file is fetched, a sample of its cases kept (100 by default, spread through the file) and the file let go,
//     so that about 2 MB stays on disc rather than some 840. Written as sst-6502.txt, one case a line, in the plain
//     form beeb --cputest reads (below).
//   - Klaus Dormann's 6502 functional test (GPL-3.0; run, never copied into the tree): the assembled binary as its
//     repository has it, 6502_functional_test.bin, which loads at 0 and starts at &400.
// Usage: node cputests.ts [--cache=<dir>] [--per=<n>]. Plain Node, no dependency. Each file is fetched again only when
// absent. The line form: "I pc s a x y p n (addr value)*n F pc s a x y p n (addr value)*n C n (addr value r|w)*n",
// numbers in decimal.
import { existsSync, mkdirSync, renameSync, writeFileSync } from "node:fs";
import { join } from "node:path";

const SST = "https://raw.githubusercontent.com/SingleStepTests/65x02/main/6502/v1/";
const DORMANN = "https://raw.githubusercontent.com/Klaus2m5/6502_65C02_functional_tests/master/bin_files/6502_functional_test.bin";

interface State { pc: number; s: number; a: number; x: number; y: number; p: number; ram: [number, number][] }
interface Case { name: string; initial: State; final: State; cycles: [number, number, string][] }

const arg = (name: string, fallback: string) => process.argv.find((a) => a.startsWith(`--${name}=`))?.slice(name.length + 3) ?? fallback;
const cache = arg("cache", join(import.meta.dirname, "../../../../../.cache/bbc/cputests"));
const per = Number(arg("per", "100"));
mkdirSync(cache, { recursive: true });

const state = (s: State) => [s.pc, s.s, s.a, s.x, s.y, s.p, s.ram.length, ...s.ram.flat()].join(" ");

async function get(url: string): Promise<Response> {
  for (let attempt = 1; ; attempt++) {
    const r = await fetch(url).catch((e: unknown) => { if (attempt >= 3) throw e; return null; });
    if (r?.ok) return r;
    if (attempt >= 3) throw new Error(`${url}: ${r ? r.status : "no answer"}`);
    await new Promise((done) => setTimeout(done, 1000 * attempt));
  }
}

const sstFile = join(cache, `sst-6502-${per}.txt`);
if (!existsSync(sstFile)) {
  const lines: string[] = [];
  for (let op = 0; op < 256; op++) {
    const hex = op.toString(16).padStart(2, "0");
    const cases = (await (await get(`${SST}${hex}.json`)).json()) as Case[];
    const step = Math.max(1, Math.floor(cases.length / per));
    for (let i = 0; i < cases.length && i / step < per; i += step) {
      const t = cases[i]!;
      lines.push(`I ${state(t.initial)} F ${state(t.final)} C ${t.cycles.length} ${t.cycles.map(([a, v, k]) => `${a} ${v} ${k === "read" ? "r" : "w"}`).join(" ")}`);
    }
    process.stdout.write(`\rSingleStepTests 6502: ${op + 1}/256`);
  }
  process.stdout.write("\n");
  writeFileSync(`${sstFile}.part`, `${lines.join("\n")}\n`);
  renameSync(`${sstFile}.part`, sstFile);
}
const dormann = join(cache, "6502_functional_test.bin");
if (!existsSync(dormann)) {
  const bytes = new Uint8Array(await (await get(DORMANN)).arrayBuffer());
  if (bytes.length !== 65536) throw new Error(`the functional test is ${bytes.length} bytes, not 65536`);
  writeFileSync(`${dormann}.part`, bytes);
  renameSync(`${dormann}.part`, dormann);
}
console.log(`cputests: ${sstFile}, ${dormann}`);
