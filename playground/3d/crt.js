import * as THREE from "three"
import { OrbitControls } from "three/addons/controls/OrbitControls.js"
import { CSS3DRenderer, CSS3DObject } from "three/addons/renderers/CSS3DRenderer.js"
import { RoundedBoxGeometry } from "three/addons/geometries/RoundedBoxGeometry.js"
import { RectAreaLightUniformsLib } from "three/addons/lights/RectAreaLightUniformsLib.js"
import { Terminal } from "../../assets/playground/xterm.mjs"
import { FitAddon } from "../../assets/playground/addon-fit.mjs"

const U = 200 // 1 design unit = 200 CSS pixels so WebGL and CSS3DRenderer align 1:1.
const SCREEN_PX_W = 860
const SCREEN_PX_H = 560
const SCREEN_W = SCREEN_PX_W / U // 4.30 design units
const SCREEN_H = SCREEN_PX_H / U // 2.80 design units
const SCREEN_Y = 0.18
const SCREEN_Z = 1.18
const DESK_Y = -2.67
const CAMERA_MIN_Y = (DESK_Y + 0.48) * U
const CAMERA_MAX_Y = 7.5 * U
const TARGET_MIN_Y = (DESK_Y + 0.25) * U

const v3 = (x, y, z) => new THREE.Vector3(x * U, y * U, z * U)

const MONITOR_CENTER = v3(0, -0.12, -0.2)
const IDLE_MS = (() => {
  const sec = Number(new URLSearchParams(location.search).get("idle"))
  return Number.isFinite(sec) && sec > 0 ? sec * 1000 : 25_000
})()

const INTRO_START = {
  pos: v3(-6.4, 2.25, 11.4),
  target: v3(0.15, -0.25, -0.1),
}

const CAMERA_PRESETS = {
  screen: {
    pos: v3(0, 0.02, 8.65),
    target: v3(0, -0.02, 1.18),
    orbitOnly: false,
    autoRotate: false,
    hint: "Select screen to type · Drag outside bezel or pick a view to inspect",
  },
  note: {
    pos: v3(-1.72, -1.76, 4.65),
    target: v3(-1.84, -1.87, 1.45),
    orbitOnly: true,
    autoRotate: false,
    hint: "Operator sticky note · shortcuts, bezel keys, and camera controls",
  },
  rear: {
    pos: v3(0, 0.24, -7.45),
    target: v3(0, 0.08, -2.25),
    orbitOnly: true,
    autoRotate: false,
    hint: "Rear spec plate · guest stack, sandbox caution, and build licenses",
  },
  orbit: {
    pos: v3(6.4, 2.35, 8.2),
    target: MONITOR_CENTER.clone(),
    orbitOnly: true,
    autoRotate: true,
    hint: "Orbiting monitor · Drag to inspect manually or select Refocus terminal",
  },
}

const hudTopEl = document.querySelector(".hud-top")
const hudBottomEl = document.querySelector(".hud-bottom")
const edgeTopBtn = document.querySelector(".edge-top")
const edgeBottomBtn = document.querySelector(".edge-bottom")
const stageEl = document.querySelector(".stage")
const cssLayerEl = document.querySelector(".css3d-layer")
const webglLayerEl = document.querySelector(".webgl-layer")
const hintEl = document.querySelector(".hud-hint")
const flatStageEl = document.querySelector(".flat-stage")
const flatHostEl = document.querySelector(".flat-host")
const screenShellEl = document.querySelector(".crt-screen-shell")
const screenEl = screenShellEl.querySelector(".screen")
const statusGroupEl = document.querySelector(".status-group")
const flatStatusSlotEl = document.querySelector(".flat-status-slot")
const statusEl = document.querySelector(".status")
const ledEls = [...document.querySelectorAll(".led")]
const refocusBtn = document.querySelector(".refocus")
const flatPreviousBtn = document.querySelector(".flat-previous")
const flatRestartBtn = document.querySelector(".flat-restart")
const flatBtn = document.querySelector(".toggle-flat")
const guideLinkEl = document.querySelector(".guide-link")
const formalDocsLinkEl = document.querySelector(".formal-docs")
const viewButtons = [...document.querySelectorAll(".camera-bar button")]

// Point the Playground guide link at playground/ relative to whichever docs base is active.
if (guideLinkEl && formalDocsLinkEl) {
  const base = formalDocsLinkEl.getAttribute("href") || "../../"
  guideLinkEl.setAttribute("href", base + "playground/")
}

const reducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)")
const narrowViewport = window.matchMedia("(max-width: 820px)")

let vmState = "booting"
let powerOn = true
let flatMode = false
let activeView = "screen"
let orbitOnlyMode = false
let introActive = false
let idleActive = false
let idleReturn = null
let idlePointerOrigin = null
let lastActivityAt = performance.now()
let barsIntroDone = false
let topBarOpen = true
let bottomBarOpen = true
let pointerY = -1
let sceneReady = false
let screenActivityTarget = 0
let screenActivity = 0

// ---------------------------------------------------------------------------
// 1. Live cjsh + Linux v86 terminal (reuses existing playground worker/assets)
// ---------------------------------------------------------------------------

const encoder = new TextEncoder()
await document.fonts.load('500 17px "Geist Mono"')

const terminal = new Terminal({
  fontFamily: '"Geist Mono", monospace',
  fontSize: 17,
  fontWeight: "500",
  fontWeightBold: "700",
  lineHeight: 1.24,
  cursorBlink: !reducedMotion.matches,
  minimumContrastRatio: 7,
  screenReaderMode: true,
  theme: {
    background: "#0a0e20",
    foreground: "#f5f7ff",
    cursor: "#ffe05c",
    cursorAccent: "#0a0e20",
    selectionBackground: "#445194",
    black: "#444d82",
    red: "#ff7c89",
    green: "#7ee89c",
    yellow: "#ffe05c",
    blue: "#94abff",
    magenta: "#e0a3ff",
    cyan: "#82edf2",
    white: "#f5f7ff",
    brightBlack: "#8590c4",
    brightRed: "#ffa1ab",
    brightGreen: "#a8f7bc",
    brightYellow: "#ffef9e",
    brightBlue: "#b8c7ff",
    brightMagenta: "#ecc2ff",
    brightCyan: "#b0f5f9",
    brightWhite: "#ffffff",
  },
})

const fit = new FitAddon()
terminal.loadAddon(fit)
terminal.open(screenEl)

// Project viewport pointer events through the 3D camera onto the CRT glass plane so
// xterm.js cell coordinates (mouse reporting, text selection, links) stay pixel-accurate
// under CSS3D perspective scaling and oblique 3D camera angles.
const screenRaycaster = new THREE.Raycaster()
const screenRayNdc = new THREE.Vector2()
const screenHitPlane = new THREE.Plane(new THREE.Vector3(0, 0, 1), -SCREEN_Z * U)
const screenHitPoint = new THREE.Vector3()

function getUntransformedOffset(element, ancestor) {
  let left = 0
  let top = 0
  let node = element
  while (node && node !== ancestor) {
    left += node.offsetLeft
    top += node.offsetTop
    node = node.offsetParent
  }
  return [left, top]
}

function get3DScreenElementCoords(event, element) {
  if (flatMode || !camera) return null
  const stageRect = stageEl.getBoundingClientRect()
  if (!stageRect.width || !stageRect.height) return null
  camera.updateMatrixWorld()
  screenRayNdc.set(
    ((event.clientX - stageRect.left) / stageRect.width) * 2 - 1,
    -((event.clientY - stageRect.top) / stageRect.height) * 2 + 1
  )
  screenRaycaster.setFromCamera(screenRayNdc, camera)
  if (!screenRaycaster.ray.intersectPlane(screenHitPlane, screenHitPoint)) return null

  const shellX = screenHitPoint.x + SCREEN_PX_W / 2
  const shellY = (SCREEN_Y * U - screenHitPoint.y) + SCREEN_PX_H / 2
  const [offLeft, offTop] = getUntransformedOffset(element, screenShellEl)
  const style = window.getComputedStyle(element)
  const padLeft = parseInt(style.getPropertyValue("padding-left"), 10) || 0
  const padTop = parseInt(style.getPropertyValue("padding-top"), 10) || 0
  return [shellX - offLeft - padLeft, shellY - offTop - padTop]
}

const mouseService = terminal._core?._mouseService
if (mouseService) {
  const origGetCoords = mouseService.getCoords.bind(mouseService)
  const origGetMouseReportCoords = mouseService.getMouseReportCoords.bind(mouseService)

  mouseService.getCoords = function (event, element, colCount, rowCount, isSelection) {
    if (flatMode || !camera) {
      return origGetCoords(event, element, colCount, rowCount, isSelection)
    }
    if (!this._charSizeService?.hasValidSize) return undefined
    const coords = get3DScreenElementCoords(event, element)
    if (!coords) return undefined
    const cellW = this._renderService.dimensions.css.cell.width
    const cellH = this._renderService.dimensions.css.cell.height
    let col = Math.ceil((coords[0] + (isSelection ? cellW / 2 : 0)) / cellW)
    let row = Math.ceil(coords[1] / cellH)
    col = Math.min(Math.max(col, 1), colCount + (isSelection ? 1 : 0))
    row = Math.min(Math.max(row, 1), rowCount)
    return [col, row]
  }

  mouseService.getMouseReportCoords = function (event, element) {
    if (flatMode || !camera) {
      return origGetMouseReportCoords(event, element)
    }
    if (!this._charSizeService?.hasValidSize) return undefined
    const coords = get3DScreenElementCoords(event, element)
    if (!coords) return undefined
    const dims = this._renderService.dimensions.css
    const x = Math.min(Math.max(coords[0], 0), dims.canvas.width - 1)
    const y = Math.min(Math.max(coords[1], 0), dims.canvas.height - 1)
    return {
      col: Math.floor(x / dims.cell.width),
      row: Math.floor(y / dims.cell.height),
      x: Math.floor(x),
      y: Math.floor(y),
    }
  }
}

let worker = null
let pendingInput = ""
let inputFrame = 0
let restartFallbackTimer = 0
let awaitingRestartAck = false
let syncRestartAck = null
let outputReady = false
let endBoot
// This promise ends at the first output of the shell, or if the shell cannot start.
const booted = new Promise(resolve => { endBoot = resolve })

function setBarState(topOpen, bottomOpen) {
  topBarOpen = topOpen
  bottomBarOpen = bottomOpen
  hudTopEl.dataset.open = String(topOpen)
  hudBottomEl.dataset.open = String(bottomOpen)
  document.body.classList.toggle("bottom-bar-open", bottomOpen)
}

function updateBarsFromPointer(y = pointerY) {
  if (flatMode || !barsIntroDone) {
    setBarState(true, true)
    return
  }
  const topFocus = Boolean(hudTopEl.querySelector(":focus-visible"))
  const bottomFocus = Boolean(hudBottomEl.querySelector(":focus-visible"))
  const topHover = hudTopEl.matches(":hover") || edgeTopBtn.matches(":hover")
  const bottomHover = hudBottomEl.matches(":hover") || edgeBottomBtn.matches(":hover")

  const nextTop =
    topFocus || topHover || (y >= 0 && (topBarOpen ? y <= 112 : y <= 54))
  const nextBottom =
    bottomFocus ||
    bottomHover ||
    (y >= 0 && (bottomBarOpen ? y >= window.innerHeight - 112 : y >= window.innerHeight - 54))
  setBarState(nextTop, nextBottom)
}

function startIntroBarFlyAway() {
  if (barsIntroDone) return
  barsIntroDone = true
  hudTopEl.classList.add("intro-exit")
  hudBottomEl.classList.add("intro-exit")
  updateBarsFromPointer()
  setTimeout(() => {
    hudTopEl.classList.remove("intro-exit")
    hudBottomEl.classList.remove("intro-exit")
  }, 1150)
}

edgeTopBtn.addEventListener("click", () => setBarState(true, bottomBarOpen))
edgeBottomBtn.addEventListener("click", () => setBarState(topBarOpen, true))
edgeTopBtn.addEventListener("pointerenter", () => setBarState(true, bottomBarOpen))
edgeBottomBtn.addEventListener("pointerenter", () => setBarState(topBarOpen, true))
hudTopEl.addEventListener("focusin", () => updateBarsFromPointer())
hudTopEl.addEventListener("focusout", () => requestAnimationFrame(() => updateBarsFromPointer()))
hudBottomEl.addEventListener("focusin", () => updateBarsFromPointer())
hudBottomEl.addEventListener("focusout", () => requestAnimationFrame(() => updateBarsFromPointer()))

function syncIndicators() {
  const effective = powerOn ? vmState : "off"
  for (const el of ledEls) el.dataset.state = effective
  screenShellEl.dataset.power = powerOn ? "on" : "off"
  updateHardwareVisuals?.()
}

function triggerCrtFlash() {
  if (reducedMotion.matches || flatMode) return
  screenShellEl.classList.remove("flashing")
  void screenShellEl.offsetWidth
  screenShellEl.classList.add("flashing")
}

screenShellEl.addEventListener("animationend", () => {
  screenShellEl.classList.remove("flashing")
})

function sendInput() {
  if (!worker) return
  const bytes = new Uint8Array(4096)
  const { read, written } = encoder.encodeInto(pendingInput, bytes)
  worker.postMessage(bytes.subarray(0, written), [bytes.buffer])
  pendingInput = pendingInput.slice(read)
  if (pendingInput) inputFrame = requestAnimationFrame(sendInput)
}

function spawnWorker() {
  worker?.terminate()
  const url = new URL("./worker.js", import.meta.url)
  url.hash = `${terminal.cols}x${terminal.rows}`
  const current = new Worker(url, { type: "module" })
  worker = current

  current.onmessage = ({ data }) => {
    if (current !== worker) return
    if (data && typeof data === "object" && data.restarted) {
      clearTimeout(restartFallbackTimer)
      awaitingRestartAck = false
      syncRestartAck?.()
      return
    }
    if (data && typeof data === "object" && data.respawn) {
      clearTimeout(restartFallbackTimer)
      awaitingRestartAck = false
      terminal.reset()
      spawnWorker()
      return
    }
    // Discard stale terminal bytes from the previous VM session until restart completes.
    if (awaitingRestartAck) return
    if (!data) {
      vmState = "stopped"
      flatPreviousBtn.disabled = true
      endBoot()
      statusEl.value = flatMode
        ? "cjsh stopped. Select Restart to start a new session."
        : "cjsh stopped. Select RST on the monitor to start a new session."
      syncIndicators()
      return
    }
    if (!outputReady) {
      outputReady = true
      vmState = "ready"
      endBoot()
      flatPreviousBtn.disabled = false
      lastActivityAt = performance.now()
      statusEl.value = "cjsh runs in this page."
      syncIndicators()
    }
    screenActivityTarget = 1
    terminal.write(data)
  }

  current.onerror = event => {
    if (current !== worker) return
    event.preventDefault()
    clearTimeout(restartFallbackTimer)
    awaitingRestartAck = false
    current.terminate()
    worker = null
    vmState = "error"
    endBoot()
    flatPreviousBtn.disabled = true
    statusEl.value = "The playground stopped with an error. Check WebAssembly support and select Restart."
    syncIndicators()
  }
}

function startSession() {
  cancelAnimationFrame(inputFrame)
  clearTimeout(restartFallbackTimer)
  pendingInput = ""
  outputReady = false
  flatPreviousBtn.disabled = true
  terminal.reset()
  vmState = "booting"
  statusEl.value = "Starting Linux and cjsh…"
  if (!powerOn) powerOn = true
  syncIndicators()
  triggerCrtFlash()

  // Reuse the running worker for fast snapshot restore; respawn if a shell loop blocks it.
  if (worker) {
    const current = worker
    let ackedSync = false
    awaitingRestartAck = true
    syncRestartAck = () => {
      ackedSync = true
    }
    current.postMessage({ restart: true, size: [terminal.cols, terminal.rows] })
    syncRestartAck = null
    if (!ackedSync && worker === current && awaitingRestartAck) {
      restartFallbackTimer = setTimeout(() => {
        if (worker === current && awaitingRestartAck) {
          awaitingRestartAck = false
          terminal.reset()
          spawnWorker()
        }
      }, 1500)
    }
  } else {
    awaitingRestartAck = false
    spawnWorker()
  }
}

terminal.onData(text => {
  markUserActive(true)
  if (!worker || !powerOn) return
  if (!pendingInput) inputFrame = requestAnimationFrame(sendInput)
  pendingInput += text
})

terminal.onResize(({ rows, cols }) => {
  worker?.postMessage({ size: [cols, rows] })
})

let lastScreenW = 0
let lastScreenH = 0
new ResizeObserver(() => {
  const w = Math.round(screenEl.clientWidth)
  const h = Math.round(screenEl.clientHeight)
  if (w > 0 && h > 0 && (w !== lastScreenW || h !== lastScreenH)) {
    lastScreenW = w
    lastScreenH = h
    fit.fit()
  }
}).observe(screenEl)

function togglePower() {
  powerOn = !powerOn
  syncIndicators()
  if (powerOn) {
    triggerCrtFlash()
    if (!flatMode && activeView === "screen") terminal.focus()
  } else {
    blurTerminal()
  }
}

refocusBtn.addEventListener("click", () => {
  selectView("screen")
  terminal.focus()
  syncZoomControl()
})

flatPreviousBtn.addEventListener("click", () => {
  if (flatPreviousBtn.disabled) return
  terminal.focus()
  terminal.input("\x1b[A")
})

flatRestartBtn.addEventListener("click", () => {
  startSession()
  terminal.focus()
})

const FLY_KEYS = new Set([
  "KeyW",
  "KeyA",
  "KeyS",
  "KeyD",
  "KeyQ",
  "KeyE",
  "ArrowUp",
  "ArrowDown",
  "ArrowLeft",
  "ArrowRight",
  "Space",
  "ShiftLeft",
  "ShiftRight",
])
const heldFlyKeys = new Set()

function isTerminalFocused() {
  return Boolean(screenEl.contains(document.activeElement))
}

function syncZoomControl() {
  if (!controls) return
  controls.enableZoom = !flatMode && !isTerminalFocused()
}

function blurTerminal() {
  if (isTerminalFocused() && document.activeElement instanceof HTMLElement) {
    document.activeElement.blur()
  }
  syncZoomControl()
}

function forwardWheelToTerminal(event) {
  const xtermScreen = screenEl.querySelector(".xterm-screen")
  const hasMouseWheelProtocol =
    terminal.modes.mouseTrackingMode !== "none" && terminal.modes.mouseTrackingMode !== "x10"
  const inAlternateBuffer = terminal.buffer.active.type === "alternate"
  if (xtermScreen && (hasMouseWheelProtocol || inAlternateBuffer)) {
    xtermScreen.dispatchEvent(
      new WheelEvent("wheel", {
        bubbles: true,
        cancelable: true,
        clientX: event.clientX,
        clientY: event.clientY,
        deltaX: event.deltaX,
        deltaY: event.deltaY,
        deltaZ: event.deltaZ,
        deltaMode: event.deltaMode,
        ctrlKey: event.ctrlKey,
        shiftKey: event.shiftKey,
        altKey: event.altKey,
        metaKey: event.metaKey,
      })
    )
    event.preventDefault()
    return
  }
  const scrollable = terminal._core?._viewport?._scrollableElement
  if (scrollable?.delegateScrollFromMouseWheelEvent) {
    scrollable.delegateScrollFromMouseWheelEvent(event)
  } else if (event.deltaY !== 0) {
    const step =
      event.deltaMode === WheelEvent.DOM_DELTA_LINE
        ? event.deltaY
        : event.deltaMode === WheelEvent.DOM_DELTA_PAGE
          ? event.deltaY * Math.max(1, terminal.rows - 1)
          : Math.sign(event.deltaY) * Math.max(1, Math.round(Math.abs(event.deltaY) / 40))
    terminal.scrollLines(Math.round(step))
  }
  if (!event.defaultPrevented) event.preventDefault()
}

terminal.attachCustomWheelEventHandler(() => flatMode || isTerminalFocused())
screenEl.addEventListener("focusin", syncZoomControl)
screenEl.addEventListener("focusout", event => {
  if (!controls) return
  controls.enableZoom = !flatMode && !screenEl.contains(event.relatedTarget)
})

// Prevent text selection or terminal clicks from rotating the 3D camera.
screenShellEl.addEventListener("pointerdown", event => {
  if (!flatMode && !orbitOnlyMode) {
    event.stopPropagation()
    heldFlyKeys.clear()
    if (activeView !== "screen") selectView("screen")
    terminal.focus()
    syncZoomControl()
  }
})

// Block xterm wheel handling while unfocused in 3D mode so the wheel zooms the camera.
screenShellEl.addEventListener(
  "wheel",
  event => {
    if (flatMode || isTerminalFocused()) return
    event.preventDefault()
  },
  { capture: true, passive: false }
)

// ---------------------------------------------------------------------------
// 2. High-resolution CanvasTexture generators for monitor hardware spec labels
// ---------------------------------------------------------------------------

function makeCanvasTexture(width, height, draw) {
  const canvas = document.createElement("canvas")
  canvas.width = width
  canvas.height = height
  const ctx = canvas.getContext("2d")
  draw(ctx, width, height)
  const texture = new THREE.CanvasTexture(canvas)
  texture.colorSpace = THREE.SRGBColorSpace
  texture.anisotropy = 8
  texture.needsUpdate = true
  return texture
}

function drawScrews(ctx, w, h, inset = 22) {
  for (const [x, y] of [
    [inset, inset],
    [w - inset, inset],
    [inset, h - inset],
    [w - inset, h - inset],
  ]) {
    ctx.fillStyle = "#5c6068"
    ctx.beginPath()
    ctx.arc(x, y, 8, 0, Math.PI * 2)
    ctx.fill()
    ctx.strokeStyle = "#26282e"
    ctx.lineWidth = 2.5
    ctx.beginPath()
    ctx.moveTo(x - 5, y - 3)
    ctx.lineTo(x + 5, y + 3)
    ctx.stroke()
  }
}

function createRearSpecTexture() {
  return makeCanvasTexture(1280, 860, (ctx, w, h) => {
    // Brushed metallic aluminum spec plate
    const grad = ctx.createLinearGradient(0, 0, w, h)
    grad.addColorStop(0, "#d8d5c9")
    grad.addColorStop(0.5, "#e5e2d8")
    grad.addColorStop(1, "#c7c3b7")
    ctx.fillStyle = grad
    ctx.fillRect(0, 0, w, h)

    ctx.strokeStyle = "#1d202b"
    ctx.lineWidth = 6
    ctx.strokeRect(14, 14, w - 28, h - 28)
    drawScrews(ctx, w, h, 32)

    // Header band
    ctx.fillStyle = "#15192d"
    ctx.fillRect(54, 30, w - 108, 94)
    ctx.fillStyle = "#ffd84d"
    ctx.fillRect(54, 118, w - 108, 6)

    ctx.fillStyle = "#f2f4ff"
    ctx.font = '700 34px "Geist Mono", monospace'
    ctx.fillText("CJ'S SHELL COMPUTING SYSTEMS", 78, 74)
    ctx.fillStyle = "#8ce8ea"
    ctx.font = '500 20px "Geist Mono", monospace'
    ctx.fillText("MODEL CJSH-CRT-96  //  CLIENT-SIDE WEBASSEMBLY TERMINAL", 78, 106)

    // Compact hardware & software stack table
    const rows = [
      ["GUEST KERNEL", "Linux 6.18.71 (x86 · pre-booted snapshot)"],
      ["SHELL + UTILS", "cjsh Release (-O3) + BusyBox 1.38.0"],
      ["FIRMWARE", "SeaBIOS 1.16.2 · zstd VM state snapshot"],
      ["VM RUNTIME", "v86 WebAssembly · 80 MB RAM · virtio-console0"],
      ["TERMINAL UI", "xterm.js + FitAddon · Geist Mono · WCAG >= 7"],
      ["3D RENDERER", "Three.js WebGLRenderer + CSS3DRenderer (procedural)"],
      ["SOURCE + DOCS", "github.com/cjshell/cjsh · cjshell.github.io/cjsh"],
    ]

    let y = 166
    rows.forEach(([label, value], index) => {
      if (index % 2 === 0) {
        ctx.fillStyle = "#0000000e"
        ctx.fillRect(54, y - 28, w - 108, 44)
      }
      ctx.fillStyle = "#2436d9"
      ctx.font = '700 20px "Geist Mono", monospace'
      ctx.fillText(label, 72, y)

      ctx.fillStyle = "#161926"
      ctx.font = '500 21px "Geist Mono", monospace'
      ctx.fillText(value, 286, y)
      y += 46
    })

    // Integrated yellow-and-black sandbox caution box (classic CRT rear safety block)
    const boxX = 54
    const boxY = 482
    const boxW = w - 108
    const boxH = 212
    ctx.fillStyle = "#f4efe0"
    ctx.fillRect(boxX, boxY, boxW, boxH)
    ctx.strokeStyle = "#181a24"
    ctx.lineWidth = 4
    ctx.strokeRect(boxX, boxY, boxW, boxH)

    // Clipped yellow & black hazard header bar
    ctx.save()
    ctx.beginPath()
    ctx.rect(boxX + 2, boxY + 2, boxW - 4, 54)
    ctx.clip()
    ctx.fillStyle = "#ffd84d"
    ctx.fillRect(boxX + 2, boxY + 2, boxW - 4, 54)
    ctx.fillStyle = "#141620"
    for (let hx = boxX - 30; hx < boxX + boxW + 20; hx += 44) {
      ctx.beginPath()
      ctx.moveTo(hx, boxY + 2)
      ctx.lineTo(hx + 18, boxY + 2)
      ctx.lineTo(hx + 4, boxY + 18)
      ctx.lineTo(hx - 14, boxY + 18)
      ctx.closePath()
      ctx.fill()
    }
    ctx.restore()

    ctx.fillStyle = "#141620"
    ctx.font = '700 24px "Geist Mono", monospace'
    ctx.fillText("CAUTION · SANDBOXED BROWSER VM (NO HOST OR NETWORK ACCESS)", boxX + 20, boxY + 44)

    const warnings = [
      ["WEB WORKER ISOLATION", "v86 runs off the main thread so loops never freeze UI."],
      ["ZERO NETWORK ACCESS", "Linux runs offline inside browser memory only."],
      ["ZERO HOST FILE ACCESS", "Commands cannot read or modify files on your device."],
      ["EPHEMERAL SESSION", "Select RST or Restart to reset files and examples."],
    ]
    const colW = (boxW - 40) / 2
    warnings.forEach(([title, desc], idx) => {
      const col = idx % 2
      const row = Math.floor(idx / 2)
      const cx = boxX + 20 + col * colW
      const cy = boxY + 90 + row * 68
      ctx.fillStyle = "#2436d9"
      ctx.fillRect(cx, cy - 17, 9, 19)
      ctx.fillStyle = "#141620"
      ctx.font = '700 18px "Geist Mono", monospace'
      ctx.fillText(title, cx + 18, cy)
      ctx.fillStyle = "#2f3448"
      ctx.font = '500 16.5px "Geist Mono", monospace'
      ctx.fillText(desc, cx + 18, cy + 25)
    })

    // Bottom compliance, build recipe, and barcode strip
    ctx.fillStyle = "#161926"
    ctx.font = '700 17px "Geist Mono", monospace'
    ctx.fillText("SERIAL: CJSH-2026-WASM-0096 · BUILD: .github/scripts/playground/build.sh", 58, 738)
    ctx.font = '500 17px "Geist Mono", monospace'
    ctx.fillStyle = "#32374a"
    ctx.fillText("LICENSES: MIT (cjsh, Three.js) · GPLv2 (Linux, BusyBox) · BSD (v86)", 58, 770)
    ctx.fillText("SOURCE ARCHIVES: /playground/#source-and-licenses", 58, 798)

    // Barcode graphic on bottom right
    let bx = 944
    const pattern = [4, 2, 6, 2, 2, 4, 2, 6, 4, 2, 2, 2, 6, 4, 2, 4, 2, 2, 6, 2, 4, 2, 4, 6, 2, 2, 4, 4, 2, 6]
    ctx.fillStyle = "#141620"
    pattern.forEach((width, i) => {
      if (i % 2 === 0) ctx.fillRect(bx, 718, width * 2.0, 68)
      bx += width * 2.0 + 2.8
    })
    ctx.font = '600 15px "Geist Mono", monospace'
    ctx.fillText("*CJSH-CRT-96*", 986, 808)
  })
}

// Compact single-stroke handwritten pen alphabet (x in 0..w, y=0 cap, y=4 x-height, y=10 baseline, y=13 descender).
const HAND_GLYPHS = {
  A: { w: 6.4, s: [[[0.4, 10], [3.2, 0.2], [6.0, 10]], [[1.4, 6.6], [5.1, 6.3]]] },
  B: { w: 6.2, s: [[[0.9, 0.4], [0.7, 10]], [[0.9, 0.5], [4.3, 0.5], [5.4, 2.2], [4.6, 4.7], [1.0, 5.0], [4.9, 5.4], [5.7, 7.6], [4.4, 9.9], [0.8, 10]]] },
  C: { w: 6.0, s: [[[5.5, 2.0], [4.2, 0.4], [2.0, 0.6], [0.7, 3.0], [0.6, 7.2], [1.9, 9.7], [4.3, 9.9], [5.6, 8.4]]] },
  D: { w: 6.4, s: [[[0.9, 0.4], [0.8, 10]], [[0.9, 0.5], [3.8, 0.7], [5.6, 2.8], [5.7, 7.2], [3.9, 9.7], [0.8, 10]]] },
  E: { w: 5.8, s: [[[1.0, 0.5], [0.8, 10]], [[1.0, 0.6], [5.1, 0.4]], [[0.9, 5.0], [4.3, 4.9]], [[0.8, 10], [5.2, 9.8]]] },
  F: { w: 5.4, s: [[[4.9, 0.5], [0.9, 0.6], [0.8, 10]], [[0.9, 5.1], [4.2, 4.9]]] },
  G: { w: 6.4, s: [[[5.6, 2.0], [4.1, 0.4], [1.9, 0.7], [0.7, 3.2], [0.7, 7.4], [2.0, 9.8], [4.5, 9.8], [5.6, 7.8], [5.6, 5.5], [3.4, 5.5]]] },
  H: { w: 6.2, s: [[[0.9, 0.4], [0.8, 10]], [[5.4, 0.4], [5.2, 10]], [[0.9, 5.1], [5.3, 4.9]]] },
  I: { w: 3.4, s: [[[1.7, 0.5], [1.6, 10]], [[0.4, 0.5], [3.0, 0.4]], [[0.4, 10], [3.0, 9.9]]] },
  J: { w: 5.2, s: [[[4.1, 0.5], [3.9, 7.8], [2.9, 9.9], [1.2, 9.7], [0.5, 8.1]]] },
  K: { w: 6.0, s: [[[0.9, 0.4], [0.8, 10]], [[5.4, 0.5], [1.0, 5.4], [5.6, 10]]] },
  L: { w: 5.2, s: [[[0.9, 0.4], [0.8, 10], [4.9, 9.8]]] },
  M: { w: 7.4, s: [[[0.7, 10], [1.0, 0.5], [3.7, 6.2], [6.4, 0.5], [6.6, 10]]] },
  N: { w: 6.4, s: [[[0.8, 10], [1.0, 0.5], [5.4, 10], [5.6, 0.4]]] },
  O: { w: 6.6, s: [[[3.4, 0.4], [1.4, 1.4], [0.6, 4.8], [1.2, 8.6], [3.2, 10], [5.3, 9.0], [6.0, 5.2], [5.3, 1.5], [3.4, 0.4]]] },
  P: { w: 5.8, s: [[[0.9, 0.4], [0.8, 10]], [[0.9, 0.5], [4.2, 0.6], [5.3, 2.3], [4.8, 4.8], [3.5, 5.5], [0.9, 5.5]]] },
  Q: { w: 6.8, s: [[[3.4, 0.4], [1.4, 1.4], [0.6, 4.8], [1.2, 8.6], [3.2, 10], [5.3, 9.0], [6.0, 5.2], [5.3, 1.5], [3.4, 0.4]], [[4.0, 7.6], [6.3, 10.6]]] },
  R: { w: 6.0, s: [[[0.9, 0.4], [0.8, 10]], [[0.9, 0.5], [4.2, 0.6], [5.3, 2.3], [4.7, 4.7], [3.2, 5.3], [0.9, 5.3]], [[3.0, 5.4], [5.6, 10]]] },
  S: { w: 5.8, s: [[[5.1, 1.8], [3.8, 0.4], [1.7, 0.7], [0.8, 2.4], [1.5, 4.4], [4.5, 5.6], [5.3, 7.6], [4.1, 9.7], [1.7, 9.9], [0.6, 8.5]]] },
  T: { w: 6.0, s: [[[0.3, 0.6], [5.7, 0.4]], [[3.0, 0.5], [2.9, 10]]] },
  U: { w: 6.2, s: [[[0.9, 0.5], [0.9, 7.4], [2.0, 9.7], [4.2, 9.8], [5.3, 7.6], [5.4, 0.5]]] },
  V: { w: 6.0, s: [[[0.5, 0.5], [3.0, 10], [5.5, 0.5]]] },
  W: { w: 8.0, s: [[[0.4, 0.5], [2.0, 10], [4.0, 3.8], [6.0, 10], [7.6, 0.5]]] },
  X: { w: 5.8, s: [[[0.6, 0.5], [5.2, 10]], [[5.2, 0.5], [0.6, 10]]] },
  Y: { w: 6.0, s: [[[0.5, 0.5], [3.0, 5.2], [5.5, 0.5]], [[3.0, 5.2], [2.9, 10]]] },
  Z: { w: 5.8, s: [[[0.6, 0.6], [5.2, 0.5], [0.7, 9.9], [5.3, 9.8]]] },
  a: { w: 5.2, s: [[[4.4, 5.2], [3.3, 4.1], [1.5, 4.5], [0.6, 6.8], [1.1, 9.4], [2.8, 9.9], [4.3, 8.4]], [[4.4, 4.3], [4.4, 9.4], [5.0, 10]]] },
  b: { w: 5.4, s: [[[0.9, 0.2], [0.8, 10]], [[0.9, 6.0], [2.3, 4.2], [4.1, 4.5], [4.9, 6.8], [4.3, 9.4], [2.5, 10], [0.9, 8.8]]] },
  c: { w: 4.8, s: [[[4.4, 5.2], [3.2, 4.1], [1.5, 4.5], [0.6, 6.8], [1.1, 9.4], [2.9, 10], [4.4, 9.0]]] },
  d: { w: 5.4, s: [[[4.5, 5.4], [3.2, 4.1], [1.5, 4.5], [0.6, 6.9], [1.2, 9.5], [2.9, 10], [4.5, 8.5]], [[4.6, 0.2], [4.5, 9.5], [5.0, 10]]] },
  e: { w: 5.0, s: [[[0.8, 7.0], [4.5, 6.6], [4.4, 5.0], [3.0, 4.0], [1.4, 4.6], [0.6, 7.0], [1.3, 9.5], [3.2, 10], [4.6, 9.0]]] },
  f: { w: 4.2, s: [[[3.9, 1.0], [2.8, 0.2], [1.8, 1.2], [1.6, 10]], [[0.4, 4.5], [3.6, 4.3]]] },
  g: { w: 5.4, s: [[[4.5, 5.2], [3.3, 4.1], [1.5, 4.5], [0.6, 6.8], [1.2, 9.4], [2.9, 9.9], [4.4, 8.3]], [[4.6, 4.2], [4.4, 11.4], [3.3, 13.1], [1.5, 13.0], [0.7, 11.8]]] },
  h: { w: 5.4, s: [[[0.9, 0.2], [0.8, 10]], [[0.9, 6.3], [2.1, 4.3], [3.9, 4.4], [4.6, 6.0], [4.6, 10]]] },
  i: { w: 2.5, s: [[[1.3, 4.3], [1.2, 10]], [[1.3, 1.6], [1.4, 2.2]]] },
  j: { w: 3.4, s: [[[2.2, 4.3], [2.0, 11.4], [1.2, 13.0], [0.3, 12.4]], [[2.2, 1.6], [2.3, 2.2]]] },
  k: { w: 5.0, s: [[[0.9, 0.2], [0.8, 10]], [[4.5, 4.2], [1.0, 7.1], [4.7, 10]]] },
  l: { w: 2.5, s: [[[1.3, 0.2], [1.2, 9.4], [1.9, 10]]] },
  m: { w: 7.4, s: [[[0.8, 4.2], [0.8, 10]], [[0.9, 5.8], [2.0, 4.2], [3.4, 4.5], [3.8, 6.2], [3.8, 10]], [[3.9, 5.8], [5.0, 4.2], [6.3, 4.5], [6.7, 6.2], [6.7, 10]]] },
  n: { w: 5.4, s: [[[0.8, 4.2], [0.8, 10]], [[0.9, 6.0], [2.1, 4.2], [3.9, 4.4], [4.6, 6.0], [4.6, 10]]] },
  o: { w: 5.2, s: [[[2.7, 4.1], [1.1, 4.9], [0.6, 7.2], [1.3, 9.5], [2.9, 10], [4.4, 9.1], [4.7, 6.8], [4.1, 4.6], [2.7, 4.1]]] },
  p: { w: 5.4, s: [[[0.9, 4.2], [0.8, 13.2]], [[0.9, 5.8], [2.2, 4.2], [4.0, 4.5], [4.8, 6.8], [4.2, 9.4], [2.4, 10], [0.9, 8.8]]] },
  q: { w: 5.4, s: [[[4.5, 5.3], [3.3, 4.1], [1.5, 4.5], [0.6, 6.8], [1.2, 9.4], [2.9, 10], [4.5, 8.5]], [[4.6, 4.2], [4.5, 13.2]]] },
  r: { w: 4.1, s: [[[0.9, 4.2], [0.8, 10]], [[0.9, 6.4], [1.9, 4.5], [3.5, 4.3], [3.9, 4.8]]] },
  s: { w: 4.6, s: [[[4.0, 5.1], [2.9, 4.1], [1.3, 4.4], [0.8, 5.7], [1.7, 6.8], [3.6, 7.4], [4.1, 8.7], [3.0, 9.9], [1.2, 9.9], [0.5, 8.9]]] },
  t: { w: 4.1, s: [[[1.8, 1.3], [1.7, 8.8], [2.4, 10], [3.6, 9.7]], [[0.4, 4.4], [3.5, 4.2]]] },
  u: { w: 5.3, s: [[[0.8, 4.3], [0.8, 8.2], [1.8, 9.9], [3.4, 9.7], [4.4, 8.0]], [[4.5, 4.3], [4.5, 9.5], [5.0, 10]]] },
  v: { w: 5.0, s: [[[0.5, 4.3], [2.5, 10], [4.6, 4.3]]] },
  w: { w: 7.0, s: [[[0.4, 4.3], [1.8, 10], [3.5, 5.4], [5.2, 10], [6.6, 4.3]]] },
  x: { w: 4.8, s: [[[0.6, 4.3], [4.3, 10]], [[4.3, 4.3], [0.6, 10]]] },
  y: { w: 5.2, s: [[[0.6, 4.3], [2.5, 9.8]], [[4.6, 4.3], [2.4, 10.2], [1.4, 12.8], [0.4, 13.0]]] },
  z: { w: 4.8, s: [[[0.6, 4.4], [4.3, 4.3], [0.6, 9.9], [4.4, 9.8]]] },
  0: { w: 5.8, s: [[[3.0, 0.5], [1.2, 1.9], [0.7, 5.4], [1.4, 9.0], [3.0, 10], [4.7, 8.8], [5.2, 5.0], [4.5, 1.6], [3.0, 0.5]]] },
  1: { w: 4.0, s: [[[0.8, 2.2], [2.2, 0.5], [2.1, 10]], [[0.7, 10], [3.6, 9.9]]] },
  2: { w: 5.6, s: [[[0.8, 2.3], [2.0, 0.6], [4.0, 0.7], [4.9, 2.4], [4.2, 4.8], [0.7, 9.9], [5.1, 9.8]]] },
  3: { w: 5.4, s: [[[0.9, 1.7], [2.3, 0.5], [4.2, 0.9], [4.7, 2.8], [3.6, 4.7], [2.2, 5.0], [4.0, 5.5], [4.9, 7.6], [3.8, 9.8], [1.7, 9.9], [0.7, 8.7]]] },
  4: { w: 5.8, s: [[[4.2, 10], [4.3, 0.5], [0.6, 6.7], [5.4, 6.6]]] },
  5: { w: 5.6, s: [[[4.8, 0.6], [1.2, 0.7], [1.0, 4.8], [3.1, 4.2], [4.8, 5.5], [4.9, 8.1], [3.4, 9.9], [1.4, 9.8], [0.6, 8.6]]] },
  6: { w: 5.6, s: [[[4.5, 1.2], [2.9, 0.4], [1.3, 2.2], [0.7, 6.2], [1.4, 9.4], [3.2, 10], [4.8, 8.7], [4.8, 6.2], [3.3, 4.9], [1.4, 5.3], [0.7, 6.8]]] },
  7: { w: 5.4, s: [[[0.6, 0.6], [5.0, 0.5], [2.1, 10]]] },
  8: { w: 5.6, s: [[[2.9, 4.9], [1.3, 3.8], [1.1, 1.8], [2.6, 0.4], [4.4, 1.4], [4.3, 3.6], [2.9, 4.9], [1.1, 6.2], [0.8, 8.5], [2.6, 10], [4.6, 9.0], [4.8, 6.7], [2.9, 4.9]]] },
  9: { w: 5.6, s: [[[4.8, 3.8], [3.8, 5.3], [1.9, 5.2], [0.8, 3.4], [1.4, 1.1], [3.2, 0.4], [4.7, 1.8], [4.9, 5.6], [4.0, 9.0], [2.4, 10], [1.1, 9.4]]] },
  "-": { w: 4.4, s: [[[0.7, 5.8], [3.7, 5.6]]] },
  "/": { w: 4.6, s: [[[4.0, 0.6], [0.6, 10.4]]] },
  "+": { w: 5.2, s: [[[0.6, 5.8], [4.6, 5.6]], [[2.6, 3.4], [2.5, 8.2]]] },
  ":": { w: 2.6, s: [[[1.3, 4.6], [1.4, 5.2]], [[1.3, 9.0], [1.4, 9.6]]] },
  ".": { w: 2.4, s: [[[1.2, 9.2], [1.3, 9.8]]] },
  ",": { w: 2.8, s: [[[1.5, 9.0], [1.2, 10.7], [0.6, 11.7]]] },
  "|": { w: 3.0, s: [[[1.5, 0.3], [1.4, 10.8]]] },
  "&": { w: 6.2, s: [[[5.5, 6.4], [3.4, 9.6], [1.5, 9.8], [0.6, 8.2], [1.4, 6.0], [4.0, 3.8], [4.3, 1.6], [3.1, 0.5], [1.8, 1.3], [1.9, 3.4], [4.0, 7.6], [5.6, 9.9]]] },
  " ": { w: 3.5, s: [] },
}

function drawHandStroke(ctx, pts, color, haloColor, width) {
  if (pts.length < 2) return
  const trace = () => {
    ctx.beginPath()
    ctx.moveTo(pts[0][0], pts[0][1])
    if (pts.length === 2) {
      ctx.lineTo(pts[1][0], pts[1][1])
    } else {
      for (let i = 1; i < pts.length - 1; i++) {
        const mx = (pts[i][0] + pts[i + 1][0]) * 0.5
        const my = (pts[i][1] + pts[i + 1][1]) * 0.5
        ctx.quadraticCurveTo(pts[i][0], pts[i][1], mx, my)
      }
      const last = pts[pts.length - 1]
      ctx.lineTo(last[0], last[1])
    }
    ctx.stroke()
  }
  ctx.lineCap = "round"
  ctx.lineJoin = "round"
  // Subtle ink bleed into paper fibers beneath the crisp ballpoint stroke.
  ctx.strokeStyle = haloColor
  ctx.lineWidth = width * 1.48
  trace()
  ctx.strokeStyle = color
  ctx.lineWidth = width
  trace()
}

function drawHandText(ctx, text, startX, startY, scale, color, haloColor, width, seedInit = 1996) {
  let seed = seedInit
  const rand = () => {
    seed = (seed * 1664525 + 1013904223) >>> 0
    return ((seed >>> 16) / 65536) - 0.5
  }
  const slant = -0.145
  let cursorX = startX
  for (let c = 0; c < text.length; c++) {
    const ch = text[c]
    const glyph = HAND_GLYPHS[ch] || HAND_GLYPHS[" "]
    const baseY = startY + rand() * scale * 0.42
    const charTilt = rand() * 0.045
    const cosT = Math.cos(charTilt)
    const sinT = Math.sin(charTilt)

    for (const stroke of glyph.s) {
      const mapped = stroke.map(([gx, gy]) => {
        const jx = gx + rand() * 0.24
        const jy = gy + rand() * 0.24
        // Apply right-leaning handwritten slant around baseline (y=10) plus subtle character tilt.
        const sx = jx + (10 - jy) * (-slant)
        const rx = sx * cosT - jy * sinT
        const ry = sx * sinT + jy * cosT
        return [cursorX + rx * scale, baseY + ry * scale]
      })
      drawHandStroke(ctx, mapped, color, haloColor, width)
    }
    cursorX += (glyph.w + 1.15 + rand() * 0.35) * scale
  }
  return cursorX
}

function createStickyNoteTexture() {
  return makeCanvasTexture(960, 840, (ctx, w, h) => {
    // Classic pale-yellow Post-it paper base with slightly deeper adhesive band along the top.
    const paperGrad = ctx.createLinearGradient(0, 0, 0, h)
    paperGrad.addColorStop(0, "#f2e06b")
    paperGrad.addColorStop(0.15, "#f7e87d")
    paperGrad.addColorStop(0.22, "#fcf19c")
    paperGrad.addColorStop(0.84, "#f9eb8b")
    paperGrad.addColorStop(1, "#f2df74")
    ctx.fillStyle = paperGrad
    ctx.fillRect(0, 0, w, h)

    // Subtle paper fiber grain so close-up view looks tactile rather than flat vector color.
    let seed = 19960912
    ctx.fillStyle = "rgba(120, 96, 20, 0.048)"
    for (let i = 0; i < 1800; i++) {
      seed = (seed * 1664525 + 1013904223) >>> 0
      const px = (seed >>> 16) % w
      seed = (seed * 1664525 + 1013904223) >>> 0
      const py = (seed >>> 16) % h
      ctx.fillRect(px, py, 3, 2)
    }

    // Subtle top adhesive strip crease.
    ctx.fillStyle = "rgba(155, 130, 32, 0.16)"
    ctx.fillRect(0, 140, w, 3)

    const blueInk = "#1a2b8f"
    const blueHalo = "rgba(26, 43, 143, 0.22)"
    const darkInk = "#1e2230"
    const darkHalo = "rgba(30, 34, 48, 0.20)"

    // Handwritten felt-pen header with slight organic angle and wobbly double underline.
    ctx.save()
    ctx.translate(48, 42)
    ctx.rotate(-0.012)
    drawHandText(ctx, "Operator Notes", 0, 0, 5.1, blueInk, blueHalo, 5.4, 7001)
    drawHandStroke(
      ctx,
      [[-4, 62], [130, 58], [290, 61], [470, 59], [575, 63]],
      blueInk,
      blueHalo,
      4.4
    )
    drawHandStroke(
      ctx,
      [[8, 72], [175, 70], [380, 73], [545, 70]],
      blueInk,
      blueHalo,
      2.6
    )
    ctx.restore()

    // Casual circled CRT-96 corner doodle.
    ctx.save()
    ctx.translate(715, 50)
    ctx.rotate(0.025)
    drawHandText(ctx, "CRT-96", 14, 10, 3.0, blueInk, blueHalo, 3.6, 7096)
    drawHandStroke(
      ctx,
      [[6, 8], [76, -2], [164, 4], [186, 24], [168, 48], [84, 52], [10, 44], [-4, 24], [12, 6]],
      blueInk,
      blueHalo,
      2.8
    )
    ctx.restore()

    // Handwritten shortcut entries with hand-drawn arrows and natural slight line angles.
    const entries = [
      ["Screen", "click glass to type"],
      ["Fly", "unfocus, WASD / arrows"],
      ["Up/Dn", "E / Q or Space / Shift"],
      ["Orbit", "drag bezel or Orbit"],
      ["Hist", "Up arrow or Ctrl+R"],
      ["Keys", "RST & PWR on chin"],
      ["Views", "hover top edge"],
    ]

    const lineTilts = [-0.007, 0.005, -0.004, 0.006, -0.006, 0.004, -0.005]
    let y = 178
    entries.forEach(([key, desc], idx) => {
      ctx.save()
      ctx.translate(46, y)
      ctx.rotate(lineTilts[idx])
      drawHandText(ctx, key, 0, 0, 3.45, blueInk, blueHalo, 3.9, 8100 + idx * 97)
      // Hand-drawn ink arrow.
      drawHandStroke(ctx, [[174, 21], [194, 20], [216, 21]], blueInk, blueHalo, 3.0)
      drawHandStroke(ctx, [[206, 13], [218, 21], [205, 29]], blueInk, blueHalo, 3.0)
      drawHandText(ctx, desc, 236, 0, 3.35, darkInk, darkHalo, 3.4, 9200 + idx * 131)
      ctx.restore()
      y += 80
    })

    // Bottom scribbled tip with a crisp hand-drawn star doodle.
    ctx.save()
    ctx.translate(52, h - 78)
    ctx.rotate(-0.009)
    const starPts = [[16, 2], [24, 30], [2, 13], [30, 12], [7, 30], [16, 2]]
    for (let i = 0; i < starPts.length - 1; i++) {
      drawHandStroke(ctx, [starPts[i], starPts[i + 1]], blueInk, blueHalo, 2.5)
    }
    drawHandText(ctx, "try: help | cat hello.sh", 46, 0, 3.15, blueInk, blueHalo, 3.5, 9912)
    ctx.restore()
  })
}

function createStickyNoteGeometry(width, height) {
  const geo = new THREE.PlaneGeometry(width, height, 14, 18)
  const pos = geo.attributes.position
  const uv = geo.attributes.uv
  for (let i = 0; i < pos.count; i++) {
    const u = uv.getX(i)
    const v = uv.getY(i)
    // Keep top 24% flat on the bezel adhesive strip; curl the lower 76% gently outward.
    const free = Math.max(0, (0.76 - v) / 0.76)
    const curlZ = 0.068 * Math.pow(free, 2.05) + 0.028 * u * Math.pow(free, 2.35)
    pos.setZ(i, curlZ)
  }
  geo.computeVertexNormals()
  return geo
}

function createStickyShadowTexture() {
  return makeCanvasTexture(256, 256, (ctx, w, h) => {
    ctx.clearRect(0, 0, w, h)
    const grad = ctx.createLinearGradient(0, 0, 0, h)
    grad.addColorStop(0, "rgba(6, 8, 16, 0.12)")
    grad.addColorStop(0.35, "rgba(6, 8, 16, 0.28)")
    grad.addColorStop(1, "rgba(6, 8, 16, 0.56)")
    ctx.fillStyle = grad
    ctx.filter = "blur(10px)"
    ctx.fillRect(22, 18, w - 44, h - 30)
  })
}

function createButtonLegendTexture() {
  return makeCanvasTexture(512, 80, (ctx, w, h) => {
    ctx.clearRect(0, 0, w, h)
    ctx.fillStyle = "#cfd6f5"
    ctx.font = '700 30px "Geist Mono", monospace'
    ctx.textAlign = "center"
    ctx.fillText("RST", 144, 52)
    ctx.fillText("PWR", 368, 52)
  })
}

function createPlasticMaps(baseHex, minRough = 0.46, maxRough = 0.68) {
  const base = new THREE.Color(baseHex)
  const br = Math.round(base.r * 255)
  const bg = Math.round(base.g * 255)
  const bb = Math.round(base.b * 255)
  const size = 256

  const colorCanvas = document.createElement("canvas")
  colorCanvas.width = size
  colorCanvas.height = size
  const colorCtx = colorCanvas.getContext("2d")
  const colorImg = colorCtx.createImageData(size, size)

  const roughCanvas = document.createElement("canvas")
  roughCanvas.width = size
  roughCanvas.height = size
  const roughCtx = roughCanvas.getContext("2d")
  const roughImg = roughCtx.createImageData(size, size)

  let seed = (br << 16) ^ (bg << 8) ^ bb ^ 961996
  for (let i = 0; i < colorImg.data.length; i += 4) {
    seed = (seed * 1664525 + 1013904223) >>> 0
    const n1 = (seed >>> 24) / 255
    seed = (seed * 1664525 + 1013904223) >>> 0
    const n2 = (seed >>> 24) / 255
    const delta = Math.round((n1 - 0.5) * 11)
    colorImg.data[i] = Math.max(0, Math.min(255, br + delta))
    colorImg.data[i + 1] = Math.max(0, Math.min(255, bg + delta))
    colorImg.data[i + 2] = Math.max(0, Math.min(255, bb + delta))
    colorImg.data[i + 3] = 255

    const rVal = Math.round((minRough + (maxRough - minRough) * (0.65 * n1 + 0.35 * n2)) * 255)
    roughImg.data[i] = rVal
    roughImg.data[i + 1] = rVal
    roughImg.data[i + 2] = rVal
    roughImg.data[i + 3] = 255
  }

  colorCtx.putImageData(colorImg, 0, 0)
  roughCtx.putImageData(roughImg, 0, 0)

  const map = new THREE.CanvasTexture(colorCanvas)
  map.colorSpace = THREE.SRGBColorSpace
  map.wrapS = THREE.RepeatWrapping
  map.wrapT = THREE.RepeatWrapping
  map.repeat.set(5, 5)
  map.anisotropy = 4

  const roughnessMap = new THREE.CanvasTexture(roughCanvas)
  roughnessMap.colorSpace = THREE.NoColorSpace
  roughnessMap.wrapS = THREE.RepeatWrapping
  roughnessMap.wrapT = THREE.RepeatWrapping
  roughnessMap.repeat.set(5, 5)
  roughnessMap.anisotropy = 4

  return { map, roughnessMap }
}

function createBrushedMetalRoughness() {
  const canvas = document.createElement("canvas")
  canvas.width = 256
  canvas.height = 256
  const ctx = canvas.getContext("2d")
  let seed = 4201996
  for (let y = 0; y < 256; y++) {
    seed = (seed * 1664525 + 1013904223) >>> 0
    const streak = 96 + ((seed >>> 24) % 58)
    ctx.fillStyle = `rgb(${streak},${streak},${streak})`
    ctx.fillRect(0, y, 256, 1)
  }
  const tex = new THREE.CanvasTexture(canvas)
  tex.colorSpace = THREE.NoColorSpace
  tex.wrapS = THREE.RepeatWrapping
  tex.wrapT = THREE.RepeatWrapping
  return tex
}

function createGlowHaloTexture() {
  return makeCanvasTexture(512, 512, (ctx, w, h) => {
    const grad = ctx.createRadialGradient(w / 2, h / 2, 10, w / 2, h / 2, w / 2)
    grad.addColorStop(0, "rgba(130, 166, 255, 0.72)")
    grad.addColorStop(0.35, "rgba(72, 104, 240, 0.28)")
    grad.addColorStop(0.7, "rgba(28, 44, 148, 0.08)")
    grad.addColorStop(1, "rgba(6, 9, 24, 0)")
    ctx.fillStyle = grad
    ctx.fillRect(0, 0, w, h)
  })
}

function createSoftDotTexture() {
  return makeCanvasTexture(64, 64, (ctx, w, h) => {
    const grad = ctx.createRadialGradient(w / 2, h / 2, 0, w / 2, h / 2, w / 2)
    grad.addColorStop(0, "rgba(210, 226, 255, 1)")
    grad.addColorStop(0.35, "rgba(138, 174, 255, 0.55)")
    grad.addColorStop(1, "rgba(80, 110, 255, 0)")
    ctx.fillStyle = grad
    ctx.fillRect(0, 0, w, h)
  })
}

function createContactShadowTexture() {
  return makeCanvasTexture(512, 512, (ctx, w, h) => {
    ctx.clearRect(0, 0, w, h)
    // Soft grounded contact shadow beneath the swivel pedestal base (transparent alpha outer edge).
    ctx.save()
    ctx.translate(w / 2, h / 2)
    ctx.scale(1.18, 0.96)
    const g1 = ctx.createRadialGradient(0, 0, 26, 0, 0, 178)
    g1.addColorStop(0, "rgba(1, 2, 6, 0.94)")
    g1.addColorStop(0.42, "rgba(1, 2, 6, 0.72)")
    g1.addColorStop(0.74, "rgba(1, 2, 6, 0.24)")
    g1.addColorStop(1, "rgba(1, 2, 6, 0)")
    ctx.fillStyle = g1
    ctx.beginPath()
    ctx.arc(0, 0, 178, 0, Math.PI * 2)
    ctx.fill()
    ctx.restore()
  })
}

function createIoLegendTexture() {
  return makeCanvasTexture(640, 96, (ctx, w, h) => {
    ctx.clearRect(0, 0, w, h)
    ctx.fillStyle = "#aeb6d6"
    ctx.font = '600 22px "Geist Mono", monospace'
    ctx.textAlign = "center"
    ctx.fillText("VGA VIDEO IN", 172, 56)
    ctx.fillText("AC IN 100-240V", 476, 56)
  })
}

function createDeskMaps(anisotropy = 8) {
  const size = 512
  const heights = new Float32Array(size * size)

  const colorCanvas = document.createElement("canvas")
  colorCanvas.width = size
  colorCanvas.height = size
  const colorCtx = colorCanvas.getContext("2d")
  const colorImg = colorCtx.createImageData(size, size)

  const roughCanvas = document.createElement("canvas")
  roughCanvas.width = size
  roughCanvas.height = size
  const roughCtx = roughCanvas.getContext("2d")
  const roughImg = roughCtx.createImageData(size, size)

  const normalCanvas = document.createElement("canvas")
  normalCanvas.width = size
  normalCanvas.height = size
  const normalCtx = normalCanvas.getContext("2d")
  const normalImg = normalCtx.createImageData(size, size)

  // Fine satin dark-slate / brushed-laminate micro-grain (tileable, zero large sine-wave ridges).
  const rowStreak = new Float32Array(size)
  let seed = 19960420
  for (let y = 0; y < size; y++) {
    seed = (seed * 1664525 + 1013904223) >>> 0
    rowStreak[y] = (seed >>> 24) / 255
  }
  // Smooth streaks softly across adjacent rows for realistic fine brushed desk texture.
  const smoothRow = new Float32Array(size)
  for (let y = 0; y < size; y++) {
    const ym = (y - 1 + size) % size
    const yp = (y + 1) % size
    smoothRow[y] = 0.25 * rowStreak[ym] + 0.5 * rowStreak[y] + 0.25 * rowStreak[yp]
  }

  for (let y = 0; y < size; y++) {
    const streak = smoothRow[y]
    for (let x = 0; x < size; x++) {
      seed = (seed * 1664525 + 1013904223) >>> 0
      const micro = (seed >>> 24) / 255
      const fiber = 0.5 + 0.5 * Math.sin(x * 0.049 + streak * 4.0)
      const h = 0.52 * streak + 0.22 * fiber + 0.26 * micro
      heights[y * size + x] = h

      const idx = (y * size + x) * 4
      const shade = 0.86 + h * 0.28
      // Deep studio charcoal-slate desktop surface (#12151f base).
      colorImg.data[idx] = Math.round(17 * shade)
      colorImg.data[idx + 1] = Math.round(19 * shade)
      colorImg.data[idx + 2] = Math.round(27 * shade)
      colorImg.data[idx + 3] = 255

      // Satin desk finish (roughness 0.26–0.46) catches crisp yet soft CRT screen reflections.
      const roughVal = 0.26 + (1 - streak) * 0.13 + micro * 0.07
      const rByte = Math.round(THREE.MathUtils.clamp(roughVal, 0, 1) * 255)
      roughImg.data[idx] = rByte
      roughImg.data[idx + 1] = rByte
      roughImg.data[idx + 2] = rByte
      roughImg.data[idx + 3] = 255
    }
  }

  // Tileable central-difference normal map with delicate micro-grain relief.
  const strength = 0.85
  for (let y = 0; y < size; y++) {
    const ym = (y - 1 + size) % size
    const yp = (y + 1) % size
    for (let x = 0; x < size; x++) {
      const xm = (x - 1 + size) % size
      const xp = (x + 1) % size
      const dX = (heights[y * size + xp] - heights[y * size + xm]) * strength
      const dY = (heights[yp * size + x] - heights[ym * size + x]) * strength
      const invLen = 1 / Math.hypot(-dX, -dY, 1)
      const idx = (y * size + x) * 4
      normalImg.data[idx] = Math.round(((-dX * invLen) * 0.5 + 0.5) * 255)
      normalImg.data[idx + 1] = Math.round(((-dY * invLen) * 0.5 + 0.5) * 255)
      normalImg.data[idx + 2] = Math.round(((invLen) * 0.5 + 0.5) * 255)
      normalImg.data[idx + 3] = 255
    }
  }

  colorCtx.putImageData(colorImg, 0, 0)
  roughCtx.putImageData(roughImg, 0, 0)
  normalCtx.putImageData(normalImg, 0, 0)

  const configure = (canvas, colorSpace) => {
    const tex = new THREE.CanvasTexture(canvas)
    tex.colorSpace = colorSpace
    tex.wrapS = THREE.RepeatWrapping
    tex.wrapT = THREE.RepeatWrapping
    tex.repeat.set(9, 9)
    tex.anisotropy = anisotropy
    return tex
  }

  return {
    map: configure(colorCanvas, THREE.SRGBColorSpace),
    roughnessMap: configure(roughCanvas, THREE.NoColorSpace),
    normalMap: configure(normalCanvas, THREE.NoColorSpace),
  }
}

class DeskClampedCurve extends THREE.Curve {
  constructor(points, minY, smoothness = 0.035) {
    super()
    this.base = new THREE.CatmullRomCurve3(points, false, "centripetal")
    this.minY = minY
    this.smoothness = smoothness
  }

  getPoint(t, optionalTarget = new THREE.Vector3()) {
    this.base.getPoint(t, optionalTarget)
    const d = optionalTarget.y - this.minY
    // Smooth max stays strictly above minY with C-infinity tangents so TubeGeometry never kinks or clips.
    optionalTarget.y = this.minY + 0.5 * (d + Math.hypot(d, this.smoothness))
    return optionalTarget
  }
}

function createCableFadeMaterial(baseMaterial) {
  const mat = baseMaterial.clone()
  mat.transparent = true
  mat.depthWrite = true
  mat.onBeforeCompile = shader => {
    shader.vertexShader = shader.vertexShader
      .replace("#include <common>", "#include <common>\nvarying vec2 vCableWorldXZ;")
      .replace(
        "#include <begin_vertex>",
        "#include <begin_vertex>\nvec4 cableWp = modelMatrix * vec4(transformed, 1.0);\nvCableWorldXZ = cableWp.xz;"
      )
    shader.fragmentShader = shader.fragmentShader
      .replace("#include <common>", "#include <common>\nvarying vec2 vCableWorldXZ;")
      .replace(
        "#include <dithering_fragment>",
        `#include <dithering_fragment>
        float cableDist = length(vCableWorldXZ) / ${U.toFixed(1)};
        float cableFade = 1.0 - smoothstep(5.8, 14.5, cableDist);
        gl_FragColor.rgb *= cableFade;
        gl_FragColor.a *= cableFade;`
      )
  }
  return mat
}

function createDeskVignetteMaterial(maps) {
  const mat = new THREE.MeshStandardMaterial({
    map: maps.map,
    roughnessMap: maps.roughnessMap,
    normalMap: maps.normalMap,
    normalScale: new THREE.Vector2(0.08, 0.08),
    roughness: 1.0,
    metalness: 0.08,
    envMapIntensity: 0.78,
    transparent: true,
    depthWrite: true,
  })
  // Dissolve the outer desk perimeter smoothly into the dark room so no horizon edge ever appears.
  mat.onBeforeCompile = shader => {
    shader.vertexShader = shader.vertexShader
      .replace("#include <common>", "#include <common>\nvarying vec2 vDeskWorldXZ;")
      .replace(
        "#include <begin_vertex>",
        "#include <begin_vertex>\nvec4 deskWp = modelMatrix * vec4(transformed, 1.0);\nvDeskWorldXZ = deskWp.xz;"
      )
    shader.fragmentShader = shader.fragmentShader
      .replace("#include <common>", "#include <common>\nvarying vec2 vDeskWorldXZ;")
      .replace(
        "#include <dithering_fragment>",
        `#include <dithering_fragment>
        float deskDist = length(vDeskWorldXZ) / ${U.toFixed(1)};
        float deskFade = 1.0 - smoothstep(5.8, 14.5, deskDist);
        gl_FragColor.rgb *= deskFade;
        gl_FragColor.a *= deskFade;`
      )
  }
  return mat
}

function createDarkRoomEnvironment(renderer) {
  const pmrem = new THREE.PMREMGenerator(renderer)
  pmrem.compileEquirectangularShader()

  const envScene = new THREE.Scene()
  envScene.background = new THREE.Color(0x03050c)

  const disposables = []
  const addCard = (w, h, pos, target, r, g, b) => {
    const geo = new THREE.PlaneGeometry(w, h)
    const mat = new THREE.MeshBasicMaterial({ side: THREE.DoubleSide })
    mat.color.setRGB(r, g, b)
    const mesh = new THREE.Mesh(geo, mat)
    mesh.position.set(...pos)
    mesh.lookAt(...target)
    envScene.add(mesh)
    disposables.push(geo, mat)
  }

  // Dark room enclosure so ambient reflections carry deep navy-charcoal tonal falloff.
  const roomGeo = new THREE.BoxGeometry(36, 22, 36)
  const roomMat = new THREE.MeshBasicMaterial({ color: 0x050814, side: THREE.BackSide })
  envScene.add(new THREE.Mesh(roomGeo, roomMat))
  disposables.push(roomGeo, roomMat)

  // Front CRT phosphor bounce reflection card (+Z) for bezel chamfers and inner glass gasket.
  addCard(13, 8.5, [0, 1.4, 15], [0, 0, 0], 0.72, 1.25, 3.25)
  // High cool-slate overhead studio softbox for crisp bevel rim highlights across the top housing.
  addCard(16, 10, [-6.5, 10.6, -2.5], [0, 0, 0], 1.45, 1.75, 2.55)
  // Distant warm tungsten practical accent off right-rear for subtle warm/cool photographic contrast.
  addCard(8.5, 7.5, [13, 3.6, -10], [0, 0, 0], 1.65, 1.04, 0.56)
  // Subtle blue desk bounce from below to lift the chin underside softly.
  addCard(14, 10, [0, -9.8, 4.5], [0, 0, 0], 0.18, 0.28, 0.65)

  const envRT = pmrem.fromScene(envScene, 0.04)
  pmrem.dispose()
  for (const item of disposables) item.dispose()
  return envRT
}

function createVolumetricBeamMaterial() {
  return new THREE.ShaderMaterial({
    transparent: true,
    depthWrite: false,
    blending: THREE.AdditiveBlending,
    side: THREE.DoubleSide,
    uniforms: {
      uColor: { value: new THREE.Color(0x5e88ff) },
      uIntensity: { value: 0.12 },
      uViewFade: { value: 0.0 },
    },
    vertexShader: `
      varying vec2 vUv;
      varying vec3 vNormalDir;
      varying vec3 vViewDir;
      void main() {
        vUv = uv;
        vec4 mvPos = modelViewMatrix * vec4(position, 1.0);
        vNormalDir = normalize(normalMatrix * normal);
        vViewDir = normalize(-mvPos.xyz);
        gl_Position = projectionMatrix * mvPos;
      }
    `,
    fragmentShader: `
      uniform vec3 uColor;
      uniform float uIntensity;
      uniform float uViewFade;
      varying vec2 vUv;
      varying vec3 vNormalDir;
      varying vec3 vViewDir;
      void main() {
        // vUv.y goes 0 at the screen glass and 1 at the far end of the light cone.
        float distFade = pow(1.0 - vUv.y, 1.9) * smoothstep(0.0, 0.09, vUv.y);
        float edgeSoft = pow(abs(dot(normalize(vNormalDir), normalize(vViewDir))), 1.35);
        float alpha = distFade * edgeSoft * uIntensity * uViewFade;
        gl_FragColor = vec4(uColor * alpha, alpha);
      }
    `,
  })
}

// ---------------------------------------------------------------------------
// 3. Procedural geometry helpers
// ---------------------------------------------------------------------------

function createRoundedRectShape(width, height, radius) {
  const s = new THREE.Shape()
  const x = -width / 2
  const y = -height / 2
  s.moveTo(x + radius, y)
  s.lineTo(x + width - radius, y)
  s.quadraticCurveTo(x + width, y, x + width, y + radius)
  s.lineTo(x + width, y + height - radius)
  s.quadraticCurveTo(x + width, y + height, x + width - radius, y + height)
  s.lineTo(x + radius, y + height)
  s.quadraticCurveTo(x, y + height, x, y + height - radius)
  s.lineTo(x, y + radius)
  s.quadraticCurveTo(x, y, x + radius, y)
  return s
}

// Builds a rectangular frustum along the Z axis (front face at +depth/2, rear face at -depth/2).
function createTaperedHousing(frontW, frontH, backW, backH, depth) {
  const fhw = frontW / 2
  const fhh = frontH / 2
  const bhw = backW / 2
  const bhh = backH / 2
  const hz = depth / 2

  const vertices = new Float32Array([
    -fhw, -fhh,  hz, // 0 front bottom-left
     fhw, -fhh,  hz, // 1 front bottom-right
     fhw,  fhh,  hz, // 2 front top-right
    -fhw,  fhh,  hz, // 3 front top-left
    -bhw, -bhh, -hz, // 4 back bottom-left
     bhw, -bhh, -hz, // 5 back bottom-right
     bhw,  bhh, -hz, // 6 back top-right
    -bhw,  bhh, -hz, // 7 back top-left
  ])

  const indices = [
    0, 1, 2, 0, 2, 3, // front
    5, 4, 7, 5, 7, 6, // back
    4, 0, 3, 4, 3, 7, // left
    1, 5, 6, 1, 6, 2, // right
    3, 2, 6, 3, 6, 7, // top
    4, 5, 1, 4, 1, 0, // bottom
  ]

  const geo = new THREE.BufferGeometry()
  geo.setAttribute("position", new THREE.BufferAttribute(vertices, 3))
  geo.setIndex(indices)
  // Convert to non-indexed first so each tapered wall gets crisp flat face normals.
  const flatGeo = geo.toNonIndexed()
  flatGeo.computeVertexNormals()
  return flatGeo
}

// ---------------------------------------------------------------------------
// 4. Three.js WebGL + CSS3D scene setup
// ---------------------------------------------------------------------------

let glRenderer = null
let cssRenderer = null
let camera = null
let controls = null
let cssScreenSlot = null
let screenAreaLight = null
let screenShadowSpot = null
let volumetricBeamMat = null
let dustMat = null
let haloMaterial = null
let ledMaterial = null
let ledFlareMaterial = null
let ledGlowLight = null
let inspectLight = null
let updateHardwareVisuals = null
const clickableBezelMeshes = []

// Camera transition state
let tween = null
let targetTween = null

function easeOutCubic(t) {
  return 1 - Math.pow(1 - t, 3)
}

function easeInOutQuart(t) {
  return t < 0.5 ? 8 * t * t * t * t : 1 - Math.pow(-2 * t + 2, 4) / 2
}

function startSphericalTween(toPos, toTarget, { duration = null, delayFrames = 0, enableAutoRotate = false } = {}) {
  // Interpolate in spherical coordinates around MONITOR_CENTER so opposite-side transitions circle around the casing.
  const fromSph = new THREE.Spherical().setFromVector3(camera.position.clone().sub(MONITOR_CENTER))
  const toSph = new THREE.Spherical().setFromVector3(toPos.clone().sub(MONITOR_CENTER))
  let dTheta = toSph.theta - fromSph.theta
  while (dTheta > Math.PI) dTheta -= Math.PI * 2
  while (dTheta < -Math.PI) dTheta += Math.PI * 2
  // Use a consistent right-side sweep when starting directly opposite (e.g. Rear specs -> Screen).
  if (Math.abs(Math.abs(dTheta) - Math.PI) < 0.03) dTheta = Math.PI

  const sweepAngle = Math.abs(dTheta)
  const computedDuration =
    duration !== null ? duration : Math.round(620 + (sweepAngle / Math.PI) * 440)
  const clearanceBoost = sweepAngle > 1.15 ? ((sweepAngle - 1.15) / (Math.PI - 1.15)) * 1.15 * U : 0

  tween = {
    startTime: null,
    delayFrames,
    duration: computedDuration,
    easing: computedDuration > 900 ? easeInOutQuart : easeOutCubic,
    enableAutoRotate,
    fromSph,
    toSph,
    dTheta,
    clearanceBoost,
    fromTarget: controls.target.clone(),
    toTarget: toTarget.clone(),
  }
}

function markUserActive(swingBack = true) {
  lastActivityAt = performance.now()
  if (!idleActive) return
  idleActive = false
  idlePointerOrigin = null
  targetTween = null
  if (controls) controls.autoRotate = false

  const saved = idleReturn
  idleReturn = null
  if (!swingBack || !saved || !camera || !controls) return

  activeView = saved.view
  orbitOnlyMode = saved.orbitOnly
  stageEl.classList.toggle("orbit-locked", orbitOnlyMode)
  for (const button of viewButtons) {
    button.setAttribute("aria-pressed", String(button.dataset.view === activeView))
  }
  const preset = CAMERA_PRESETS[activeView]
  hintEl.textContent = preset ? preset.hint : "Camera moved away from the screen. Select Refocus terminal to return."
  refocusBtn.hidden = flatMode || activeView === "screen"

  // Flush residual auto-rotate velocity before swinging smoothly back to the saved pose.
  const prevDamping = controls.enableDamping
  controls.enableDamping = false
  controls.update()
  if (reducedMotion.matches) {
    tween = null
    camera.position.copy(saved.pos)
    controls.target.copy(saved.target)
    controls.update()
  } else {
    startSphericalTween(saved.pos, saved.target)
  }
  controls.enableDamping = prevDamping
  if (activeView === "screen" && powerOn && !flatMode) terminal.focus()
}

function isCameraOffScreenFocus() {
  if (!camera || !controls) return false
  if (activeView !== "screen" || idleActive || controls.autoRotate) return true
  const posDrift = camera.position.distanceTo(CAMERA_PRESETS.screen.pos)
  const targetDrift = controls.target.distanceTo(CAMERA_PRESETS.screen.target)
  return posDrift > 0.45 * U || targetDrift > 0.35 * U
}

function syncRefocusVisibility() {
  if (flatMode || introActive) {
    refocusBtn.hidden = true
    return
  }
  refocusBtn.hidden = !isCameraOffScreenFocus()
}

function startIdleOrbit(now) {
  if (!camera || !controls || flatMode || reducedMotion.matches) return
  idleActive = true
  idlePointerOrigin = null
  idleReturn = {
    pos: camera.position.clone(),
    target: controls.target.clone(),
    view: activeView,
    orbitOnly: orbitOnlyMode,
  }
  orbitOnlyMode = true
  stageEl.classList.add("orbit-locked")
  hintEl.textContent = "Idle orbit active · Move mouse or press a key to return"

  // Recenter orbit pivot smoothly while rotating directly from the current camera position.
  targetTween = {
    startTime: now,
    duration: 900,
    fromTarget: controls.target.clone(),
    toTarget: MONITOR_CENTER.clone(),
  }
  controls.autoRotateSpeed = 1.1
  controls.autoRotate = true
  syncRefocusVisibility()
}

function selectView(name, instant = false, duration = null, delayFrames = 0) {
  const preset = CAMERA_PRESETS[name]
  if (!preset) return
  markUserActive(false)
  targetTween = null
  activeView = name
  orbitOnlyMode = preset.orbitOnly
  stageEl.classList.toggle("orbit-locked", orbitOnlyMode)
  hintEl.textContent = preset.hint

  for (const button of viewButtons) {
    button.setAttribute("aria-pressed", String(button.dataset.view === name))
  }

  if (name === "screen") {
    refocusBtn.hidden = true
  } else if (!flatMode) {
    introActive = false
    blurTerminal()
    refocusBtn.hidden = false
  }

  if (!camera || !controls) return
  controls.autoRotate = false
  const shouldAutoRotate = Boolean(preset.autoRotate && !reducedMotion.matches)

  if (instant || reducedMotion.matches) {
    tween = null
    introActive = false
    camera.position.copy(preset.pos)
    controls.target.copy(preset.target)
    controls.autoRotate = shouldAutoRotate
    controls.autoRotateSpeed = 1.35
    controls.update()
  } else {
    startSphericalTween(preset.pos, preset.target, {
      duration,
      delayFrames,
      enableAutoRotate: shouldAutoRotate,
    })
  }
}

function playIntroSwing() {
  setBarState(true, true)
  if (!camera || !controls || reducedMotion.matches) {
    selectView("screen", true)
    barsIntroDone = true
    updateBarsFromPointer()
    return
  }
  introActive = true
  barsIntroDone = false
  refocusBtn.hidden = true
  camera.position.copy(INTRO_START.pos)
  controls.target.copy(INTRO_START.target)
  controls.update()
  // Wait two animation frames before timing starts so WebGL shader compilation never eats the swing.
  selectView("screen", false, 1750, 2)
}

function init3DScene() {
  try {
    glRenderer = new THREE.WebGLRenderer({ antialias: true, alpha: true, powerPreference: "high-performance" })
  } catch {
    return false
  }

  const glContext = glRenderer.getContext()
  const debugExt = glContext.getExtension("WEBGL_debug_renderer_info")
  const gpuName = [
    glContext.getParameter(glContext.RENDERER),
    debugExt ? glContext.getParameter(debugExt.UNMASKED_RENDERER_WEBGL) : "",
  ].join(" ")
  const isSoftwareGL = /swiftshader|software|llvmpipe/i.test(gpuName)

  glRenderer.setPixelRatio(isSoftwareGL ? 0.65 : Math.min(window.devicePixelRatio, 2))
  glRenderer.setClearColor(0x000000, 0)
  glRenderer.outputColorSpace = THREE.SRGBColorSpace
  glRenderer.toneMapping = THREE.AgXToneMapping
  glRenderer.toneMappingExposure = 1.15
  glRenderer.shadowMap.enabled = true
  glRenderer.shadowMap.type = isSoftwareGL ? THREE.BasicShadowMap : THREE.PCFSoftShadowMap
  // All shadow-casting hardware and key lights are static, so bake shadow maps once at startup.
  glRenderer.shadowMap.autoUpdate = false
  glRenderer.shadowMap.needsUpdate = true
  webglLayerEl.append(glRenderer.domElement)

  RectAreaLightUniformsLib.init()

  const shadowSize = isSoftwareGL ? 512 : 2048

  cssRenderer = new CSS3DRenderer()
  cssRenderer.domElement.style.position = "absolute"
  cssRenderer.domElement.style.inset = "0"
  cssLayerEl.append(cssRenderer.domElement)

  const glScene = new THREE.Scene()
  const cssScene = new THREE.Scene()

  // Bake procedural dark-room HDR environment reflections once at startup.
  const envRT = createDarkRoomEnvironment(glRenderer)
  glScene.environment = envRT.texture
  glScene.environmentIntensity = 0.54

  camera = new THREE.PerspectiveCamera(34, 1, 20, 20000)
  camera.position.copy(CAMERA_PRESETS.screen.pos)

  controls = new OrbitControls(camera, stageEl)
  controls.enableDamping = true
  controls.dampingFactor = 0.08
  controls.enablePan = false
  controls.minDistance = 2.6 * U
  controls.maxDistance = 15.0 * U
  controls.minPolarAngle = 0.25
  controls.maxPolarAngle = Math.PI * 0.54
  controls.target.copy(CAMERA_PRESETS.screen.target)
  syncZoomControl()
  controls.update()

  controls.addEventListener("start", () => {
    tween = null
    targetTween = null
    if (introActive) {
      introActive = false
      startIntroBarFlyAway()
    }
    controls.autoRotate = false
    markUserActive(true)
  })

  // Photorealistic dark-room lighting rig (CRT phosphor glow dominates a moody dark studio):
  // 1. Subtle deep-navy ambient hemisphere fill so shadows remain rich and dramatic.
  glScene.add(new THREE.HemisphereLight(0x1b2852, 0x03050b, 0.16))

  // 2. Tight overhead cool-moonlight rim spotlight carving a soft pool around the monitor with real shadows.
  const overheadKeyLight = new THREE.SpotLight(0xcbdcff, 1.05, 19 * U, Math.PI * 0.23, 0.92, 0.85)
  overheadKeyLight.position.copy(v3(-3.8, 8.2, -2.5))
  overheadKeyLight.target.position.copy(MONITOR_CENTER)
  overheadKeyLight.castShadow = true
  overheadKeyLight.shadow.mapSize.set(shadowSize, shadowSize)
  overheadKeyLight.shadow.camera.near = 3.5 * U
  overheadKeyLight.shadow.camera.far = 20 * U
  overheadKeyLight.shadow.bias = -0.00025
  overheadKeyLight.shadow.normalBias = 0.025 * U
  glScene.add(overheadKeyLight)
  glScene.add(overheadKeyLight.target)

  // 3. Focused warm-tungsten edge rim accent grazing only the monitor silhouette from right-rear.
  const warmRimLight = new THREE.SpotLight(0xffcda0, 0.65, 17 * U, Math.PI * 0.24, 0.92, 0.8)
  warmRimLight.position.copy(v3(5.8, 3.6, -5.0))
  warmRimLight.target.position.copy(v3(0.4, 0.0, -0.4))
  glScene.add(warmRimLight)
  glScene.add(warmRimLight.target)

  // 4. Single rectangular CRT phosphor area light recessed behind the bezel plane (z = 1.20)
  // so light wraps around the inner bezel walls and projects an elongated reflection onto the desk.
  screenAreaLight = new THREE.RectAreaLight(0x6e98ff, 12.2, SCREEN_W * U, SCREEN_H * U)
  screenAreaLight.position.copy(v3(0, SCREEN_Y, SCREEN_Z + 0.02))
  screenAreaLight.lookAt(v3(0, SCREEN_Y - 0.12, SCREEN_Z + 12))
  glScene.add(screenAreaLight)

  // 5. Companion shadow-casting screen spotlight so the CRT chin and swivel stand cast real umbra shadows.
  screenShadowSpot = new THREE.SpotLight(0x6d96ff, 2.35, 16 * U, Math.PI * 0.42, 0.94, 0.45)
  screenShadowSpot.position.copy(v3(0, SCREEN_Y + 0.22, 1.85))
  screenShadowSpot.target.position.copy(v3(0, DESK_Y, 2.4))
  screenShadowSpot.castShadow = true
  screenShadowSpot.shadow.mapSize.set(512, 512)
  screenShadowSpot.shadow.camera.near = 1.0 * U
  screenShadowSpot.shadow.camera.far = 16 * U
  screenShadowSpot.shadow.bias = -0.0003
  screenShadowSpot.shadow.normalBias = 0.028 * U
  glScene.add(screenShadowSpot)
  glScene.add(screenShadowSpot.target)

  // 6. Soft off-axis inspection light that gently fades in when orbiting to side/rear spec labels.
  inspectLight = new THREE.PointLight(0xfff4e6, 0.0, 18 * U, 0)
  glScene.add(inspectLight)

  // Scale WebGL geometry by U so coordinates align 1:1 with CSS3DRenderer pixel units.
  const worldRoot = new THREE.Group()
  worldRoot.scale.setScalar(U)
  glScene.add(worldRoot)

  // Vintage 1996 injection-molded ABS plastics with procedural albedo + linear roughness maps.
  const puttyMaps = createPlasticMaps(0xcfc8b7, 0.42, 0.64)
  const puttyMat = new THREE.MeshStandardMaterial({
    map: puttyMaps.map,
    roughnessMap: puttyMaps.roughnessMap,
    roughness: 1.0,
    metalness: 0.03,
    envMapIntensity: 0.78,
  })
  const puttyMidMaps = createPlasticMaps(0xbeb7a5, 0.48, 0.70)
  const puttyMidMat = new THREE.MeshStandardMaterial({
    map: puttyMidMaps.map,
    roughnessMap: puttyMidMaps.roughnessMap,
    roughness: 1.0,
    metalness: 0.03,
    envMapIntensity: 0.72,
  })
  const puttyDarkMaps = createPlasticMaps(0x9b9484, 0.54, 0.76)
  const puttyDarkMat = new THREE.MeshStandardMaterial({
    map: puttyDarkMaps.map,
    roughnessMap: puttyDarkMaps.roughnessMap,
    roughness: 1.0,
    metalness: 0.04,
    envMapIntensity: 0.68,
  })
  const gasketMat = new THREE.MeshPhysicalMaterial({
    color: 0x111524,
    roughness: 0.30,
    metalness: 0.08,
    clearcoat: 0.42,
    clearcoatRoughness: 0.22,
    envMapIntensity: 1.15,
  })
  const ventMat = new THREE.MeshStandardMaterial({ color: 0x1b1d24, roughness: 0.9, metalness: 0.04 })
  const cableMat = new THREE.MeshStandardMaterial({
    color: 0x171920,
    roughness: 0.48,
    metalness: 0.08,
    envMapIntensity: 0.85,
  })
  const buttonMat = new THREE.MeshStandardMaterial({
    color: 0xdad4c6,
    roughness: 0.38,
    metalness: 0.05,
    envMapIntensity: 0.82,
  })
  const powerButtonMat = new THREE.MeshStandardMaterial({
    color: 0x383e52,
    roughness: 0.32,
    metalness: 0.14,
    envMapIntensity: 0.9,
  })
  const vgaBlueMat = new THREE.MeshStandardMaterial({
    color: 0x2436d9,
    roughness: 0.32,
    metalness: 0.12,
    envMapIntensity: 0.92,
  })
  const steelMat = new THREE.MeshStandardMaterial({
    color: 0xb6becb,
    roughness: 0.22,
    metalness: 0.88,
    envMapIntensity: 1.35,
  })

  const monitor = new THREE.Group()
  worldRoot.add(monitor)

  // Cutout window punches alpha=0 through the mid-chassis so the CSS3D terminal shows cleanly
  const cutoutShape = createRoundedRectShape(SCREEN_W - 0.02, SCREEN_H - 0.02, 0.09)
  const cutoutGeo = new THREE.ShapeGeometry(cutoutShape, 12)
  const cutoutMat = new THREE.MeshBasicMaterial({
    color: 0x000000,
    opacity: 0,
    transparent: true,
    blending: THREE.NoBlending,
    side: THREE.FrontSide,
    depthWrite: true,
    depthTest: true,
  })
  const cutoutMesh = new THREE.Mesh(cutoutGeo, cutoutMat)
  cutoutMesh.position.set(0, SCREEN_Y, SCREEN_Z)
  cutoutMesh.renderOrder = 1
  monitor.add(cutoutMesh)

  // Front bezel frame (4 rounded bars sealing around the recessed screen opening)
  const bezelGroup = new THREE.Group()
  const addBezelBar = (w, h, d, x, y, z, mat = puttyMat) => {
    const mesh = new THREE.Mesh(new RoundedBoxGeometry(w, h, d, 4, 0.085), mat)
    mesh.position.set(x, y, z)
    mesh.renderOrder = 2
    bezelGroup.add(mesh)
    return mesh
  }
  addBezelBar(5.42, 0.50, 0.52, 0, 1.83, 1.16)   // top
  addBezelBar(5.42, 0.88, 0.52, 0, -1.66, 1.16)  // bottom chin
  addBezelBar(0.56, 3.04, 0.52, -2.43, 0.18, 1.16) // left
  addBezelBar(0.56, 3.04, 0.52, 2.43, 0.18, 1.16)  // right

  // Stepped inner bezel molding between outer putty housing and dark recessed CRT tube
  const trimOuter = createRoundedRectShape(SCREEN_W + 0.30, SCREEN_H + 0.30, 0.14)
  const trimHole = createRoundedRectShape(SCREEN_W + 0.14, SCREEN_H + 0.14, 0.11)
  trimOuter.holes.push(trimHole)
  const trimMesh = new THREE.Mesh(
    new THREE.ExtrudeGeometry(trimOuter, { depth: 0.05, bevelEnabled: false, curveSegments: 12 }),
    puttyDarkMat
  )
  trimMesh.position.set(0, SCREEN_Y, 1.385)
  trimMesh.renderOrder = 2
  bezelGroup.add(trimMesh)

  // Seamless extruded inner dark gasket framing the exact rounded CRT glass corners
  const gasketOuter = createRoundedRectShape(SCREEN_W + 0.18, SCREEN_H + 0.18, 0.12)
  const gasketHole = createRoundedRectShape(SCREEN_W - 0.03, SCREEN_H - 0.03, 0.09)
  gasketOuter.holes.push(gasketHole)
  const gasketMesh = new THREE.Mesh(
    new THREE.ExtrudeGeometry(gasketOuter, { depth: 0.25, bevelEnabled: false, curveSegments: 12 }),
    gasketMat
  )
  gasketMesh.position.set(0, SCREEN_Y, SCREEN_Z - 0.02)
  gasketMesh.renderOrder = 2
  bezelGroup.add(gasketMesh)
  monitor.add(bezelGroup)

  // Front chin details: decorative groove, operator sticky note, vent grille, RST/PWR buttons, power LED
  const chinGroove = new THREE.Mesh(new THREE.BoxGeometry(4.92, 0.035, 0.03), puttyDarkMat)
  chinGroove.position.set(0, -1.36, 1.415)
  chinGroove.renderOrder = 2
  monitor.add(chinGroove)

  // Yellow operator sticky note stuck onto the bottom-left bezel chin in place of the old CJSH badge.
  // Top edge sits below the stepped inner bezel trim (-1.37) and chin groove (-1.36) so nothing clips it.
  const stickyShadow = new THREE.Mesh(
    new THREE.PlaneGeometry(1.16, 0.66),
    new THREE.MeshBasicMaterial({
      map: createStickyShadowTexture(),
      transparent: true,
      toneMapped: false,
      depthWrite: false,
    })
  )
  stickyShadow.position.set(-1.82, -1.75, 1.426)
  stickyShadow.rotation.z = 0.045
  stickyShadow.renderOrder = 2
  monitor.add(stickyShadow)

  const stickyNoteMat = new THREE.MeshStandardMaterial({
    map: createStickyNoteTexture(),
    roughness: 0.86,
    metalness: 0.0,
    envMapIntensity: 0.45,
    side: THREE.DoubleSide,
  })
  const stickyNote = new THREE.Mesh(createStickyNoteGeometry(1.12, 0.92), stickyNoteMat)
  stickyNote.position.set(-1.84, -1.87, 1.432)
  stickyNote.rotation.z = 0.045
  stickyNote.renderOrder = 2
  stickyNote.userData = {
    action: () => selectView("note"),
    name: "Operator sticky note",
  }
  monitor.add(stickyNote)
  clickableBezelMeshes.push(stickyNote)

  for (let i = 0; i < 14; i++) {
    const slot = new THREE.Mesh(new THREE.BoxGeometry(0.026, 0.24, 0.02), ventMat)
    slot.position.set(-0.62 + i * 0.09, -1.68, 1.415)
    slot.renderOrder = 2
    monitor.add(slot)
  }

  // Recessed control well housing RST and PWR buttons
  const controlWell = new THREE.Mesh(new RoundedBoxGeometry(1.02, 0.25, 0.03, 2, 0.012), puttyDarkMat)
  controlWell.position.set(1.64, -1.64, 1.412)
  controlWell.renderOrder = 2
  monitor.add(controlWell)

  const addBezelButton = (x, w, mat, action, name) => {
    const mesh = new THREE.Mesh(new RoundedBoxGeometry(w, 0.17, 0.08, 3, 0.022), mat)
    mesh.position.set(x, -1.64, 1.434)
    mesh.renderOrder = 2
    mesh.userData = { action, name }
    monitor.add(mesh)
    clickableBezelMeshes.push(mesh)
  }
  addBezelButton(1.40, 0.30, buttonMat, () => {
    startSession()
    terminal.focus()
  }, "Restart")
  addBezelButton(1.88, 0.36, powerButtonMat, togglePower, "Power")

  const legendMat = new THREE.MeshBasicMaterial({
    map: createButtonLegendTexture(),
    transparent: true,
    depthWrite: false,
  })
  const legendPlane = new THREE.Mesh(new THREE.PlaneGeometry(1.10, 0.22), legendMat)
  legendPlane.position.set(1.64, -1.85, 1.428)
  legendPlane.renderOrder = 2
  monitor.add(legendPlane)

  const ledRing = new THREE.Mesh(new THREE.TorusGeometry(0.068, 0.015, 10, 24), gasketMat)
  ledRing.position.set(2.28, -1.64, 1.425)
  ledRing.renderOrder = 2
  monitor.add(ledRing)

  ledMaterial = new THREE.MeshPhysicalMaterial({
    color: 0xffd84d,
    emissive: 0xffd84d,
    emissiveIntensity: 1.85,
    roughness: 0.18,
    clearcoat: 1.0,
    clearcoatRoughness: 0.06,
  })
  const ledMesh = new THREE.Mesh(new THREE.SphereGeometry(0.052, 16, 16), ledMaterial)
  ledMesh.position.set(2.28, -1.64, 1.432)
  ledMesh.renderOrder = 2
  monitor.add(ledMesh)

  const softDotTex = createSoftDotTexture()
  ledFlareMaterial = new THREE.SpriteMaterial({
    map: softDotTex,
    color: 0xffd84d,
    transparent: true,
    opacity: 0.65,
    blending: THREE.AdditiveBlending,
    depthWrite: false,
  })
  const ledFlare = new THREE.Sprite(ledFlareMaterial)
  ledFlare.position.set(2.28, -1.64, 1.495)
  ledFlare.scale.set(0.32, 0.32, 1)
  ledFlare.renderOrder = 3
  monitor.add(ledFlare)

  ledGlowLight = new THREE.PointLight(0xffd84d, 1.05, 2.2 * U, 0)
  ledGlowLight.position.copy(v3(2.28, -1.64, 1.56))
  glScene.add(ledGlowLight)

  // Mid chassis body behind the front bezel
  const midBody = new THREE.Mesh(new RoundedBoxGeometry(5.16, 3.92, 1.66, 4, 0.1), puttyMidMat)
  midBody.position.set(0, 0.0, 0.14)
  midBody.renderOrder = 0
  monitor.add(midBody)

  // Tapered cathode-ray rear housing + flat rear cap
  const taper = new THREE.Mesh(createTaperedHousing(4.78, 3.58, 3.22, 2.58, 1.48), puttyMidMat)
  taper.position.set(0, 0.08, -1.40)
  monitor.add(taper)

  // Molded side cooling louvers flush along both tapered cathode walls
  const taperSlope = Math.atan2((4.78 - 3.22) / 2, 1.48)
  for (const side of [-1, 1]) {
    const louverGroup = new THREE.Group()
    louverGroup.position.set(side * 1.995, 0.56, -1.40)
    louverGroup.rotation.y = side * taperSlope
    for (let i = 0; i < 7; i++) {
      const slot = new THREE.Mesh(new THREE.BoxGeometry(0.035, 0.045, 0.86), ventMat)
      slot.position.set(0, i * 0.115 - 0.34, 0)
      louverGroup.add(slot)
    }
    monitor.add(louverGroup)
  }

  const rearCap = new THREE.Mesh(new RoundedBoxGeometry(3.26, 2.62, 0.26, 3, 0.06), puttyDarkMat)
  rearCap.position.set(0, 0.08, -2.18)
  monitor.add(rearCap)

  // Subtle dark-room atmospheric CRT glow halo radiating around the front silhouette
  const glowTex = createGlowHaloTexture()
  haloMaterial = new THREE.MeshBasicMaterial({
    map: glowTex,
    transparent: true,
    opacity: 0.19,
    blending: THREE.AdditiveBlending,
    depthWrite: false,
    side: THREE.FrontSide,
  })
  const haloPlane = new THREE.Mesh(new THREE.PlaneGeometry(11.4, 8.2), haloMaterial)
  haloPlane.position.set(0, SCREEN_Y, 0.88)
  monitor.add(haloPlane)

  // Angle-attenuated volumetric CRT light beam projecting outward from just in front of the bezel.
  // Narrow end stays strictly inside the screen opening so it never intersects the front bezel bars.
  const beamGeo = new THREE.CylinderGeometry(3.8, 1.85, 4.6, 32, 1, true)
  beamGeo.scale(1.18, 1, 0.74)
  beamGeo.rotateX(Math.PI / 2)
  beamGeo.translate(0, SCREEN_Y - 0.10, 1.45 + 2.3)
  volumetricBeamMat = createVolumetricBeamMaterial()
  volumetricBeamMat.uniforms.uIntensity.value = 0.075
  const volumetricBeam = new THREE.Mesh(beamGeo, volumetricBeamMat)
  volumetricBeam.renderOrder = 3
  monitor.add(volumetricBeam)

  // Subtle ambient dust motes illuminated in the peripheral CRT light cone (never across screen view).
  const dustCount = 72
  const dustPositions = new Float32Array(dustCount * 3)
  let dustSeed = 96007
  for (let i = 0; i < dustCount; i++) {
    const rand = () => {
      dustSeed = (dustSeed * 1664525 + 1013904223) >>> 0
      return (dustSeed >>> 8) / 16777216
    }
    let dx = (rand() - 0.5) * 9.8
    let dy = DESK_Y + 0.35 + rand() * 5.2
    let dz = 1.85 + rand() * 4.4
    // Keep the entire front terminal viewing corridor clear of dust particles.
    if (Math.abs(dx) < 3.1 && dy > -1.75 && dy < 2.25) {
      dx = (dx < 0 ? -1 : 1) * (3.2 + rand() * 2.0)
    }
    dustPositions[i * 3] = dx
    dustPositions[i * 3 + 1] = dy
    dustPositions[i * 3 + 2] = dz
  }
  const dustGeo = new THREE.BufferGeometry()
  dustGeo.setAttribute("position", new THREE.BufferAttribute(dustPositions, 3))
  dustMat = new THREE.PointsMaterial({
    map: softDotTex,
    color: 0xa6c4ff,
    size: 0.085 * U,
    sizeAttenuation: true,
    transparent: true,
    opacity: 0.24,
    blending: THREE.AdditiveBlending,
    depthWrite: false,
  })
  const dustPoints = new THREE.Points(dustGeo, dustMat)
  dustPoints.renderOrder = 3
  worldRoot.add(dustPoints)

  // Combined rear spec & sandbox caution plate mounted flush onto the rear cap
  const rearSpecMat = new THREE.MeshStandardMaterial({
    map: createRearSpecTexture(),
    roughnessMap: createBrushedMetalRoughness(),
    roughness: 0.55,
    metalness: 0.38,
    envMapIntensity: 1.0,
  })
  const rearSpecPlate = new THREE.Mesh(new THREE.PlaneGeometry(2.74, 1.80), rearSpecMat)
  rearSpecPlate.position.set(0, 0.40, -2.316)
  rearSpecPlate.rotation.y = Math.PI
  monitor.add(rearSpecPlate)

  // Rear recessed I/O bay + IEC power plug + DE-15 VGA plug + trailing cables
  const ioBay = new THREE.Mesh(new THREE.BoxGeometry(2.15, 0.54, 0.08), ventMat)
  ioBay.position.set(0, -0.84, -2.29)
  monitor.add(ioBay)

  const ioLegend = new THREE.Mesh(
    new THREE.PlaneGeometry(2.05, 0.28),
    new THREE.MeshBasicMaterial({ map: createIoLegendTexture(), transparent: true, depthWrite: false })
  )
  ioLegend.position.set(0, -0.66, -2.336)
  ioLegend.rotation.y = Math.PI
  monitor.add(ioLegend)

  const iecPlug = new THREE.Mesh(new THREE.BoxGeometry(0.42, 0.24, 0.26), cableMat)
  iecPlug.position.set(-0.52, -0.90, -2.42)
  monitor.add(iecPlug)

  const iecBoot = new THREE.Mesh(new THREE.CylinderGeometry(0.062, 0.085, 0.16, 12), cableMat)
  iecBoot.rotation.x = Math.PI / 2
  iecBoot.position.set(-0.52, -0.90, -2.60)
  monitor.add(iecBoot)

  const vgaHood = new THREE.Mesh(new THREE.BoxGeometry(0.46, 0.22, 0.30), vgaBlueMat)
  vgaHood.position.set(0.48, -0.90, -2.44)
  monitor.add(vgaHood)

  const vgaBoot = new THREE.Mesh(new THREE.CylinderGeometry(0.052, 0.078, 0.16, 12), cableMat)
  vgaBoot.rotation.x = Math.PI / 2
  vgaBoot.position.set(0.48, -0.90, -2.63)
  monitor.add(vgaBoot)

  for (const offset of [-0.28, 0.28]) {
    const screw = new THREE.Mesh(new THREE.CylinderGeometry(0.032, 0.032, 0.18, 10), steelMat)
    screw.rotation.x = Math.PI / 2
    screw.position.set(0.48 + offset, -0.90, -2.38)
    monitor.add(screw)
  }

  const cableFadeMat = createCableFadeMaterial(cableMat)

  const powerRadius = 0.052
  const powerCurve = new DeskClampedCurve(
    [
      new THREE.Vector3(-0.52, -0.90, -2.60),
      new THREE.Vector3(-0.54, -1.04, -3.05),
      new THREE.Vector3(-0.64, -1.85, -3.55),
      new THREE.Vector3(-0.84, DESK_Y + powerRadius, -4.25),
      new THREE.Vector3(-1.22, DESK_Y + powerRadius, -6.20),
      new THREE.Vector3(-1.75, DESK_Y + powerRadius, -9.80),
      new THREE.Vector3(-2.35, DESK_Y + powerRadius, -15.0),
    ],
    DESK_Y + powerRadius
  )
  const powerCable = new THREE.Mesh(new THREE.TubeGeometry(powerCurve, 64, powerRadius, 12, false), cableFadeMat)
  powerCable.renderOrder = 0
  monitor.add(powerCable)

  const vgaRadius = 0.044
  const vgaCurve = new DeskClampedCurve(
    [
      new THREE.Vector3(0.48, -0.90, -2.63),
      new THREE.Vector3(0.52, -1.06, -3.12),
      new THREE.Vector3(0.66, -1.88, -3.68),
      new THREE.Vector3(0.90, DESK_Y + vgaRadius, -4.40),
      new THREE.Vector3(1.36, DESK_Y + vgaRadius, -6.45),
      new THREE.Vector3(1.95, DESK_Y + vgaRadius, -10.1),
      new THREE.Vector3(2.55, DESK_Y + vgaRadius, -15.0),
    ],
    DESK_Y + vgaRadius
  )
  const vgaCable = new THREE.Mesh(new THREE.TubeGeometry(vgaCurve, 64, vgaRadius, 12, false), cableFadeMat)
  vgaCable.renderOrder = 0
  monitor.add(vgaCable)

  // Tilt-swivel pedestal stand
  const neck = new THREE.Mesh(new THREE.CylinderGeometry(0.92, 1.18, 0.44, 28), puttyDarkMat)
  neck.position.set(0, -2.20, -0.15)
  monitor.add(neck)

  const swivelBase = new THREE.Mesh(new RoundedBoxGeometry(3.65, 0.24, 3.05, 4, 0.08), puttyMidMat)
  swivelBase.position.set(0, -2.54, 0.0)
  monitor.add(swivelBase)

  // Enable real shadows across all opaque monitor hardware components.
  const shadowSkip = new Set([cutoutMesh, haloPlane, volumetricBeam, legendPlane, ioLegend, ledMesh, ledFlare, stickyShadow])
  monitor.traverse(obj => {
    if (!obj.isMesh || shadowSkip.has(obj)) return
    obj.castShadow = true
    obj.receiveShadow = true
  })

  // Dark satin studio desk surface with radial alpha fade into the void and real RectAreaLight reflections.
  const deskMaps = createDeskMaps(isSoftwareGL ? 1 : 8)
  const desk = new THREE.Mesh(new THREE.CircleGeometry(15.2, 64), createDeskVignetteMaterial(deskMaps))
  desk.rotation.x = -Math.PI / 2
  desk.position.y = DESK_Y
  desk.receiveShadow = true
  desk.renderOrder = -2
  worldRoot.add(desk)

  // Grounded ambient-occlusion contact shadow anchoring the heavy swivel pedestal to the desk.
  const contactShadow = new THREE.Mesh(
    new THREE.PlaneGeometry(7.2, 6.2),
    new THREE.MeshBasicMaterial({
      map: createContactShadowTexture(),
      transparent: true,
      toneMapped: false,
      depthWrite: false,
    })
  )
  contactShadow.rotation.x = -Math.PI / 2
  contactShadow.position.set(0, DESK_Y + 0.008, -0.05)
  contactShadow.renderOrder = -1
  worldRoot.add(contactShadow)

  // Mount live terminal DOM inside a dedicated CSS3D slot aligned with the glass cutout
  cssScreenSlot = document.createElement("div")
  cssScreenSlot.style.width = `${SCREEN_PX_W}px`
  cssScreenSlot.style.height = `${SCREEN_PX_H}px`
  cssScreenSlot.append(screenShellEl)

  const cssScreenObj = new CSS3DObject(cssScreenSlot)
  cssScreenObj.position.copy(v3(0, SCREEN_Y, SCREEN_Z))
  cssScene.add(cssScreenObj)

  // Hardware bezel button click raycasting (and unfocus terminal when clicking dark room/bezel)
  const raycaster = new THREE.Raycaster()
  const pointerDownPos = new THREE.Vector2()
  stageEl.addEventListener(
    "pointerdown",
    event => {
      if (flatMode) return
      if (orbitOnlyMode || !screenShellEl.contains(event.target)) {
        blurTerminal()
      }
      syncZoomControl()
    },
    { capture: true }
  )
  stageEl.addEventListener(
    "wheel",
    event => {
      if (flatMode) return
      if (idleActive) {
        markUserActive(true)
        event.preventDefault()
        event.stopPropagation()
        return
      }
      syncZoomControl()
      if (!isTerminalFocused()) return
      lastActivityAt = performance.now()
      const xtermScrollEl = screenEl.querySelector(".xterm-scrollable-element")
      if (!xtermScrollEl?.contains(event.target)) {
        forwardWheelToTerminal(event)
      }
    },
    { capture: true, passive: false }
  )
  stageEl.addEventListener(
    "wheel",
    event => {
      if (!flatMode && isTerminalFocused() && !event.defaultPrevented) {
        event.preventDefault()
      }
    },
    { passive: false }
  )
  stageEl.addEventListener("pointerdown", event => {
    pointerDownPos.set(event.clientX, event.clientY)
    blurTerminal()
  })
  stageEl.addEventListener("pointerup", event => {
    if (flatMode) return
    const moved = Math.hypot(event.clientX - pointerDownPos.x, event.clientY - pointerDownPos.y)
    if (moved > 6) return
    const rect = stageEl.getBoundingClientRect()
    const ndc = new THREE.Vector2(
      ((event.clientX - rect.left) / rect.width) * 2 - 1,
      -((event.clientY - rect.top) / rect.height) * 2 + 1
    )
    raycaster.setFromCamera(ndc, camera)
    const hit = raycaster.intersectObjects(clickableBezelMeshes, false)[0]
    if (hit?.object?.userData?.action) {
      hit.object.userData.action()
    }
  })

  updateHardwareVisuals = () => {
    if (!screenAreaLight || !screenShadowSpot || !ledMaterial || !ledGlowLight) return
    screenAreaLight.intensity = powerOn ? 12.2 : 0.0
    screenShadowSpot.intensity = powerOn ? 2.35 : 0.0
    if (haloMaterial) haloMaterial.opacity = powerOn ? 0.16 : 0.0
    if (volumetricBeamMat) volumetricBeamMat.uniforms.uIntensity.value = powerOn ? 0.075 : 0.0
    if (dustMat) dustMat.opacity = powerOn ? 0.22 : 0.0
    const colors = {
      booting: 0xffd84d,
      ready: 0x6fdc8c,
      stopped: 0x48506f,
      error: 0xff6f7d,
      off: 0x222634,
    }
    const state = powerOn ? vmState : "off"
    const hex = colors[state] ?? colors.off
    const lit = state !== "off" && state !== "stopped"
    ledMaterial.color.setHex(hex)
    ledMaterial.emissive.setHex(hex)
    ledMaterial.emissiveIntensity = lit ? 1.85 : 0.1
    if (ledFlareMaterial) {
      ledFlareMaterial.color.setHex(hex)
      ledFlareMaterial.opacity = lit ? 0.65 : 0.0
    }
    ledGlowLight.color.setHex(hex)
    ledGlowLight.intensity = lit ? 1.05 : 0.0
  }

  function resize() {
    if (flatMode) return
    const width = stageEl.clientWidth
    const height = stageEl.clientHeight
    if (!width || !height) return
    camera.aspect = width / height
    camera.updateProjectionMatrix()
    glRenderer.setSize(width, height)
    cssRenderer.setSize(width, height)
  }

  new ResizeObserver(resize).observe(stageEl)
  resize()

  const screenNormal = new THREE.Vector3(0, 0, 1)
  const screenCenter = v3(0, SCREEN_Y, SCREEN_Z)
  const toCamera = new THREE.Vector3()
  const camRight = new THREE.Vector3()
  const camUp = new THREE.Vector3()
  const tmpTarget = new THREE.Vector3()
  const flyForward = new THREE.Vector3()
  const flyRight = new THREE.Vector3()
  const flyMove = new THREE.Vector3()
  const prevCamPos = new THREE.Vector3()
  const worldUp = new THREE.Vector3(0, 1, 0)
  let lastFrameAt = performance.now()

  function enforceFloorLimits() {
    if (controls.target.y < TARGET_MIN_Y) controls.target.y = TARGET_MIN_Y
    const dist = Math.max(1, camera.position.distanceTo(controls.target))
    const cosMaxPhi = THREE.MathUtils.clamp((CAMERA_MIN_Y - controls.target.y) / dist, -0.98, 0.98)
    controls.maxPolarAngle = Math.min(Math.PI * 0.54, Math.acos(cosMaxPhi))
  }

  function clampCameraAboveDesk() {
    if (controls.target.y < TARGET_MIN_Y) controls.target.y = TARGET_MIN_Y
    if (camera.position.y < CAMERA_MIN_Y) {
      camera.position.y = CAMERA_MIN_Y
      camera.lookAt(controls.target)
    }
    if (camera.position.y > CAMERA_MAX_Y) {
      camera.position.y = CAMERA_MAX_Y
    }
  }

  window.__crtCameraState = () => ({
    camY: camera.position.y / U,
    targetY: controls.target.y / U,
    distance: camera.position.distanceTo(controls.target) / U,
    deskY: DESK_Y,
    minCamY: CAMERA_MIN_Y / U,
  })

  function isInsideMonitorBounds(pos) {
    return (
      Math.abs(pos.x) < 3.05 * U &&
      pos.y > -2.62 * U &&
      pos.y < 2.32 * U &&
      pos.z > -2.72 * U &&
      pos.z < 1.82 * U
    )
  }

  function animate(now) {
    requestAnimationFrame(animate)
    const dt = Math.min(0.05, Math.max(0.001, (now - lastFrameAt) / 1000))
    lastFrameAt = now
    if (flatMode) return

    // Free-fly camera movement with WASD / Arrow keys (+ E/Q elevation) while unfocused from terminal.
    if (heldFlyKeys.size > 0 && !isTerminalFocused()) {
      const fwd =
        (heldFlyKeys.has("KeyW") || heldFlyKeys.has("ArrowUp") ? 1 : 0) -
        (heldFlyKeys.has("KeyS") || heldFlyKeys.has("ArrowDown") ? 1 : 0)
      const strafe =
        (heldFlyKeys.has("KeyD") || heldFlyKeys.has("ArrowRight") ? 1 : 0) -
        (heldFlyKeys.has("KeyA") || heldFlyKeys.has("ArrowLeft") ? 1 : 0)
      const elev =
        (heldFlyKeys.has("KeyE") || heldFlyKeys.has("Space") ? 1 : 0) -
        (heldFlyKeys.has("KeyQ") || heldFlyKeys.has("ShiftLeft") || heldFlyKeys.has("ShiftRight") ? 1 : 0)

      if (fwd !== 0 || strafe !== 0 || elev !== 0) {
        tween = null
        targetTween = null
        if (introActive) {
          introActive = false
          startIntroBarFlyAway()
        }
        controls.autoRotate = false
        lastActivityAt = now

        camera.getWorldDirection(flyForward).normalize()
        flyRight.crossVectors(flyForward, worldUp).normalize()
        flyMove.set(0, 0, 0)
        if (fwd !== 0) flyMove.addScaledVector(flyForward, fwd)
        if (strafe !== 0) flyMove.addScaledVector(flyRight, strafe)
        if (elev !== 0) flyMove.addScaledVector(worldUp, elev)

        // Glide smoothly across the desk plane instead of stalling when pushing downward at floor height.
        if (camera.position.y <= CAMERA_MIN_Y + 0.02 * U && flyMove.y < 0) {
          flyMove.y = 0
        }

        if (flyMove.lengthSq() > 0) {
          flyMove.normalize().multiplyScalar(5.8 * U * dt)
          prevCamPos.copy(camera.position)
          camera.position.add(flyMove)

          // Keep camera strictly above the desk plane, within the dark room, and outside the CRT housing.
          if (camera.position.y < CAMERA_MIN_Y) camera.position.y = CAMERA_MIN_Y
          if (camera.position.y > CAMERA_MAX_Y) camera.position.y = CAMERA_MAX_Y
          if (camera.position.distanceTo(MONITOR_CENTER) > 17.5 * U) {
            camera.position.sub(MONITOR_CENTER).setLength(17.5 * U).add(MONITOR_CENTER)
            if (camera.position.y < CAMERA_MIN_Y) camera.position.y = CAMERA_MIN_Y
          }
          if (isInsideMonitorBounds(camera.position)) {
            camera.position.copy(prevCamPos)
          } else {
            const actualDelta = camera.position.clone().sub(prevCamPos)
            controls.target.add(actualDelta)
            if (controls.target.y < TARGET_MIN_Y) controls.target.y = TARGET_MIN_Y
          }
        }
      }
    }

    if (tween) {
      if (tween.delayFrames > 0) {
        tween.delayFrames -= 1
      } else {
        if (tween.startTime === null) tween.startTime = now
        const progress = Math.min(1, (now - tween.startTime) / tween.duration)
        const eased = (tween.easing || easeOutCubic)(progress)
        const arcBump = Math.sin(Math.PI * eased)
        const radius =
          THREE.MathUtils.lerp(tween.fromSph.radius, tween.toSph.radius, eased) +
          tween.clearanceBoost * arcBump
        const phi = THREE.MathUtils.lerp(tween.fromSph.phi, tween.toSph.phi, eased)
        const theta = tween.fromSph.theta + tween.dTheta * eased
        camera.position.setFromSphericalCoords(radius, phi, theta).add(MONITOR_CENTER)
        if (camera.position.y < CAMERA_MIN_Y) camera.position.y = CAMERA_MIN_Y

        tmpTarget.lerpVectors(tween.fromTarget, tween.toTarget, eased)
        if (tween.clearanceBoost > 0) {
          tmpTarget.lerp(MONITOR_CENTER, arcBump * 0.55)
        }
        controls.target.copy(tmpTarget)
        // Fly both bars away in sync as the intro camera accelerates into screen focus.
        if (introActive && !barsIntroDone && progress >= 0.30) {
          startIntroBarFlyAway()
        }
        if (progress >= 1) {
          const startOrbit = tween.enableAutoRotate
          const wasIntro = introActive
          tween = null
          introActive = false
          if (wasIntro) {
            lastActivityAt = now
            startIntroBarFlyAway()
          }
          if (startOrbit) {
            controls.autoRotateSpeed = 1.35
            controls.autoRotate = true
          }
        }
      }
    }

    if (targetTween) {
      const progress = Math.min(1, (now - targetTween.startTime) / targetTween.duration)
      controls.target.lerpVectors(targetTween.fromTarget, targetTween.toTarget, easeOutCubic(progress))
      if (progress >= 1) targetTween = null
    }

    // Begin idle orbit from the current camera angle when the user stays inactive.
    if (
      !idleActive &&
      !introActive &&
      !tween &&
      !controls.autoRotate &&
      vmState === "ready" &&
      !document.hidden &&
      !reducedMotion.matches &&
      now - lastActivityAt >= IDLE_MS
    ) {
      startIdleOrbit(now)
    }

    enforceFloorLimits()
    controls.update()
    clampCameraAboveDesk()

    // Keep Refocus terminal visible whenever the camera is not focused on the screen.
    if (!introActive && !tween) {
      const offFocus = isCameraOffScreenFocus()
      if (refocusBtn.hidden === offFocus) {
        refocusBtn.hidden = !offFocus
      }
      if (!idleActive && offFocus && activeView === "screen") {
        activeView = ""
        for (const button of viewButtons) button.setAttribute("aria-pressed", "false")
        hintEl.textContent = "Camera moved away from the screen · Select Refocus terminal to return"
      }
    }

    // Pulse power LED while Linux boots
    if (powerOn && vmState === "booting") {
      const pulse = 0.55 + 0.45 * Math.sin(now * 0.008)
      ledMaterial.emissiveIntensity = 0.45 + pulse * 1.75
      if (ledFlareMaterial) ledFlareMaterial.opacity = 0.22 + pulse * 0.55
      ledGlowLight.intensity = 0.25 + pulse * 0.85
    }

    // Check whether camera faces the front glass so rear/side drags never hit the hidden DOM screen
    toCamera.copy(camera.position).sub(screenCenter).normalize()
    const frontDot = toCamera.dot(screenNormal)
    const screenVisible = frontDot > 0.04
    screenShellEl.style.visibility = screenVisible ? "visible" : "hidden"
    screenShellEl.style.pointerEvents = screenVisible && !orbitOnlyMode && powerOn ? "auto" : "none"

    // Modulate CRT phosphor spill smoothly with live terminal output and subtle analog hum.
    if (powerOn) {
      screenActivity += (screenActivityTarget - screenActivity) * Math.min(1, dt * 8)
      screenActivityTarget = Math.max(0, screenActivityTarget - dt * 1.45)
      const shimmer = reducedMotion.matches
        ? 1.0
        : 1.0 + 0.08 * screenActivity + 0.016 * Math.sin(now * 0.0042)
      screenAreaLight.intensity = 12.2 * shimmer
      screenShadowSpot.intensity = 2.35 * shimmer
      if (volumetricBeamMat) {
        // Fade volumetric beam away when looking straight into the terminal so text stays unobstructed.
        const viewFade = 1 - THREE.MathUtils.smoothstep(frontDot, 0.56, 0.90)
        volumetricBeamMat.uniforms.uViewFade.value = viewFade
        volumetricBeamMat.uniforms.uIntensity.value = 0.075 * shimmer
      }
      if (!reducedMotion.matches) {
        dustPoints.rotation.y = Math.sin(now * 0.00018) * 0.08
        dustPoints.position.y = Math.sin(now * 0.00045) * 0.06
      }
    }

    // Off-axis warm inspection fill gently illuminates side and rear spec plates without flattening shadows.
    camRight.setFromMatrixColumn(camera.matrixWorld, 0).normalize()
    camUp.setFromMatrixColumn(camera.matrixWorld, 1).normalize()
    inspectLight.position
      .copy(camera.position)
      .addScaledVector(camRight, -1.6 * U)
      .addScaledVector(camUp, 1.5 * U)
    const rearFactor = THREE.MathUtils.clamp(1 - Math.max(0, frontDot), 0, 1)
    const noteBoost = activeView === "note" ? 0.42 : 0
    inspectLight.intensity = Math.max(rearFactor * 1.45, noteBoost)

    cssRenderer.render(cssScene, camera)
    glRenderer.render(glScene, camera)
  }

  // Some browsers compile the shaders for several seconds. Compile them before the first frame, because a
  // frame that waits for them also stops the loading screen. The camera then moves to a terminal with a prompt.
  Promise.all([glRenderer.compileAsync(glScene, camera), booted]).then(() => {
    requestAnimationFrame(now => {
      animate(now)
      document.body.classList.add("drawn")
    })
  })
  return true
}

// ---------------------------------------------------------------------------
// 5. Mode switching (3D CRT <-> Flat view without restarting Linux)
// ---------------------------------------------------------------------------

function setFlatMode(enabled) {
  flatMode = enabled || !sceneReady
  document.body.classList.toggle("flat-mode", flatMode)
  flatStageEl.hidden = !flatMode
  flatBtn.setAttribute("aria-pressed", String(flatMode))
  flatBtn.textContent = flatMode ? "3D CRT view" : "Flat view"

  if (flatMode) {
    screenShellEl.classList.remove("flashing")
    heldFlyKeys.clear()
    markUserActive(false)
    if (controls) controls.autoRotate = false
    refocusBtn.hidden = true
    setBarState(true, true)
    screenShellEl.style.visibility = "visible"
    screenShellEl.style.pointerEvents = "auto"
    flatHostEl.append(screenShellEl)
    flatStatusSlotEl.append(statusEl)
  } else if (cssScreenSlot) {
    cssScreenSlot.append(screenShellEl)
    statusGroupEl.append(statusEl)
    updateBarsFromPointer()
    syncRefocusVisibility()
    requestAnimationFrame(() => {
      const width = stageEl.clientWidth
      const height = stageEl.clientHeight
      if (width && height) {
        camera.aspect = width / height
        camera.updateProjectionMatrix()
        glRenderer.setSize(width, height)
        cssRenderer.setSize(width, height)
      }
    })
  }

  syncZoomControl()
  requestAnimationFrame(() => {
    fit.fit()
    if (powerOn) terminal.focus()
    syncZoomControl()
  })
}

for (const button of viewButtons) {
  button.addEventListener("click", event => {
    if (event.detail > 0) button.blur()
    if (flatMode) setFlatMode(false)
    selectView(button.dataset.view)
  })
}

flatBtn.addEventListener("click", event => {
  if (event.detail > 0) flatBtn.blur()
  if (!sceneReady) return
  setFlatMode(!flatMode)
})

window.addEventListener("pointermove", event => {
  pointerY = event.clientY
  updateBarsFromPointer(pointerY)
  if (!idleActive) {
    lastActivityAt = performance.now()
    return
  }
  if (!idlePointerOrigin) {
    idlePointerOrigin = { x: event.clientX, y: event.clientY }
    return
  }
  if (Math.hypot(event.clientX - idlePointerOrigin.x, event.clientY - idlePointerOrigin.y) >= 8) {
    markUserActive(true)
  }
}, { passive: true })

document.addEventListener("pointerleave", () => {
  pointerY = -1
  updateBarsFromPointer(-1)
})

for (const type of ["pointerdown", "wheel", "touchstart"]) {
  window.addEventListener(type, () => markUserActive(true), { passive: true })
}

document.addEventListener("visibilitychange", () => {
  if (!document.hidden) lastActivityAt = performance.now()
})

window.addEventListener("blur", () => {
  heldFlyKeys.clear()
})

window.addEventListener("keyup", event => {
  heldFlyKeys.delete(event.code)
})

window.addEventListener("keydown", event => {
  if (idleActive) {
    markUserActive(true)
    return
  }
  lastActivityAt = performance.now()
  if (event.key === "Escape" && !flatMode) {
    heldFlyKeys.clear()
    if (isTerminalFocused()) {
      blurTerminal()
      return
    }
    if (activeView !== "screen") selectView("screen")
    else selectView("orbit")
    return
  }
  if (
    !flatMode &&
    !isTerminalFocused() &&
    !event.ctrlKey &&
    !event.metaKey &&
    !event.altKey &&
    FLY_KEYS.has(event.code)
  ) {
    event.preventDefault()
    heldFlyKeys.add(event.code)
  }
})

// Initialize scene (default to flat view only when WebGL is unavailable, viewport is narrow, or reduced motion is requested)
sceneReady = init3DScene()
if (!sceneReady) {
  flatBtn.disabled = true
  flatBtn.title = "WebGL is unavailable in this browser."
}

const forceFlat = !sceneReady || narrowViewport.matches || (reducedMotion.matches && !location.search.includes("3d=1"))
setFlatMode(forceFlat)
if (!forceFlat) playIntroSwing()

fit.fit()
startSession()
