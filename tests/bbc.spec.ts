import { expect, test } from "@playwright/test";
import { boot, item, openTerminal, sh, viewer } from "@ossys/test-kit/e2e";

// The BBC Micro personality (ports/beeb) on the desktop: !BBCMicro, opened from its viewer with no ROMs in /home,
// shows its window, a 640 x 512 picture scaled to it, with the teletext page saying which ROMs are wanted and where
// (its title row double height, yellow on blue). Skipped in an image built without the component.

test("!BBCMicro without ROMs shows the page that says which are wanted and where", async ({ page }) => {
  test.setTimeout(120_000);
  await boot(page);
  const term = await openTerminal(page);
  const probe = await sh(page, term, "test -x /usr/bin/beeb && echo beeb-yes || echo beeb-no");
  test.skip(!/beeb-yes\s*$/.test(probe), "the BBC Micro personality is not in this image");
  await sh(page, term, "filer open /apps/Utilities");
  const utilities = viewer(page, "/apps/Utilities");
  await item(utilities, "!BBCMicro").dblclick({ timeout: 20_000 });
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
  // The !Run made the ROMs folder for the user to put them in (beeb itself, confined, may only read it).
  await term.locator(".title").click();
  expect(await sh(page, term, "test -d '/home/!Boot/Resources/emulators/BBC/ROMs' && echo folder-yes")).toMatch(/folder-yes\s*$/);
});
