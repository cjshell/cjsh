// Build a pre-booted v86 VM snapshot (state.v86zst) paused before cjsh starts.
// Usage: node .github/scripts/playground/build-snapshot.mjs [runtime-dir] [cjsh-binary-override]

import fs from "node:fs"
import os from "node:os"
import path from "node:path"
import zlib from "node:zlib"
import { execFileSync } from "node:child_process"
import { fileURLToPath } from "node:url"

const scriptDir = path.dirname(fileURLToPath(import.meta.url))
const repoRoot = path.resolve(scriptDir, "../../..")
const runtimeDir = path.resolve(process.argv[2] || path.join(repoRoot, "docs/src/assets/playground/runtime"))
const cjshOverridePath = process.argv[3] ? path.resolve(process.argv[3]) : null

const { V86 } = await import(path.join(runtimeDir, "libv86.mjs"))
const MEMORY_BYTES = 80 * 1024 * 1024

const SNAPSHOT_SYNC = [
  "chmod 600 /home/web_user/.cache/cjsh/history.txt",
  "mkdir -p /home/web_user/.cache/cjsh/generated_completions",
  "chown 1000:1000 /home/web_user/.cache/cjsh/generated_completions",
  "# Signal the host when Linux finishes booting, then wait for one wake byte.",
  "printf R >/dev/ttyS0",
  "dd if=/dev/hvc0 bs=1 count=1 >/dev/null 2>&1",
  "",
].join("\n")

function patchInitScript(source) {
  const marker = "setsid sh -c"
  const index = source.indexOf(marker)
  if (index === -1) {
    throw new Error(`Could not find '${marker}' inside initrd init script.`)
  }
  return source.slice(0, index) + SNAPSHOT_SYNC + source.slice(index)
}

function buildUncompressedInitrd() {
  const raw = zlib.gunzipSync(fs.readFileSync(path.join(runtimeDir, "initrd.gz")))
  const cjshBin = cjshOverridePath ? fs.readFileSync(cjshOverridePath) : null
  const chunks = []
  let offset = 0
  let patchedInit = false
  let patchedCjsh = !cjshBin

  while (offset < raw.length) {
    if (raw.subarray(offset, offset + 6).toString("ascii") !== "070701") {
      throw new Error(`Invalid cpio magic at offset ${offset}.`)
    }
    const hdr = Buffer.from(raw.subarray(offset, offset + 110))
    const fileSize = parseInt(hdr.subarray(54, 62).toString("ascii"), 16)
    const nameSize = parseInt(hdr.subarray(94, 102).toString("ascii"), 16)
    const nameStart = offset + 110
    const nameEnd = nameStart + nameSize
    const name = raw.subarray(nameStart, nameEnd).toString("utf8").replace(/\0+$/, "")
    const dataStart = (nameEnd + 3) & ~3
    const dataEnd = dataStart + fileSize
    let data = raw.subarray(dataStart, dataEnd)
    const nextOffset = (dataEnd + 3) & ~3

    if (name === "init" || name === "./init") {
      data = Buffer.from(patchInitScript(data.toString("utf8")), "utf8")
      hdr.write(data.length.toString(16).padStart(8, "0"), 54, "ascii")
      patchedInit = true
    } else if (cjshBin && (name === "bin/cjsh" || name === "./bin/cjsh")) {
      data = cjshBin
      hdr.write(data.length.toString(16).padStart(8, "0"), 54, "ascii")
      patchedCjsh = true
    }

    chunks.push(hdr, raw.subarray(nameStart, nameEnd))
    const pad1 = (4 - ((110 + nameSize) % 4)) % 4
    if (pad1) chunks.push(Buffer.alloc(pad1))
    chunks.push(data)
    const pad2 = (4 - (data.length % 4)) % 4
    if (pad2) chunks.push(Buffer.alloc(pad2))
    offset = nextOffset
    if (name === "TRAILER!!!") break
  }

  if (!patchedInit || !patchedCjsh) {
    throw new Error(`Failed to patch initrd (init=${patchedInit}, cjsh=${patchedCjsh}).`)
  }
  return Buffer.concat(chunks)
}

async function compileEmulator() {
  try {
    return await WebAssembly.compile(fs.readFileSync(path.join(runtimeDir, "v86.wasm")))
  } catch {
    return WebAssembly.compile(fs.readFileSync(path.join(runtimeDir, "v86-fallback.wasm")))
  }
}

function compressState(rawBytes) {
  if (typeof zlib.zstdCompressSync === "function") {
    return zlib.zstdCompressSync(rawBytes, {
      params: {
        [zlib.constants.ZSTD_c_compressionLevel]: 19,
        [zlib.constants.ZSTD_c_windowLog]: 26,
      },
    })
  }
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "cjsh-snap-"))
  const rawPath = path.join(tmpDir, "state.bin")
  const zstPath = path.join(tmpDir, "state.bin.zst")
  try {
    fs.writeFileSync(rawPath, rawBytes)
    execFileSync("zstd", ["-19", "--long=26", "-f", rawPath, "-o", zstPath])
    return fs.readFileSync(zstPath)
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true })
  }
}

const initrdBuf = buildUncompressedInitrd()
const wasmMod = await compileEmulator()
const bios = { buffer: fs.readFileSync(path.join(runtimeDir, "seabios.bin")).buffer }
const bzimage = { buffer: fs.readFileSync(path.join(runtimeDir, "bzImage")).buffer }

const vm = new V86({
  wasm_fn: async imports => (await WebAssembly.instantiate(wasmMod, imports)).exports,
  bios,
  bzimage,
  initrd: { buffer: initrdBuf.buffer.slice(initrdBuf.byteOffset, initrdBuf.byteOffset + initrdBuf.byteLength) },
  memory_size: MEMORY_BYTES,
  cmdline: "quiet tsc=reliable",
  autostart: true,
  disable_keyboard: true,
  disable_mouse: true,
  disable_speaker: true,
  virtio_console: { type: "none" },
})

try {
  const stateBuf = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error("Timed out while booting Linux for snapshot capture.")), 45_000)
    vm.add_listener("serial0-output-byte", byte => {
      if (byte !== 82) return
      // Wait briefly so dd enters a blocking read on /dev/hvc0 before saving VM state.
      setTimeout(async () => {
        try {
          await vm.stop()
          const saved = await vm.save_state()
          clearTimeout(timer)
          resolve(saved)
        } catch (error) {
          clearTimeout(timer)
          reject(error)
        }
      }, 150)
    })
  })

  const rawBytes = Buffer.from(stateBuf)
  const zstPayload = compressState(rawBytes)

  // Confirm that v86's built-in zstd decoder reproduces the exact snapshot bytes.
  const verified = vm.zstd_decompress(rawBytes.byteLength, new Uint8Array(zstPayload))
  if (Buffer.compare(Buffer.from(verified), rawBytes) !== 0) {
    throw new Error("v86 zstd_decompress verification failed.")
  }

  const header = Buffer.alloc(8)
  header.writeUInt32LE(rawBytes.byteLength, 0)
  header.writeUInt32LE(MEMORY_BYTES, 4)

  const outPath = path.join(runtimeDir, "state.v86zst")
  const tmpOut = `${outPath}.tmp.${process.pid}`
  fs.writeFileSync(tmpOut, Buffer.concat([header, zstPayload]))
  fs.renameSync(tmpOut, outPath)

  console.log(
    `Wrote ${outPath}: ${(zstPayload.length / 1024 / 1024).toFixed(2)} MB compressed (from ${(rawBytes.byteLength / 1024 / 1024).toFixed(2)} MB raw)`
  )
} finally {
  await vm.destroy()
}
