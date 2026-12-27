import { V86 } from "./runtime/libv86.mjs"

async function image(name) {
  const response = await fetch(new URL("./runtime/" + name, import.meta.url))
  if (!response.ok) throw new Error("Could not load " + name)
  return { buffer: await response.arrayBuffer() }
}

// Fetch the emulator here so a failed download reaches the page like any other startup error.
async function emulator() {
  const { buffer } = await image("v86.wasm")
  try {
    return await WebAssembly.compile(buffer)
  } catch {
    return WebAssembly.compile((await image("v86-fallback.wasm")).buffer)
  }
}

const [bios, bzimage, initrd, wasm] = await Promise.all([
  image("seabios.bin"), image("bzImage"), image("initrd.gz"), emulator(),
])
const vm = new V86({
  wasm_fn: async imports => (await WebAssembly.instantiate(wasm, imports)).exports,
  bios, bzimage, initrd,
  memory_size: 128 * 1024 * 1024,
  cmdline: "quiet tsc=reliable",
  autostart: true,
  disable_keyboard: true,
  disable_mouse: true,
  disable_speaker: true,
  virtio_console: { type: "none" },
})

// The console carries terminal bytes and window sizes. Only init writes to the serial port.
let size = location.hash.slice(1).split("x").map(Number)
vm.add_listener("emulator-ready", () => vm.bus.send("virtio-console0-resize", size))
vm.add_listener("virtio-console0-output-bytes", bytes => postMessage(bytes))
vm.add_listener("serial0-output-byte", () => {
  postMessage(null)
  close()
})
onmessage = ({ data }) => {
  if (data.size) {
    size = data.size
    vm.bus.send("virtio-console0-resize", size)
  } else {
    vm.bus.send("virtio-console0-input-bytes", data)
  }
}
