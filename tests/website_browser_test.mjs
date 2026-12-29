import { chromium } from "playwright";
import assert from "node:assert/strict";
import { pathToFileURL } from "node:url";
import path from "node:path";

const pageUrl = pathToFileURL(path.resolve("website/demo.html")).href;
const browser = await chromium.launch({ headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true });
  await page.goto(pageUrl);
  await page.getByRole("heading", { name: "Controller preview" }).waitFor();

  // Movement pad and action controls must produce visible activity.
  await page.locator('[data-key="W"]').click();
  await page.getByText(/CONTROL · W/).waitFor();
  await page.locator('.center-controls [data-key="SHIFT"]').click();
  await page.getByText(/CONTROL · SHIFT/).waitFor();

  // Keyboard input should be reflected in the activity feed.
  await page.keyboard.press("ArrowUp");
  await page.getByText(/KEYBOARD · W/).waitFor();

  // Dragging the look surface should register camera-look movement.
  const look = page.locator("#look");
  const bounds = await look.boundingBox();
  assert.ok(bounds, "look pad should be visible");
  await page.mouse.move(bounds.x + 35, bounds.y + 45);
  await page.mouse.down();
  await page.mouse.move(bounds.x + 55, bounds.y + 58);
  await page.mouse.up();
  await page.getByText(/LOOK · Moved/).waitFor();

  // Reset is a working action and the page must not resurrect the removed hotbar.
  await page.getByRole("button", { name: "Reset demo" }).click();
  await page.getByText(/SYSTEM · Demo reset/).waitFor();
  assert.equal(await page.locator("[data-slot]").count(), 0, "removed hotbar slots must stay absent");
  assert.equal(await page.locator(".center-controls button").count(), 3, "Pause, Inventory and Crouch controls should remain");
  console.log("PASS browser interaction: movement, center actions, keyboard, look pad, reset, no hotbar");
} finally {
  await browser.close();
}
