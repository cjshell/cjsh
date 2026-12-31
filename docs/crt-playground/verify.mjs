// Self-check for the standalone 3D CRT playground page.
// Runs serve.mjs, verifies live cjsh inside the 3D CRT, checks view switches,
// and writes screenshots when --shots <dir> is provided.

import { spawn } from "node:child_process"
import fs from "node:fs"
import path from "node:path"
import { createRequire } from "node:module"
import { fileURLToPath } from "node:url"

const root = path.dirname(fileURLToPath(import.meta.url))
const require = createRequire(path.resolve(root, "../../tests/docs/package.json"))
const { chromium } = require("playwright")

const shotsIndex = process.argv.indexOf("--shots")
const shotsDir = shotsIndex >= 0 ? process.argv[shotsIndex + 1] : null
if (shotsDir) fs.mkdirSync(shotsDir, { recursive: true })

const port = 4179
const server = spawn(process.execPath, [path.join(root, "serve.mjs")], {
  env: { ...process.env, PORT: String(port) },
  stdio: ["ignore", "pipe", "pipe"],
})

await new Promise((resolve, reject) => {
  const timer = setTimeout(() => reject(new Error("Timed out waiting for serve.mjs")), 5000)
  server.stdout.on("data", chunk => {
    if (String(chunk).includes("CRT playground ready")) {
      clearTimeout(timer)
      resolve()
    }
  })
  server.stderr.on("data", chunk => process.stderr.write(chunk))
  server.once("exit", code => reject(new Error(`serve.mjs exited early with code ${code}`)))
})

const errors = []
let browser
try {
  browser = await chromium.launch({
    args: ["--use-gl=angle", "--use-angle=swiftshader", "--enable-webgl", "--ignore-gpu-blocklist"],
  })
  const context = await browser.newContext({
    viewport: { width: 1440, height: 900 },
    reducedMotion: "no-preference",
  })
  const page = await context.newPage()
  page.on("pageerror", err => errors.push(`pageerror: ${err.message}`))
  page.on("console", msg => {
    if (msg.type() === "error") errors.push(`console.error: ${msg.text()}`)
  })

  const tNav = Date.now()
  await page.goto(`http://127.0.0.1:${port}/?idle=10`, { waitUntil: "commit", timeout: 45_000 })
  await page.waitForSelector(".crt-screen-shell .screen", { timeout: 30_000 })

  const shot = async name => {
    if (!shotsDir) return
    await page.screenshot({ path: path.join(shotsDir, name), animations: "allow" })
  }

  // Capture mid-swing establishing frame while both bars are open during initial load.
  await page.waitForTimeout(350)
  const topOpenInit = await page.locator(".hud-top").getAttribute("data-open")
  const bottomOpenInit = await page.locator(".hud-bottom").getAttribute("data-open")
  if (topOpenInit !== "true" || bottomOpenInit !== "true") {
    throw new Error(`Expected bars open during intro swing, got top=${topOpenInit}, bottom=${bottomOpenInit}`)
  }
  await shot("00-intro-swing.png")

  // Wait for Linux snapshot restore and cjsh v2.2.2 startup banner.
  await page.waitForFunction(
    () => {
      const txt = document.querySelector(".screen")?.textContent || ""
      return (
        document.querySelector(".status")?.textContent?.includes("cjsh runs in this page") &&
        txt.includes("v2.2.2") &&
        txt.includes("Started in ") &&
        !txt.includes("no version found")
      )
    },
    null,
    { timeout: 30_000 }
  )
  const bootMs = Date.now() - tNav
  const bootBanner = await page.locator(".screen").textContent()
  const startedMatch = bootBanner.match(/Started in [0-9.]+[a-zμ]+/i)
  console.log(`Browser boot ready in ${bootMs}ms (${startedMatch?.[0] || "unknown"})`)
  // Wait for both bars to tuck away into their edge reveal tabs.
  await page.waitForFunction(
    () =>
      document.querySelector(".hud-top")?.dataset.open === "false" &&
      document.querySelector(".hud-bottom")?.dataset.open === "false",
    null,
    { timeout: 8000 }
  )

  // Reset idle timer right before clicking so software-rendered boot time never triggers ?idle=6 early.
  await page.mouse.move(720, 450)
  await page.mouse.move(732, 450)

  // Verify the CSS3D screen stays layout-stable and accepts a standard locator click.
  await page.locator(".crt-screen-shell .screen").click()
  await page.keyboard.type('echo "CRT96-$(uname -s)"')
  await page.keyboard.press("Enter")
  await page.waitForFunction(
    () => document.querySelector(".screen")?.textContent?.includes("CRT96-Linux"),
    null,
    { timeout: 15_000 }
  )
  await page.waitForTimeout(350)

  await shot("01-screen.png")

  if (await page.locator(".refocus").isVisible()) {
    throw new Error("Expected Refocus terminal to stay hidden while focused on the screen.")
  }

  // Verify scrolling while focused scrolls the terminal without zooming the camera,
  // and scrolling while unfocused zooms the camera without scrolling the terminal.
  await page.keyboard.type('i=1; while [ $i -le 60 ]; do echo "SCROLL-$i"; i=$((i + 1)); done')
  await page.keyboard.press("Enter")
  await page.waitForFunction(
    () => document.querySelector(".screen .xterm-rows")?.textContent?.includes("SCROLL-60"),
    null,
    { timeout: 15_000 }
  )
  const screenBox = await page.locator(".crt-screen-shell .screen").boundingBox()
  const screenCenterX = screenBox.x + screenBox.width / 2
  const screenCenterY = screenBox.y + screenBox.height / 2
  const focusedDistanceBefore = await page.evaluate(() => window.__crtCameraState().distance)
  await page.mouse.move(screenCenterX, screenCenterY)
  for (let i = 0; i < 4; i++) await page.mouse.wheel(0, -240)
  await page.waitForFunction(
    () => !document.querySelector(".screen .xterm-rows")?.textContent?.includes("SCROLL-60"),
    null,
    { timeout: 5000 }
  )
  const focusedDistanceAfter = await page.evaluate(() => window.__crtCameraState().distance)
  if (Math.abs(focusedDistanceAfter - focusedDistanceBefore) > 0.01) {
    throw new Error(
      `Expected camera distance to stay fixed while scrolling focused terminal (${focusedDistanceBefore} -> ${focusedDistanceAfter}).`
    )
  }
  await page.mouse.click(120, 420)
  await page.mouse.move(screenCenterX, screenCenterY)
  const rowsBeforeZoom = await page.locator(".screen .xterm-rows").textContent()
  await page.mouse.wheel(0, 480)
  await page.waitForFunction(
    start => window.__crtCameraState().distance > start + 0.1,
    focusedDistanceBefore,
    { timeout: 5000 }
  )
  const rowsAfterZoom = await page.locator(".screen .xterm-rows").textContent()
  if (rowsAfterZoom !== rowsBeforeZoom) {
    throw new Error("Expected unfocused wheel zoom not to scroll the terminal.")
  }
  await page.locator(".refocus").click()
  await page.waitForTimeout(900)
  for (let i = 0; i < 8; i++) await page.mouse.wheel(0, 240)
  await page.waitForFunction(
    () => document.querySelector(".screen .xterm-rows")?.textContent?.includes("SCROLL-60"),
    null,
    { timeout: 5000 }
  )
  await page.keyboard.type('echo "CRT96-$(uname -s)"')
  await page.keyboard.press("Enter")
  await page.waitForFunction(
    () => document.querySelector(".screen .xterm-rows")?.textContent?.includes("CRT96-Linux"),
    null,
    { timeout: 15_000 }
  )

  for (const [view, file] of [
    ["note", "02-note.png"],
    ["rear", "03-rear.png"],
    ["orbit", "04-orbit.png"],
  ]) {
    // Move pointer near top edge to slide the top menu back into view.
    await page.mouse.move(720, 12)
    await page.waitForFunction(() => document.querySelector(".hud-top")?.dataset.open === "true", null, { timeout: 3000 })
    await page.locator(`.camera-bar button[data-view="${view}"]`).click()
    // Move pointer back to center so the bars tuck away while Refocus terminal stays visible.
    await page.mouse.move(720, 450)
    await page.waitForTimeout(1250)
    const barsHidden = await page.evaluate(
      () =>
        document.querySelector(".hud-top")?.dataset.open === "false" &&
        document.querySelector(".hud-bottom")?.dataset.open === "false"
    )
    if (!barsHidden) {
      throw new Error(`Expected bars to auto-hide after moving pointer away in ${view} view.`)
    }
    if (!(await page.locator(".refocus").isVisible())) {
      throw new Error(`Expected Refocus terminal to remain visible in ${view} view even with bars hidden.`)
    }
    await shot(file)
  }

  const getCameraTransform = () =>
    page.locator(".css3d-layer > div > div > div").evaluate(el => el.style.transform)

  // Verify Orbit continuously rotates the camera after transitioning.
  const orbitTransformA = await getCameraTransform()
  await page.waitForFunction(
    prev => {
      const el = document.querySelector(".css3d-layer > div > div > div")
      return Boolean(el && el.style.transform !== prev)
    },
    orbitTransformA,
    { timeout: 3000 }
  )

  // Verify Refocus terminal from Rear specs circles around the monitor instead of flying through it.
  await page.mouse.move(720, 12)
  await page.waitForFunction(() => document.querySelector(".hud-top")?.dataset.open === "true", null, { timeout: 3000 })
  await page.locator('.camera-bar button[data-view="rear"]').click()
  await page.mouse.move(720, 450)
  await page.waitForTimeout(1300)
  await page.locator(".refocus").click()
  await page.waitForTimeout(480)
  await shot("05b-refocus-arc.png")
  await page.waitForTimeout(1300)
  const preIdleTransform = await getCameraTransform()
  if (await page.locator(".refocus").isVisible()) {
    throw new Error("Expected Refocus terminal to hide after refocusing the terminal.")
  }

  // Wait for idle orbit (?idle=10), confirm Refocus terminal appears and camera rotates, then unidle and confirm smooth swing-back.
  await page.waitForFunction(
    () => document.querySelector(".hud-hint")?.textContent?.includes("Idle orbit active"),
    null,
    { timeout: 16_000 }
  )
  await page.waitForTimeout(700)
  if (!(await page.locator(".refocus").isVisible())) {
    throw new Error("Expected Refocus terminal to be visible during idle orbit.")
  }
  const midIdleTransform = await getCameraTransform()
  if (midIdleTransform === preIdleTransform) {
    throw new Error("Expected idle orbit to rotate the camera.")
  }
  await page.mouse.move(400, 400)
  await page.mouse.move(440, 400)
  // Wait for the spherical swing-back animation to finish cleanly at the saved pose.
  await page.waitForTimeout(1250)
  const postIdleTransform = await getCameraTransform()
  const parseNums = str => (str.match(/-?\d+(?:\.\d+)?(?:e[+-]?\d+)?/gi) || []).map(Number)
  const aNums = parseNums(preIdleTransform)
  const bNums = parseNums(postIdleTransform)
  const maxDiff = aNums.reduce((m, v, i) => Math.max(m, Math.abs(v - (bNums[i] ?? 0))), 0)
  if (aNums.length === 0 || aNums.length !== bNums.length || maxDiff > 2.5) {
    throw new Error(`Expected unidle to swing camera back (maxDiff=${maxDiff}).`)
  }

  // Unfocus terminal by clicking the dark room, then verify WASD and Arrow keys fly the camera.
  await page.mouse.click(100, 420)
  const holdUntilCameraMoves = async (key, label) => {
    const before = await getCameraTransform()
    await page.keyboard.down(key)
    try {
      await page.waitForFunction(
        prev => {
          const el = document.querySelector(".css3d-layer > div > div > div")
          return Boolean(el && el.style.transform !== prev)
        },
        before,
        { timeout: 3000 }
      )
      await page.waitForTimeout(300)
    } catch {
      throw new Error(`Expected ${label} (${key}) to move the camera when unfocused from terminal.`)
    } finally {
      await page.keyboard.up(key)
    }
  }
  await holdUntilCameraMoves("KeyD", "WASD flight key")
  await holdUntilCameraMoves("ArrowUp", "ArrowUp alternate flight key")
  if (!(await page.locator(".refocus").isVisible())) {
    throw new Error("Expected Refocus terminal to appear after flying away with keyboard.")
  }

  // Try diving below the desk plane via Q key, mouse pitch-down orbit, and zoom-out.
  await page.keyboard.down("KeyQ")
  try {
    await page.waitForFunction(
      () => {
        const s = window.__crtCameraState()
        return s.camY <= s.minCamY + 0.06
      },
      null,
      { timeout: 12_000 }
    )
    await page.waitForTimeout(500)
  } finally {
    await page.keyboard.up("KeyQ")
  }
  const afterDive = await page.evaluate(() => window.__crtCameraState())
  if (afterDive.camY < afterDive.minCamY - 0.02 || afterDive.camY <= afterDive.deskY + 0.35) {
    throw new Error(`Camera flew below desk plane on KeyQ: ${JSON.stringify(afterDive)}`)
  }
  await page.mouse.move(180, 620)
  await page.mouse.down()
  await page.mouse.move(180, 120, { steps: 12 })
  await page.mouse.up()
  await page.mouse.wheel(0, 900)
  await page.waitForTimeout(350)
  const afterOrbitDown = await page.evaluate(() => window.__crtCameraState())
  if (afterOrbitDown.camY < afterOrbitDown.minCamY - 0.02 || afterOrbitDown.camY <= afterOrbitDown.deskY + 0.35) {
    throw new Error(`Camera orbited below desk plane: ${JSON.stringify(afterOrbitDown)}`)
  }
  await shot("05c-low-desk-clamp.png")
  console.log(`Floor lock verified: minCamY=${afterOrbitDown.minCamY.toFixed(2)}, camY=${afterOrbitDown.camY.toFixed(2)}, deskY=${afterOrbitDown.deskY.toFixed(2)}`)

  await page.locator(".refocus").click()
  await page.waitForTimeout(1050)

  // Drag the dark room outside the monitor to verify manual orbit reveals Refocus terminal.
  await page.mouse.move(110, 420)
  await page.mouse.down()
  await page.mouse.move(280, 350, { steps: 8 })
  await page.mouse.up()
  await page.waitForTimeout(350)
  if (!(await page.locator(".refocus").isVisible())) {
    throw new Error("Expected Refocus terminal to appear after manually dragging the camera.")
  }
  await page.locator(".refocus").click()
  await page.waitForTimeout(850)

  // Reveal top bar via edge proximity, toggle Flat view, and verify running session stays intact.
  await page.mouse.move(720, 12)
  await page.waitForFunction(() => document.querySelector(".hud-top")?.dataset.open === "true", null, { timeout: 3000 })
  await page.locator(".toggle-flat").click()
  await page.waitForTimeout(350)
  const flatText = await page.locator(".screen").textContent()
  const flatBox = await page.locator(".screen").boundingBox()
  if (!flatText.includes("CRT96-Linux") || !flatBox || flatBox.height < 350) {
    throw new Error(`Flat view failed check: text ok=${flatText.includes("CRT96-Linux")}, box=${JSON.stringify(flatBox)}`)
  }
  await shot("06-flat.png")

  // Verify instant in-memory snapshot Restart in Flat view restores a single fresh cjsh session.
  const tRestart = Date.now()
  await page.locator(".flat-restart").click()
  await page.waitForFunction(
    () => {
      const txt = document.querySelector(".screen")?.textContent || ""
      return (
        document.querySelector(".status")?.textContent?.includes("cjsh runs in this page") &&
        txt.includes("Started in ") &&
        txt.includes("help: f1") &&
        !txt.includes("CRT96-Linux")
      )
    },
    null,
    { timeout: 15_000 }
  )
  await page.waitForTimeout(900)
  const flatRestartBannerCount = await page.evaluate(
    () => (document.querySelector(".screen .xterm-rows")?.textContent?.match(/Started in /g) || []).length
  )
  if (flatRestartBannerCount !== 1) {
    throw new Error(`Expected exactly 1 cjsh banner after Flat Restart, got ${flatRestartBannerCount}`)
  }
  console.log(`In-memory snapshot restart ready in ${Date.now() - tRestart}ms (banners=${flatRestartBannerCount})`)

  // Switch back to 3D CRT and test the physical RST bezel button while cjsh is already running.
  await page.locator(".toggle-flat").click()
  await page.waitForTimeout(450)
  await page.locator(".crt-screen-shell .screen").click()
  await page.keyboard.type('echo "BEFORE-BEZEL-RST"')
  await page.keyboard.press("Enter")
  await page.waitForFunction(
    () => document.querySelector(".screen .xterm-rows")?.textContent?.includes("BEFORE-BEZEL-RST"),
    null,
    { timeout: 10_000 }
  )
  // Click the 3D monitor RST button on the lower-right chin (x ~ 69.5%, y ~ 86.5% at 1440x900).
  await page.mouse.click(1002, 778)
  await page.waitForFunction(
    () => {
      const txt = document.querySelector(".screen .xterm-rows")?.textContent || ""
      return (
        document.querySelector(".status")?.textContent?.includes("cjsh runs in this page") &&
        txt.includes("Started in ") &&
        txt.includes("help: f1") &&
        !txt.includes("BEFORE-BEZEL-RST")
      )
    },
    null,
    { timeout: 15_000 }
  )
  await page.waitForTimeout(1600)
  const bezelRestartBannerCount = await page.evaluate(
    () => (document.querySelector(".screen .xterm-rows")?.textContent?.match(/Started in /g) || []).length
  )
  if (bezelRestartBannerCount !== 1) {
    throw new Error(`Expected exactly 1 cjsh banner after 3D bezel RST, got ${bezelRestartBannerCount}`)
  }
  console.log(`3D bezel RST verified (banners=${bezelRestartBannerCount})`)

  // Verify Formal docs link returns HTTP 200.
  const docsResponse = await page.request.get(`http://127.0.0.1:${port}/docs/`)
  if (docsResponse.status() !== 200) {
    throw new Error(`Expected /docs/ to return 200, received ${docsResponse.status()}`)
  }

  if (errors.length > 0) {
    throw new Error(`Browser errors detected:\n${errors.join("\n")}`)
  }
  console.log("Verified 3D CRT playground: startup time, intro swing, auto-hiding bars, always-visible Refocus, Orbit, idle snap-back, flat mode, and /docs/.")
} finally {
  await browser?.close()
  server.kill()
}
