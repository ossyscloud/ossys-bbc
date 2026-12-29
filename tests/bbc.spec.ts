import { createHash } from "node:crypto";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { expect, test, type Locator, type Page } from "@playwright/test";
import { boot, item, openTerminal, pickFrom, sh, viewer } from "@ossys/test-kit/e2e";
import { assemble } from "../ports/beeb/tools/asm6502.ts";
import { ssd } from "../ports/beeb/tools/dfsimg.ts";

// The BBC Micro personality (ports/beeb) on the desktop. Without ROMs: !BBCMicro shows its window, a 640 x 512 picture
// scaled to it, with the teletext page saying which ROMs are wanted and where (its title row double height, yellow on
// blue). With the user's own ROMs (BBC_TEST_ROMS, a directory outside the tree; uploaded at test time into
// /home/!Boot/Resources/emulators/BBC/ROMs through the Filer): the machine reaches BASIC's prompt, answers typing,
// keeps a real machine's time, and a disc image double-clicked boots and is written back. Skipped in an image built
// without the component.

/** Whether a mode 7 character cell (column, row, as the MOS puts the page: from the top, 16 x 20 pixels) has ink. */
const lit = (canvas: Locator, col: number, row: number) => canvas.evaluate((c, at) => {
  const d = (c as HTMLCanvasElement).getContext("2d")!.getImageData(at.col * 16, at.row * 20, 16, 20).data;
  for (let i = 0; i < d.length; i += 4) if (d[i]! + d[i + 1]! + d[i + 2]! > 384) return true;
  return false;
}, { col, row });

async function onDesktop(page: Page): Promise<Locator> {
  await boot(page);
  const term = await openTerminal(page);
  const probe = await sh(page, term, "test -x /usr/systems/bbc/bin/beeb && echo beeb-yes || echo beeb-no");
  test.skip(!/beeb-yes\s*$/.test(probe), "the BBC Micro personality is not in this image");
  return term;
}

test("!BBCMicro without ROMs shows the page that says which are wanted and where", async ({ page }) => {
  test.setTimeout(120_000);
  const term = await onDesktop(page);
  await sh(page, term, "filer open /apps/Utilities");
  await item(viewer(page, "/apps/Utilities"), "!BBCMicro").dblclick({ timeout: 20_000 });
  const screen = page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: "ROMs needed" }) });
  await expect(screen).toBeVisible({ timeout: 60_000 });
  const canvas = screen.locator("canvas");
  await expect.poll(() => canvas.evaluate((c) => `${(c as HTMLCanvasElement).width}x${(c as HTMLCanvasElement).height}`)).toBe("640x512");
  const pixel = (x: number, y: number) => canvas.evaluate((c, at) => [...(c as HTMLCanvasElement).getContext("2d")!.getImageData(at.x, at.y, 1, 1).data.slice(0, 3)].join(","), { x, y });
  // The title row's background is blue from its second character; below the page, black.
  await expect.poll(() => pixel(40, 12), { timeout: 30_000 }).toBe("0,0,255");
  expect(await pixel(320, 500)).toBe("0,0,0");
  await screen.locator(".titlebar .close").click();
  await expect(screen).toHaveCount(0, { timeout: 20_000 });
  // The !Run made the ROMs folder for the user to put them in (beeb itself, where the user confines it, may only read it: ADR 0138).
  await term.locator(".title").click();
  expect(await sh(page, term, "test -d '/home/!Boot/Resources/emulators/BBC/ROMs' && echo folder-yes")).toMatch(/folder-yes\s*$/);
});

// The translator (src/jit.c), where it runs for users: the measuring ROM (roms/bench.s, made in /home by typing its
// code, the filler and its vectors) run with it and with the interpreter alone, which must print the same and end in
// the same state: the processor-bound work, the code that changes itself, and the picture tried over 150 frames.
test("the translator ends exactly where the interpreter does: work of our own, code that changes itself, the picture", async ({ page }) => {
  test.setTimeout(300_000);
  const term = await onDesktop(page);
  const source = readFileSync(new URL("../ports/beeb/roms/bench.s", import.meta.url), "utf8");
  for (const work of [0, 2, 3]) {
    const bytes = assemble(`WORK = ${work}\n${source}`);
    let end = 0xc000;
    for (const a of bytes.keys()) if (a < 0xfffa && a >= end) end = a + 1;
    const b64 = (from: number, to: number) => Buffer.from(Array.from({ length: to - from }, (_, i) => bytes.get(from + i) ?? 0xff)).toString("base64");
    const rom = `/home/bench${work}.rom`;
    await sh(page, term, `{ echo ${b64(0xc000, end)} | base64 -d; head -c ${0xfffa - end} /dev/zero | tr '\\000' '\\377'; echo ${b64(0xfffa, 0x10000)} | base64 -d; } > ${rom}`, 60_000);
    // (What it printed as one sum, then the state it ended in.)
    const ran = async (how: string) => (await sh(page, term, `/usr/systems/bbc/bin/beeb -nowindow -test -dump ${how} -mos ${rom} > /tmp/o; md5sum < /tmp/o; grep -c . /tmp/o; tail -n 1 /tmp/o`, 120_000)).replace(/\s+/g, " ");
    const translated = await ran(""), interpreted = await ran("-opt translate=off");
    expect(translated).toMatch(/ state pc [0-9a-f]{4} a .* cycles \d+ instructions \d+ ram [0-9a-f]{16}/);
    expect(translated, `work ${work}`).toBe(interpreted);
    expect(await sh(page, term, `/usr/systems/bbc/bin/beeb -nowindow -test -bench -mos ${rom} | grep -c '^translator [1-9][0-9]* blocks'`, 120_000)).toMatch(/^1\s*$/);
  }
});

// The owner's ROMs: OS 1.20, BASIC II and an Acorn DFS, by their contents.
const WANTED = new Set(["0d9bcaf6a393c9ce2359ed700ddb53c232c2c45d", "4a7393f3a45ea309f744441c16723e2ef447a281",
  "5c1fc9363b23d5e798477ee0017045c3417c71a1", "7e3c536baeae84d6498a14e8405319e01ee78232", "a5548f339e31382898ff4fa74e2a806f18bac5b9"]);
const romDir = process.env.BBC_TEST_ROMS;
const roms = romDir ? readdirSync(romDir).map((name) => ({ name, buffer: readFileSync(join(romDir, name)) }))
  .filter((f) => WANTED.has(createHash("sha1").update(f.buffer).digest("hex"))) : [];

/** The ROMs, uploaded by the Filer into the folder they are looked for in. */
async function uploadRoms(page: Page, term: Locator): Promise<void> {
  const folder = "/home/!Boot/Resources/emulators/BBC/ROMs";
  await sh(page, term, `mkdir -p '${folder}' && filer open '${folder}'`);
  const roms_ = viewer(page, folder);
  await expect(roms_).toHaveCount(1, { timeout: 20_000 });
  const chooser = page.waitForEvent("filechooser");
  await roms_.locator(".content").click({ button: "right" });
  await page.locator('.menu > .entry[data-text="Upload"]').hover();
  await page.locator('.menu .entry[data-text="Files..."]').click();
  await (await chooser).setFiles(roms.map((f) => ({ name: f.name, mimeType: "application/octet-stream", buffer: f.buffer })));
  // (Counted in the folder: the names have brackets, which the viewer's item lookup takes as a pattern.)
  await term.locator(".title").click();
  await expect.poll(async () => (await sh(page, term, `ls '${folder}' | wc -l`)).trim(), { timeout: 30_000 }).toBe(String(roms.length));
}

test("with the user's ROMs: BASIC's prompt, typing, a real machine's pace, and a disc that boots and is written back", async ({ page, browserName }) => {
  test.skip(roms.length < 3, "BBC_TEST_ROMS does not hold OS 1.20, BASIC II and an Acorn DFS");
  test.setTimeout(300_000);
  const term = await onDesktop(page);
  await uploadRoms(page, term);

  await sh(page, term, "filer open /apps/Utilities");
  await item(viewer(page, "/apps/Utilities"), "!BBCMicro").dblclick({ timeout: 20_000 });
  const screen = page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: "Model B" }) });
  await expect(screen).toBeVisible({ timeout: 60_000 });
  const canvas = screen.locator("canvas");
  // "BBC Computer 32K" on row 1, the DFS on 3, "BASIC" on 5, ">" on 7.
  await expect.poll(() => lit(canvas, 0, 7), { timeout: 60_000 }).toBe(true);
  expect([await lit(canvas, 0, 1), await lit(canvas, 0, 5), await lit(canvas, 0, 6)]).toEqual([true, true, false]);
  await canvas.click();
  await page.keyboard.type("PRINT 2+2");
  await page.keyboard.press("Enter");
  // "4" at the end of a field of ten on row 8, nothing before it.
  await expect.poll(() => lit(canvas, 9, 8), { timeout: 30_000 }).toBe(true);
  expect(await lit(canvas, 8, 8)).toBe(false);
  // The pace: a line that prints when TIME has counted 5 seconds; the page's clock should agree (within what a busy
  // machine allows: the emulation keeps up, or catches up after a slip of 200 ms at most).
  await page.keyboard.type("T%=TIME:REPEAT UNTIL TIME-T%>=500:PRINT \"X\"");
  await expect.poll(() => lit(canvas, 3, 10), { timeout: 30_000 }).toBe(true);   // (the line's end, wrapped)
  const typedAt = Date.now();
  await page.keyboard.press("Enter");
  await expect.poll(() => lit(canvas, 0, 11), { timeout: 30_000, intervals: [50] }).toBe(true);
  const took = Date.now() - typedAt;
  console.log(`${browserName}: 5 s of the machine's TIME took ${took} ms of the page's`);
  expect(took).toBeGreaterThan(4_500);
  expect(took).toBeLessThan(8_000);
  await screen.locator(".titlebar .close").click();
  await expect(screen).toHaveCount(0, { timeout: 20_000 });

  // A disc of our own (its first four sectors: the catalogue, a !BOOT that prints, run by *EXEC), double-clicked.
  const t = (s: string) => new TextEncoder().encode(s);
  const disc = ssd({ title: "WEB", boot: 3, files: [{ name: "!BOOT", data: t('PRINT "BOOTED"\r') }] }).subarray(0, 4 * 256);
  await term.locator(".title").click();
  await sh(page, term, `echo ${Buffer.from(disc).toString("base64")} | base64 -d > /home/web.ssd && filer open /home`);
  await item(viewer(page, "/home"), "web.ssd").dblclick({ timeout: 20_000 });
  const booted = page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: "Model B" }) });
  await expect(booted).toBeVisible({ timeout: 60_000 });
  const c2 = booted.locator("canvas");
  // '>PRINT "BOOTED"' on row 7, "BOOTED" on row 8, the prompt on 9.
  await expect.poll(() => lit(c2, 0, 9), { timeout: 60_000 }).toBe(true);
  expect(await lit(c2, 0, 8)).toBe(true);
  await c2.click();
  await page.keyboard.type('SAVE "MINE"');
  await page.keyboard.press("Enter");
  await expect.poll(() => lit(c2, 0, 10), { timeout: 30_000 }).toBe(true);
  await booted.locator(".titlebar .close").click();
  await expect(booted).toHaveCount(0, { timeout: 20_000 });
  // Written back when the machine ended: the catalogue names MINE.
  await term.locator(".title").click();
  expect(await sh(page, term, "head -c 16 /home/web.ssd | tr -c 'A-Z!' .; echo")).toMatch(/MINE/);
});

test("Configure ▸ BBC Micro: its settings reach the machine; the desktop's menu over it; a disc dropped on it, and one inserted through the file chooser", async ({ page }) => {
  test.setTimeout(300_000);
  const term = await onDesktop(page);
  // The section, from the component (the manifest's desktop.configure), opened by itself.
  await sh(page, term, "/apps/!Configure/!Run 'BBC Micro' &");
  const form = page.locator('.window[data-kind="form"]').filter({ has: page.locator(".title", { hasText: "BBC Micro configuration" }) });
  await expect(form).toBeVisible({ timeout: 60_000 });
  await expect(form.locator('select[data-name="personalities.bbc.dfs"]')).toHaveValue("The newest Acorn DFS found");
  await expect(form.locator('select[data-name="personalities.bbc.mode"]')).toHaveValue("7");
  await expect(form.locator('select[data-name="personalities.bbc.keys"]')).toHaveValue("By character");
  test.skip(roms.length < 3, "BBC_TEST_ROMS does not hold OS 1.20, BASIC II and an Acorn DFS");
  // Mode 3 at the start, by the keyboard links the machine reads from the setting.
  await pickFrom(form.locator('select[data-name="personalities.bbc.mode"]'), "3");
  await form.locator('button[data-name="set"]').click();
  await expect(form).toHaveCount(0, { timeout: 20_000 });
  await term.locator(".title").click();
  await uploadRoms(page, term);
  const t = (x: string) => new TextEncoder().encode(x);
  const disc = ssd({ title: "DROP", boot: 3, files: [{ name: "!BOOT", data: t('PRINT "DROPPED"\r') }] }).subarray(0, 4 * 256);
  await sh(page, term, `echo ${Buffer.from(disc).toString("base64")} | base64 -d > /home/drop.ssd && filer open /apps/Utilities`);
  await item(viewer(page, "/apps/Utilities"), "!BBCMicro").dblclick({ timeout: 20_000 });
  const screen = page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: "Model B" }) });
  await expect(screen).toBeVisible({ timeout: 60_000 });
  const canvas = screen.locator("canvas");
  // Mode 3's "BBC Computer 32K" is 128 pixels wide (mode 7's 256): ink at its start on the second row, none past it.
  const inkIn = (x0: number, x1: number, y0: number, y1: number) => canvas.evaluate((c, r) => {
    const d = (c as HTMLCanvasElement).getContext("2d")!.getImageData(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0).data;
    for (let i = 0; i < d.length; i += 4) if (d[i]! + d[i + 1]! + d[i + 2]! > 384) return true;
    return false;
  }, { x0, x1, y0, y1 });
  await expect.poll(() => inkIn(0, 40, 20, 40), { timeout: 60_000 }).toBe(true);
  expect(await inkIn(180, 250, 20, 40)).toBe(false);
  // The menu: the desktop's, on the menu button over the window.
  await canvas.click({ button: "right" });
  const menu = page.locator(".menu").last();
  await expect(menu.locator(":scope > .entry")).toHaveText(["Break", "Shift-Break (boot)", "Ctrl-Break (hard reset)", "Pause", "Discs", "Speed", "Keys", "ROMs", "State", "Mute", "Screenshot", "Quit"].map((e) => new RegExp(`^${e.replace(/[()]/g, "\\$&")}`)));
  await menu.locator(':scope > .entry[data-text="Pause"]').click();
  await expect(screen.locator(".title")).toHaveText(/Model B \(paused\)/, { timeout: 20_000 });
  await canvas.click({ button: "right" });
  await page.locator('.menu > .entry[data-text="Pause"]').last().click();
  await expect(screen.locator(".title")).toHaveText(/^Model B( \(BBC Micro\))?$/, { timeout: 20_000 });
  // A disc dragged from a viewer onto the machine goes in drive 0.
  await term.locator(".title").click();
  await sh(page, term, "filer open /home");
  // (Onto a part of the canvas the viewer does not cover.)
  const at = await canvas.evaluate((c) => {
    const r = c.getBoundingClientRect();
    for (let y = 0.9; y > 0.05; y -= 0.1) for (let x = 0.1; x < 0.95; x += 0.1) {
      const px = r.left + r.width * x, py = r.top + r.height * y;
      if (document.elementFromPoint(px, py) === c) return { x: px - r.left, y: py - r.top };
    }
    return null;
  });
  expect(at).not.toBeNull();
  await item(viewer(page, "/home"), "drop.ssd").dragTo(canvas, { targetPosition: at!, force: true });
  await expect(screen.locator(".title")).toHaveText(/drop\.ssd in drive 0/, { timeout: 20_000 });
  // Discs ▸ Drive 1 ▸ Insert...: the system's file chooser (ADR 0139), naming the machine, showing disc images.
  await canvas.click({ button: "right", position: at!, force: true });
  await page.locator('.menu > .entry[data-text="Discs"]').last().hover();
  await page.locator('.menu .entry[data-text="Drive 1"]').last().hover();
  await page.locator('.menu .entry[data-text="Insert..."]').last().click();
  const chooser = page.locator('.window[data-kind="icons"]').filter({ has: page.locator(".title", { hasText: /\(BBC Micro\) asks for a file$/ }) });
  await expect(chooser).toBeVisible({ timeout: 20_000 });
  await item(chooser, "drop.ssd").dblclick();
  await expect(chooser).toHaveCount(0);
  await expect(screen.locator(".title")).toHaveText(/drop\.ssd in drive 1/, { timeout: 20_000 });
  await canvas.click({ button: "right", position: at!, force: true });
  await page.locator('.menu > .entry[data-text="Quit"]').last().click();
  await expect(screen).toHaveCount(0, { timeout: 20_000 });
});
