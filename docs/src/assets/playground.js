import { Terminal } from "./playground/xterm.mjs"
import { FitAddon } from "./playground/addon-fit.mjs"
import { SerializeAddon } from "./playground/addon-serialize.mjs"

const playground = document.querySelector(".playground")
const screen = playground.querySelector(".screen")
const status = playground.querySelector("output")
const crt = document.querySelector(".crt")
const loading = crt.querySelector(".loading")
const root = document.documentElement
const encoder = new TextEncoder()

// xterm.js measures the font once, so load the font first.
await document.fonts.load('13px "Geist Mono"')
const terminal = new Terminal({
  fontFamily: '"Geist Mono", monospace',
  fontSize: 13,
  cursorBlink: !matchMedia("(prefers-reduced-motion: reduce)").matches,
  minimumContrastRatio: 4.5,
  screenReaderMode: true,
})

// The inputs of the theme switch have the final colors of their theme.
const palette = document.querySelector('[data-md-component="palette"]')
function setColors(input) {
  const style = getComputedStyle(input)
  const color = name => style.getPropertyValue(name).trim()
  const code = name => color(`--md-code-hl-${name}-color`)
  const colors = {
    black: color("--line"), red: code("special"), green: code("string"), yellow: code("number"),
    blue: code("keyword"), magenta: color("--violet"), cyan: code("function"), white: color("--ink"),
  }
  for (const [name, value] of Object.entries(colors)) colors["bright" + name[0].toUpperCase() + name.slice(1)] = value
  terminal.options.theme = {
    ...colors, brightBlack: color("--muted"), background: color("--panel"), foreground: color("--ink"),
    cursor: color("--gold"), cursorAccent: color("--panel"),
    selectionBackground: color("--signal"), selectionForeground: color("--on-signal"),
  }
}
setColors(palette.querySelector(`[data-md-color-scheme="${document.body.dataset.mdColorScheme}"]`))

// Update the terminal colors inside the view transition, or fade text with the fallback body fade.
palette.addEventListener("change", event => {
  const spans = () => [...screen.querySelectorAll(".xterm-rows span")]
  const before = spans().map(span => getComputedStyle(span).color)
  setColors(event.target)
  if (event.waitUntil) {
    event.waitUntil(new Promise(resolve => {
      const done = () => {
        rendered.dispose()
        resolve()
      }
      const rendered = terminal.onRender(done)
      // Resolve after two frames if the terminal has no dirty rows to repaint.
      requestAnimationFrame(() => requestAnimationFrame(done))
    }))
    return
  }
  const rendered = terminal.onRender(() => {
    rendered.dispose()
    const [fade] = document.body.getAnimations()
    if (!fade) return
    const { duration } = fade.effect.getComputedTiming()
    spans().forEach((span, index) => { span.animate([{ color: before[index] }, {}], duration).currentTime = fade.currentTime })
  })
}, true)

const fit = new FitAddon()
terminal.loadAddon(fit)
const contents = new SerializeAddon()
terminal.loadAddon(contents)
terminal.open(screen)
fit.fit()

let worker
let input = ""
let frame
let running
let stopped
// The 3D view, while it shows this session.
let view
// The frame of the 3D view, while it is open.
let page

// The guest offers 16 input buffers of one page each. Batch fast typing and split long pastes.
function sendInput() {
  const bytes = new Uint8Array(4096)
  const { read, written } = encoder.encodeInto(input, bytes)
  worker.postMessage(bytes.subarray(0, written), [bytes.buffer])
  input = input.slice(read)
  if (input) frame = requestAnimationFrame(sendInput)
}

function start() {
  cancelAnimationFrame(frame)
  input = ""
  worker?.terminate()
  terminal.reset()
  running = stopped = false
  status.value = loading.querySelector("output").value = "Starting Linux and cjsh…"
  // The worker owns the shell, so a busy loop cannot freeze the page.
  const url = new URL("../playground/3d/worker.js", import.meta.url)
  url.hash = terminal.cols + "x" + terminal.rows
  worker = new Worker(url, { type: "module" })
  worker.onmessage = ({ data }) => {
    if (!data) {
      stopped = true
      status.value = "cjsh stopped. Select Restart to start a new session."
      view?.onmessage({ data })
      return
    }
    if (!running) {
      running = true
      status.value = "cjsh runs in this page."
      loading.querySelector("output").value = "Drawing the monitor…"
    }
    // The 3D view starts with a copy of this terminal, so it gets only the output that follows the copy.
    terminal.write(data, () => view?.onmessage({ data }))
  }
  worker.onerror = event => {
    event.preventDefault()
    worker.terminate()
    stopped = true
    status.value = "The playground stopped with an error. Check your connection and WebAssembly support. Select Restart to try again."
    view?.onmessage({ data: null })
  }
}

terminal.onData(text => {
  // The 3D view answers the queries of the shell.
  if (view) return
  if (!input) frame = requestAnimationFrame(sendInput)
  input += text
})
terminal.onResize(({ rows, cols }) => worker.postMessage({ size: [cols, rows] }))
new ResizeObserver(() => page || fit.fit()).observe(screen)
playground.querySelector(".restart").addEventListener("click", () => {
  start()
  terminal.focus()
})
start()

function showView() {
  if (location.hash === "#3d" && root.hasAttribute("data-flat-only")) history.replaceState(null, "", location.pathname)
  const open = location.hash === "#3d" && innerWidth > 820
  root.dataset.view = open ? "3d" : "flat"
  for (const part of document.body.children) part.inert = open && part !== crt
  const wasOpen = !!page
  page?.remove()
  page = undefined
  // The loading screen covers the 3D view until showMonitor removes it.
  crt.removeAttribute("data-ready")
  if (open) {
    page = document.createElement("iframe")
    page.title = "Playground on a 3D monitor"
    page.src = new URL("../playground/3d/index.html?3d=1", import.meta.url)
    crt.prepend(page)
  } else if (wasOpen) {
    view = undefined
    fit.fit()
    terminal.focus()
  }
}

function closeView() {
  history.pushState(null, "", location.pathname)
  showView()
}

loading.querySelector("a").addEventListener("click", event => {
  event.preventDefault()
  closeView()
})

function showMonitor() {
  // playground-3d.js calls this function after each change of the classes in the 3D view.
  if (crt.hasAttribute("data-ready")) return
  crt.toggleAttribute("data-ready", true)
  checkSpeed(page)
}

function reportFailure() {
  closeView()
  status.value = "The 3D view did not load, so this page shows the flat view."
}

// Close the 3D view and do not offer it again in this tab.
function removeView() {
  root.toggleAttribute("data-flat-only", true)
  __md_set("flat-only", true, sessionStorage)
  closeView()
}

// The browser must draw at least 25 frames of the 3D view each second.
function checkSpeed(page) {
  const times = []
  let first, last
  requestAnimationFrame(function sample(now) {
    if (!page.isConnected) return
    if (last) times.push(now - last)
    first ??= now
    last = now
    if (times.length < 20 || now - first < 3000) return requestAnimationFrame(sample)
    // One long pause, such as a hidden tab, does not change the median.
    if (times.sort((a, b) => a - b)[times.length >> 1] <= 40) return
    removeView()
    status.value = "The 3D view is slow in this browser, so this page shows the flat view."
  })
}

// playground-3d.js uses these functions.
window.playground = {
  // The result has the interface of the worker.
  connect(...size) {
    const port = {
      postMessage(data) {
        if (data.restart) {
          start()
          port.onmessage({ data: { restarted: true } })
        } else if (data.size) {
          terminal.resize(...data.size)
        } else {
          worker.postMessage(data)
        }
      },
      terminate() {},
    }
    terminal.resize(...size)
    terminal.write("", () => {
      view = port
      const data = contents.serialize()
      if (data) port.onmessage({ data })
      if (stopped) port.onmessage({ data: null })
    })
    return port
  },
  ready: showMonitor,
  fail: reportFailure,
  close: closeView,
  remove: removeView,
}
addEventListener("hashchange", showView)
showView()
