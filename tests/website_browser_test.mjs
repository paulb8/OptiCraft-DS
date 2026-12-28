import { chromium } from "playwright";
import assert from "node:assert/strict";
import { pathToFileURL } from "node:url";
import path from "node:path";

const pageUrl = pathToFileURL(path.resolve("website/demo.html")).href;
const browser = await chromium.launch({ headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true });
  await page.goto(pageUrl);
  await assert.doesNotReject(() => page.getByRole("heading", { name: "Controller preview" }).waitFor());
  await page.locator('[data-key="W"]').click();
  await assert.doesNotReject(() => page.getByText(/CONTROL · W/).waitFor());
  await page.locator('[data-slot="4"]').click();
  assert.equal(await page.locator('[data-slot="4"]').evaluate(el => el.classList.contains("selected")), true);
  assert.equal(await page.locator('[data-slot="1"]').evaluate(el => el.classList.contains("selected")), false);
  await page.keyboard.press("ArrowUp");
  await assert.doesNotReject(() => page.getByText(/KEYBOARD · W/).waitFor());
  const look = page.locator("#look");
  const bounds = await look.boundingBox();
  assert.ok(bounds, "look pad should be visible");
  await page.mouse.move(bounds.x + 35, bounds.y + 45);
  await page.mouse.down();
  await page.mouse.move(bounds.x + 55, bounds.y + 58);
  await page.mouse.up();
  await assert.doesNotReject(() => page.getByText(/LOOK · Moved/).waitFor());
  await page.getByRole("button", { name: "Reset demo" }).click();
  assert.equal(await page.locator('[data-slot="1"]').evaluate(el => el.classList.contains("selected")), true);
  console.log("PASS browser interaction: movement, hotbar, keyboard, look pad, reset");
} finally {
  await browser.close();
}
