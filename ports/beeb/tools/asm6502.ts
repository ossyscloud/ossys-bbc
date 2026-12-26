// A small 6502 assembler, for the component's own test ROM (roms/testrom.s): two passes, labels, constants, the
// documented instructions in every addressing mode, and a few directives. Plain Node, no dependency.
//
//   node asm6502.ts <in.s> <out.bin> [--base=0xC000] [--size=16384]
//
// Source: one statement a line; ";" begins a comment. "name:" defines a label at the current address, "name = expr" a
// constant. Directives: .org expr (where assembly goes on), .byte expr|"text", ... ; .word expr, ... ; .fill count[, value];
// .text "text" (as .byte). Numbers: decimal, $hex or &hex, %binary, 'c'. Expressions: + - * / & | ^ << >>, unary - < >
// (low and high byte), parentheses, and * for the current address. Operands: #imm, zp/abs, zp/abs,X, zp/abs,Y,
// (zp,X), (zp),Y, (abs) for JMP, A or nothing. An operand whose value is known and under 256 in the first pass is a zero
// page one, else absolute (so a forward label is absolute).
import { readFileSync, writeFileSync } from "node:fs";

type Mode = "imp" | "acc" | "imm" | "zp" | "zpx" | "zpy" | "abs" | "abx" | "aby" | "izx" | "izy" | "ind" | "rel";

// The opcodes: for each mnemonic, its opcode in each mode it has.
const OPS: Record<string, Partial<Record<Mode, number>>> = {
  ADC: { imm: 0x69, zp: 0x65, zpx: 0x75, abs: 0x6d, abx: 0x7d, aby: 0x79, izx: 0x61, izy: 0x71 },
  AND: { imm: 0x29, zp: 0x25, zpx: 0x35, abs: 0x2d, abx: 0x3d, aby: 0x39, izx: 0x21, izy: 0x31 },
  ASL: { acc: 0x0a, zp: 0x06, zpx: 0x16, abs: 0x0e, abx: 0x1e },
  BCC: { rel: 0x90 }, BCS: { rel: 0xb0 }, BEQ: { rel: 0xf0 }, BMI: { rel: 0x30 }, BNE: { rel: 0xd0 }, BPL: { rel: 0x10 },
  BVC: { rel: 0x50 }, BVS: { rel: 0x70 },
  BIT: { zp: 0x24, abs: 0x2c },
  BRK: { imp: 0x00 }, CLC: { imp: 0x18 }, CLD: { imp: 0xd8 }, CLI: { imp: 0x58 }, CLV: { imp: 0xb8 },
  CMP: { imm: 0xc9, zp: 0xc5, zpx: 0xd5, abs: 0xcd, abx: 0xdd, aby: 0xd9, izx: 0xc1, izy: 0xd1 },
  CPX: { imm: 0xe0, zp: 0xe4, abs: 0xec }, CPY: { imm: 0xc0, zp: 0xc4, abs: 0xcc },
  DEC: { zp: 0xc6, zpx: 0xd6, abs: 0xce, abx: 0xde }, DEX: { imp: 0xca }, DEY: { imp: 0x88 },
  EOR: { imm: 0x49, zp: 0x45, zpx: 0x55, abs: 0x4d, abx: 0x5d, aby: 0x59, izx: 0x41, izy: 0x51 },
  INC: { zp: 0xe6, zpx: 0xf6, abs: 0xee, abx: 0xfe }, INX: { imp: 0xe8 }, INY: { imp: 0xc8 },
  JMP: { abs: 0x4c, ind: 0x6c }, JSR: { abs: 0x20 },
  LDA: { imm: 0xa9, zp: 0xa5, zpx: 0xb5, abs: 0xad, abx: 0xbd, aby: 0xb9, izx: 0xa1, izy: 0xb1 },
  LDX: { imm: 0xa2, zp: 0xa6, zpy: 0xb6, abs: 0xae, aby: 0xbe },
  LDY: { imm: 0xa0, zp: 0xa4, zpx: 0xb4, abs: 0xac, abx: 0xbc },
  LSR: { acc: 0x4a, zp: 0x46, zpx: 0x56, abs: 0x4e, abx: 0x5e },
  NOP: { imp: 0xea },
  ORA: { imm: 0x09, zp: 0x05, zpx: 0x15, abs: 0x0d, abx: 0x1d, aby: 0x19, izx: 0x01, izy: 0x11 },
  PHA: { imp: 0x48 }, PHP: { imp: 0x08 }, PLA: { imp: 0x68 }, PLP: { imp: 0x28 },
  ROL: { acc: 0x2a, zp: 0x26, zpx: 0x36, abs: 0x2e, abx: 0x3e },
  ROR: { acc: 0x6a, zp: 0x66, zpx: 0x76, abs: 0x6e, abx: 0x7e },
  RTI: { imp: 0x40 }, RTS: { imp: 0x60 },
  SBC: { imm: 0xe9, zp: 0xe5, zpx: 0xf5, abs: 0xed, abx: 0xfd, aby: 0xf9, izx: 0xe1, izy: 0xf1 },
  SEC: { imp: 0x38 }, SED: { imp: 0xf8 }, SEI: { imp: 0x78 },
  STA: { zp: 0x85, zpx: 0x95, abs: 0x8d, abx: 0x9d, aby: 0x99, izx: 0x81, izy: 0x91 },
  STX: { zp: 0x86, zpy: 0x96, abs: 0x8e }, STY: { zp: 0x84, zpx: 0x94, abs: 0x8c },
  TAX: { imp: 0xaa }, TAY: { imp: 0xa8 }, TSX: { imp: 0xba }, TXA: { imp: 0x8a }, TXS: { imp: 0x9a }, TYA: { imp: 0x98 },
};

const SIZE: Record<Mode, number> = { imp: 1, acc: 1, imm: 2, zp: 2, zpx: 2, zpy: 2, abs: 3, abx: 3, aby: 3, izx: 2, izy: 2, ind: 3, rel: 2 };

export class AsmError extends Error {}

/** Evaluates an expression; undefined where it names a label not (yet) defined. */
function evaluate(text: string, symbols: Map<string, number>, pc: number): number | undefined {
  const toks = text.match(/\$[0-9a-fA-F]+|&[0-9a-fA-F]+|%[01]+|\d+|'.'|[A-Za-z_.][A-Za-z0-9_.]*|<<|>>|[-+*/&|^()<>~]/g) ?? [];
  if (toks.join("").replace(/\s/g, "") !== text.replace(/\s/g, "")) throw new AsmError(`cannot read the expression "${text}"`);
  let i = 0;
  let unknown = false;
  const BIN: Record<string, [number, (a: number, b: number) => number]> = {
    "|": [1, (a, b) => a | b], "^": [2, (a, b) => a ^ b], "&": [3, (a, b) => a & b],
    "<<": [4, (a, b) => a << b], ">>": [4, (a, b) => a >>> b],
    "+": [5, (a, b) => a + b], "-": [5, (a, b) => a - b], "*": [6, (a, b) => a * b], "/": [6, (a, b) => Math.trunc(a / b)],
  };
  const primary = (): number => {
    const t = toks[i++];
    if (t === undefined) throw new AsmError(`"${text}" ends too soon`);
    if (t === "(") { const v = binary(0); if (toks[i++] !== ")") throw new AsmError(`")" missing in "${text}"`); return v; }
    if (t === "-") return -primary();
    if (t === "~") return ~primary();
    if (t === "<") return primary() & 0xff;
    if (t === ">") return (primary() >> 8) & 0xff;
    if (t === "*") return pc;
    if (t[0] === "$" || t[0] === "&") return parseInt(t.slice(1), 16);
    if (t[0] === "%") return parseInt(t.slice(1), 2);
    if (t[0] === "'") return t.charCodeAt(1);
    if (/^\d/.test(t)) return parseInt(t, 10);
    const v = symbols.get(t.toLowerCase());
    if (v === undefined) { unknown = true; return 0; }
    return v;
  };
  const binary = (min: number): number => {
    let left = primary();
    for (;;) {
      const op = toks[i];
      const b = op === undefined ? undefined : BIN[op];
      if (!b || b[0] < min) return left;
      i++;
      left = b[1](left, binary(b[0] + 1));
    }
  };
  const v = binary(0);
  if (i !== toks.length) throw new AsmError(`cannot read the expression "${text}"`);
  return unknown ? undefined : v;
}

function splitArgs(s: string): string[] {
  const out: string[] = [];
  let cur = "", quote = false;
  for (const ch of s) {
    if (ch === '"') quote = !quote;
    if (ch === "," && !quote) { out.push(cur.trim()); cur = ""; continue; }
    cur += ch;
  }
  if (cur.trim()) out.push(cur.trim());
  return out;
}

/** Assembles source; gives the bytes written, by address (and fills `symbols` with the labels and constants, in lower case). */
export function assemble(source: string, symbols = new Map<string, number>()): Map<number, number> {
  const zpChoice = new Map<number, boolean>();    // (line -> whether pass 1 chose zero page)
  let out = new Map<number, number>();
  const lines = source.split("\n");
  for (let pass = 1; pass <= 2; pass++) {
    let pc = 0;
    out = new Map();
    const emit = (b: number) => { if (pass === 2) out.set(pc, b & 0xff); pc++; };
    for (let n = 0; n < lines.length; n++) {
      const where = `line ${n + 1}`;
      try {
        let line = lines[n]!;
        let q = false, cut = line.length;
        for (let k = 0; k < line.length; k++) { if (line[k] === '"' || line[k] === "'") q = line[k] === '"' ? !q : q; if (line[k] === ";" && !q && line[k - 1] !== "'") { cut = k; break; } }
        line = line.slice(0, cut).trim();
        if (!line) continue;
        const label = /^([A-Za-z_.][A-Za-z0-9_.]*):\s*(.*)$/.exec(line);
        if (label) {
          const name = label[1]!.toLowerCase();
          if (pass === 1 && symbols.has(name)) throw new AsmError(`${label[1]} is defined twice`);
          symbols.set(name, pc);
          line = label[2]!;
          if (!line) continue;
        }
        const constant = /^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+)$/.exec(line);
        if (constant) {
          const v = evaluate(constant[2]!, symbols, pc);
          if (v === undefined && pass === 2) throw new AsmError(`${constant[2]} is not known`);
          if (v !== undefined) symbols.set(constant[1]!.toLowerCase(), v);
          continue;
        }
        const [word, ...rest] = line.split(/\s+/);
        const operand = rest.join(" ").trim();
        const value = (e: string): number => {
          const v = evaluate(e, symbols, pc);
          if (v === undefined) { if (pass === 2) throw new AsmError(`${e} is not known`); return 0; }
          return v;
        };
        const dir = word!.toLowerCase();
        if (dir === ".org") { pc = value(operand); continue; }
        if (dir === ".byte" || dir === ".text") {
          for (const a of splitArgs(operand)) {
            if (a.startsWith('"')) { for (const ch of a.slice(1, -1)) emit(ch.charCodeAt(0)); }
            else emit(value(a));
          }
          continue;
        }
        if (dir === ".word") { for (const a of splitArgs(operand)) { const v = value(a); emit(v); emit(v >> 8); } continue; }
        if (dir === ".fill") { const [c, v] = splitArgs(operand); const count = value(c!), fill = v ? value(v) : 0; for (let k = 0; k < count; k++) emit(fill); continue; }
        const mn = word!.toUpperCase();
        const op = OPS[mn];
        if (!op) throw new AsmError(`no instruction ${word}`);
        let mode: Mode, expr = "";
        let m: RegExpExecArray | null;
        if (!operand) mode = op.imp !== undefined ? "imp" : "acc";
        else if (/^a$/i.test(operand) && op.acc !== undefined) mode = "acc";
        else if (operand.startsWith("#")) { mode = "imm"; expr = operand.slice(1); }
        else if ((m = /^\((.+),\s*x\)$/i.exec(operand))) { mode = "izx"; expr = m[1]!; }
        else if ((m = /^\((.+)\),\s*y$/i.exec(operand))) { mode = "izy"; expr = m[1]!; }
        else if (op.rel !== undefined) { mode = "rel"; expr = operand; }
        else if ((m = /^\((.+)\)$/.exec(operand)) && op.ind !== undefined) { mode = "ind"; expr = m[1]!; }
        else {
          const ix = /^(.+),\s*([xy])$/i.exec(operand);
          expr = ix ? ix[1]! : operand;
          const idx = ix ? ix[2]!.toLowerCase() : "";
          let zp: boolean;
          if (pass === 1) { const v = evaluate(expr, symbols, pc); zp = v !== undefined && v >= 0 && v < 256; zpChoice.set(n, zp); }
          else zp = zpChoice.get(n) ?? false;
          const z = (idx === "x" ? "zpx" : idx === "y" ? "zpy" : "zp") as Mode, a = (idx === "x" ? "abx" : idx === "y" ? "aby" : "abs") as Mode;
          mode = zp && op[z] !== undefined ? z : a;
        }
        const code = op[mode];
        if (code === undefined) throw new AsmError(`${mn} has no ${mode} form`);
        const at = pc;
        emit(code);
        if (mode === "rel") {
          const target = value(expr), off = target - (at + 2);
          if (pass === 2 && (off < -128 || off > 127)) throw new AsmError(`the branch to ${expr} is too far`);
          emit(off);
        } else if (SIZE[mode] === 2) {
          const v = value(expr);
          if (pass === 2 && mode !== "imm" && (v < 0 || v > 255)) throw new AsmError(`${expr} is not on page zero`);
          if (pass === 2 && mode === "imm" && (v < -128 || v > 255)) throw new AsmError(`${expr} is not a byte`);
          emit(v);
        } else if (SIZE[mode] === 3) { const v = value(expr); emit(v); emit(v >> 8); }
      } catch (e) {
        if (e instanceof AsmError) throw new AsmError(`${where}: ${e.message}`);
        throw e;
      }
    }
  }
  return out;
}

/** The bytes from base for size, unwritten ones &FF. */
export function image(bytes: Map<number, number>, base: number, size: number): Uint8Array {
  const img = new Uint8Array(size).fill(0xff);
  for (const [a, b] of bytes) {
    if (a < base || a >= base + size) throw new AsmError(`&${a.toString(16)} is outside &${base.toString(16)} to &${(base + size - 1).toString(16)}`);
    img[a - base] = b;
  }
  return img;
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const [input, output] = process.argv.slice(2).filter((a) => !a.startsWith("--"));
  const opt = (name: string, d: number) => { const a = process.argv.find((x) => x.startsWith(`--${name}=`)); return a ? Number(a.slice(name.length + 3)) : d; };
  if (!input || !output) { console.error("usage: node asm6502.ts <in.s> <out.bin> [--base=0xC000] [--size=16384]"); process.exit(2); }
  try {
    writeFileSync(output, image(assemble(readFileSync(input, "utf8")), opt("base", 0xc000), opt("size", 0x4000)));
  } catch (e) {
    if (e instanceof AsmError) { console.error(`${input}: ${e.message}`); process.exit(1); }
    throw e;
  }
}
