// Local server for the standalone 3D CRT playground mockup.
// Serves this folder alongside the existing playground runtime and built docs.

import http from "node:http"
import fs from "node:fs"
import path from "node:path"
import { fileURLToPath } from "node:url"

const root = path.dirname(fileURLToPath(import.meta.url))
const docsDir = path.resolve(root, "..")
const mounts = [
  ["/assets/playground/", path.join(docsDir, "src/assets/playground")],
  ["/assets/fonts/", path.join(docsDir, "src/assets/fonts")],
  ["/docs/", path.join(docsDir, "site")],
  ["/", root],
]

const mimeTypes = {
  ".html": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".mjs": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".woff2": "font/woff2",
  ".wasm": "application/wasm",
  ".v86zst": "application/octet-stream",
  ".bin": "application/octet-stream",
  ".gz": "application/gzip",
  ".bz2": "application/x-bzip2",
  ".xz": "application/x-xz",
  ".txt": "text/plain; charset=utf-8",
}

function resolveFile(urlPath) {
  let decoded
  try {
    decoded = decodeURIComponent(urlPath)
  } catch {
    return null
  }
  for (const [prefix, dir] of mounts) {
    if (!decoded.startsWith(prefix)) continue
    const rel = decoded.slice(prefix.length)
    let filePath = path.resolve(dir, rel)
    if (filePath !== dir && !filePath.startsWith(dir + path.sep)) return null
    if (fs.existsSync(filePath) && fs.statSync(filePath).isDirectory()) {
      filePath = path.join(filePath, "index.html")
    }
    if (fs.existsSync(filePath) && fs.statSync(filePath).isFile()) return filePath
  }
  return null
}

const port = Number(process.env.PORT) || 4174
const server = http.createServer((request, response) => {
  const url = new URL(request.url, "http://127.0.0.1")
  if (url.pathname === "/docs") {
    response.writeHead(302, { Location: "/docs/" }).end()
    return
  }
  const filePath = resolveFile(url.pathname)
  if (!filePath) {
    response.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" }).end("Not found")
    return
  }
  const ext = path.extname(filePath).toLowerCase()
  response.writeHead(200, {
    "Content-Type": mimeTypes[ext] || "application/octet-stream",
    "Cache-Control": "no-cache",
  })
  fs.createReadStream(filePath).pipe(response)
})

server.listen(port, "127.0.0.1", () => {
  console.log(`CRT playground ready at http://127.0.0.1:${port}/`)
})
