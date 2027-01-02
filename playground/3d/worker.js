// Snapshot-backed v86 Web Worker for the cjsh playground.
// Loads a pre-booted Linux 6.18.71 VM snapshot (state.v86zst) when present for ~200ms boot
// and ~140ms in-memory restarts, and falls back to cold-booting bzImage + initrd.gz otherwise.

import { V86 } from "../../assets/playground/runtime/libv86.mjs"

async function fetchBuffer(url) {
  const response = await fetch(url)
  if (!response.ok) throw new Error(`Could not load ${url}`)
  return response.arrayBuffer()
}

async function fetchOptionalBuffer(url) {
  try {
    const response = await fetch(url)
    return response.ok ? await response.arrayBuffer() : null
  } catch {
    return null
  }
}

async function compileEmulator() {
  const primary = await fetchBuffer(new URL("../../assets/playground/runtime/v86.wasm", import.meta.url))
  try {
    return await WebAssembly.compile(primary)
  } catch {
    const fallback = await fetchBuffer(new URL("../../assets/playground/runtime/v86-fallback.wasm", import.meta.url))
    return WebAssembly.compile(fallback)
  }
}

const [biosBuf, packedStateBuf, wasmMod] = await Promise.all([
  fetchBuffer(new URL("../../assets/playground/runtime/seabios.bin", import.meta.url)),
  fetchOptionalBuffer(new URL("../../assets/playground/runtime/state.v86zst", import.meta.url)),
  compileEmulator(),
])

let size = location.hash.slice(1).split("x").map(Number)
let wakeTimer = 0
let bootGen = 0
let restartChain = Promise.resolve()
let vm = null

function attachCommonListeners(instance) {
  instance.add_listener("virtio-console0-output-bytes", bytes => postMessage(bytes))
  instance.add_listener("serial0-output-byte", byte => {
    // 'E' (69) from legacy snapshot init or 'x' (120) from init signals cjsh exited.
    if (byte === 69 || byte === 120) {
      postMessage(null)
    }
  })
}

if (packedStateBuf && packedStateBuf.byteLength > 8) {
  const header = new DataView(packedStateBuf, 0, 8)
  const memorySize = header.getUint32(4, true)
  // v86 restore_state() natively detects and decompresses zstd-compressed VM snapshots.
  const zstBytes = new Uint8Array(packedStateBuf, 8).slice()

  vm = new V86({
    wasm_fn: async imports => (await WebAssembly.instantiate(wasmMod, imports)).exports,
    bios: { buffer: biosBuf },
    memory_size: memorySize,
    autostart: false,
    disable_keyboard: true,
    disable_mouse: true,
    disable_speaker: true,
    virtio_console: { type: "none" },
  })
  attachCommonListeners(vm)

  const wakeGuest = gen => {
    clearTimeout(wakeTimer)
    wakeTimer = setTimeout(() => {
      if (gen !== bootGen) return
      vm.bus.send("virtio-console0-resize", size)
      // Unblock dd waiting on /dev/hvc0 so init execs cjsh -U immediately with current size.
      vm.bus.send("virtio-console0-input-bytes", new Uint8Array([10]))
    }, 35)
  }

  const restoreAndLaunch = async gen => {
    if (gen !== bootGen) return
    await vm.restore_state(zstBytes.slice().buffer)
    if (gen !== bootGen) return
    vm.run()
    wakeGuest(gen)
  }

  vm.add_listener("emulator-ready", () => {
    const gen = ++bootGen
    restartChain = restartChain.then(() => restoreAndLaunch(gen)).catch(error => {
      setTimeout(() => {
        throw error
      }, 0)
    })
  })

  onmessage = ({ data }) => {
    if (data.restart) {
      if (data.size) size = data.size
      const gen = ++bootGen
      clearTimeout(wakeTimer)
      restartChain = restartChain
        .then(async () => {
          if (gen !== bootGen) return
          await vm.stop()
          if (gen !== bootGen) return
          postMessage({ restarted: true })
          await restoreAndLaunch(gen)
        })
        .catch(error => {
          setTimeout(() => {
            throw error
          }, 0)
        })
    } else if (data.size) {
      size = data.size
      vm.bus.send("virtio-console0-resize", size)
    } else {
      vm.bus.send("virtio-console0-input-bytes", data)
    }
  }
} else {
  // Cold-boot fallback when state.v86zst is absent (for example in standard MkDocs/CI builds).
  const [bzimageBuf, initrdBuf] = await Promise.all([
    fetchBuffer(new URL("../../assets/playground/runtime/bzImage", import.meta.url)),
    fetchBuffer(new URL("../../assets/playground/runtime/initrd.gz", import.meta.url)),
  ])
  vm = new V86({
    wasm_fn: async imports => (await WebAssembly.instantiate(wasmMod, imports)).exports,
    bios: { buffer: biosBuf },
    bzimage: { buffer: bzimageBuf },
    initrd: { buffer: initrdBuf },
    memory_size: 128 * 1024 * 1024,
    cmdline: "quiet tsc=reliable",
    autostart: true,
    disable_keyboard: true,
    disable_mouse: true,
    disable_speaker: true,
    virtio_console: { type: "none" },
  })
  attachCommonListeners(vm)
  vm.add_listener("emulator-ready", () => vm.bus.send("virtio-console0-resize", size))

  onmessage = ({ data }) => {
    if (data.restart) {
      // Cold-boot fallback asks main thread to respawn the worker cleanly.
      postMessage({ respawn: true })
    } else if (data.size) {
      size = data.size
      vm.bus.send("virtio-console0-resize", size)
    } else {
      vm.bus.send("virtio-console0-input-bytes", data)
    }
  }
}
