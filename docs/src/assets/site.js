const search = document.querySelector(".md-search")
const query = search.querySelector(".md-search__input")
search.setAttribute("aria-label", "Search documentation")
for (const toggle of document.querySelectorAll("button[data-toggle]")) {
  toggle.addEventListener("click", () => {
    document.getElementById(toggle.dataset.toggle).click()
    if (toggle.dataset.toggle === "__search") query.focus()
  })
}

// Material treats the first search label as the opener. Our first label is the backdrop.
search.addEventListener("click", event => {
  if (!event.target.matches(".md-search__overlay, .md-search__scrollwrap, .md-search__output")) return
  const toggle = document.getElementById("__search")
  if (!toggle.checked) return
  event.preventDefault()
  event.stopPropagation()
  if (search.contains(document.activeElement)) document.activeElement.blur()
  toggle.click()
}, true)

const drawer = document.querySelector("#__drawer")
drawer.addEventListener("change", () => {
  const target = drawer.checked ? ".manual" : "header"
  document.querySelector(target + ' [data-toggle="__drawer"]').focus()
})

// Material wraps each copy button in a navigation landmark.
document$.subscribe(() => {
  for (const actions of document.querySelectorAll(".md-code__nav")) {
    actions.setAttribute("role", "presentation")
  }
})

const backToTop = document.querySelector(".back-to-top")
const footer = document.querySelector(".md-footer")
function updateBackToTop() {
  backToTop.hidden = window.scrollY < window.innerHeight
  // The button stops above the footer, so that it does not cover the links there.
  backToTop.style.translate = `0 ${Math.min(0, footer.getBoundingClientRect().top - window.innerHeight)}px`
}
window.addEventListener("scroll", updateBackToTop, { passive: true })
window.addEventListener("resize", updateBackToTop)
updateBackToTop()

const reducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)")
backToTop.addEventListener("click", () => {
  document.querySelector(".wordmark").focus({ preventScroll: true })
  window.scrollTo({ top: 0, behavior: reducedMotion.matches ? "instant" : "smooth" })
  updateBackToTop()
})

{
  const palette = document.querySelector('[data-md-component="palette"]')
  const paletteInputs = [...palette.querySelectorAll('input[name="__palette"]')]
  const supportsViewTransition = typeof document.startViewTransition === "function"
  if (!supportsViewTransition) document.documentElement.toggleAttribute("data-theme-fade", true)

  function updateThemeColor() {
    document.querySelector('meta[name="theme-color"]').content = getComputedStyle(document.querySelector(".md-header")).backgroundColor
  }

  let applyingTheme = false
  let pendingPaletteIndex = null
  let activeThemeTransition = null

  function applyPalette(index) {
    const input = paletteInputs[index]
    if (!input) return []
    const ready = []
    const change = new Event("change", { bubbles: true })
    change.waitUntil = promise => ready.push(promise)
    applyingTheme = true
    try {
      input.checked = true
      input.dispatchEvent(change)
    } finally {
      applyingTheme = false
    }
    updateThemeColor()
    return ready
  }

  function transitionTheme(index, button) {
    const rect = (button ?? palette.querySelector("label:not([hidden])"))?.getBoundingClientRect()
    const x = rect && rect.width ? rect.left + rect.width / 2 : innerWidth / 2
    const y = rect && rect.height ? rect.top + rect.height / 2 : innerHeight / 2
    const maxRadius = Math.hypot(Math.max(x, innerWidth - x), Math.max(y, innerHeight - y))
    pendingPaletteIndex = index
    // Material updates this element on change. The style sheet already sets the color scheme.
    document.querySelector('meta[name="color-scheme"]')?.remove()
    const transition = document.startViewTransition(async () => {
      const ready = applyPalette(index)
      if (pendingPaletteIndex === index) pendingPaletteIndex = null
      if (ready.length) await Promise.all(ready)
    })
    activeThemeTransition = transition
    const clearPending = () => {
      if (pendingPaletteIndex === index) pendingPaletteIndex = null
      if (activeThemeTransition === transition) activeThemeTransition = null
    }
    transition.finished.then(clearPending, clearPending)
    transition.ready.then(() => {
      document.documentElement.animate(
        {
          clipPath: [
            `circle(0px at ${x}px ${y}px)`,
            `circle(${maxRadius}px at ${x}px ${y}px)`,
          ],
        },
        {
          duration: 420,
          easing: "cubic-bezier(0.22, 1, 0.36, 1)",
          fill: "both",
          pseudoElement: "::view-transition-new(root)",
        },
      )
    }).catch(() => {})
  }

  function toggleFromLabel(label) {
    const targetIndex = pendingPaletteIndex !== null
      ? (pendingPaletteIndex + 1) % paletteInputs.length
      : paletteInputs.findIndex(input => input.id === label.htmlFor)
    if (targetIndex !== -1) transitionTheme(targetIndex, label)
  }

  // Expand a circular wave from the theme button when the browser supports view transitions.
  palette.addEventListener("click", event => {
    const label = event.target.closest("label[for]")
      ?? (event.target === palette ? palette.querySelector("label:not([hidden])") : null)
    if (!label || !supportsViewTransition || reducedMotion.matches) return
    event.preventDefault()
    toggleFromLabel(label)
  })

  function isInsideActiveLabel(event) {
    if (!activeThemeTransition || event.target !== document.documentElement || reducedMotion.matches) return null
    const label = palette.querySelector("label:not([hidden])")
    if (!label) return null
    const rect = label.getBoundingClientRect()
    if (event.clientX < rect.left || event.clientX > rect.right || event.clientY < rect.top || event.clientY > rect.bottom) return null
    return label
  }

  // While a view transition captures snapshots, fast clicks on the button can target the document root.
  document.addEventListener("mousedown", event => {
    if (isInsideActiveLabel(event)) event.preventDefault()
  })
  document.addEventListener("click", event => {
    const label = isInsideActiveLabel(event)
    if (!label) return
    event.preventDefault()
    toggleFromLabel(label)
  })

  palette.addEventListener("change", event => {
    if (applyingTheme) return
    // Material changes this element after the fade starts. Safari then stops the fade. The style sheet sets the color scheme.
    document.querySelector('meta[name="color-scheme"]')?.remove()
    if (supportsViewTransition && !reducedMotion.matches) {
      event.stopImmediatePropagation()
      const targetIndex = pendingPaletteIndex !== null
        ? (pendingPaletteIndex + 1) % paletteInputs.length
        : paletteInputs.indexOf(event.target)
      if (targetIndex !== -1) transitionTheme(targetIndex)
      return
    }
    document.body.toggleAttribute("data-fading", !reducedMotion.matches)
  }, true)

  palette.addEventListener("change", () => {
    if (reducedMotion.matches) updateThemeColor()
  })

  document.body.addEventListener("transitionend", ({ target }) => {
    if (target !== document.body || !target.hasAttribute("data-fading")) return
    target.removeAttribute("data-fading")
    // Material reads this color at the start of the fade.
    updateThemeColor()
  })
}

const showcase = document.querySelector(".showcase")
if (showcase) {
  const terminal = showcase.querySelector(".terminal")
  const playback = showcase.querySelector(".playback")
  const dialog = showcase.querySelector("dialog")
  const frame = showcase.querySelector(".demo-screen")
  const progress = showcase.querySelector(".progress")
  const hint = showcase.querySelector(".demo-hint")
  const bar = showcase.querySelector(".demo-bar")
  const expand = showcase.querySelector(".expand")
  const tabs = showcase.querySelector('[role="radiogroup"]')
  const caption = showcase.querySelector(".demo-info")
  // Play the recordings in order until the reader selects one. Then repeat that recording.
  let repeat = false
  let selected = tabs.querySelector("input:checked")
  let paused = reducedMotion.matches
  // Start paused recordings on a frame that shows the command.
  let position = paused ? Number(selected.dataset.poster) : 0
  let line

  function updatePlayback() {
    playback.children[0].hidden = paused
    playback.children[1].hidden = !paused
    for (const animation of [...terminal.contentDocument?.getAnimations() || [], ...line ? [line] : []]) {
      if (paused) animation.pause()
      else animation.play()
    }
  }

  function prepareRecording() {
    // Each row of the terminal has an animation. All of them have the same duration.
    const recordingDocument = terminal.contentDocument
    const animations = recordingDocument.getAnimations()
    const [recording] = animations
    if (!recording) return
    // The animations never end. A new iteration means that the recording is complete. Use the event of one animation.
    recordingDocument.onanimationiteration = () => {
      recordingDocument.onanimationiteration = null
      if (repeat) return
      const choices = [...tabs.querySelectorAll("input")]
      select(choices[(choices.indexOf(selected) + 1) % choices.length])
    }
    line?.cancel()
    line = progress.animate({ transform: ["scaleX(0)", "scaleX(1)"] }, { ...recording.effect.getTiming(), easing: "linear" })
    // Pause before the seek. Chromium can paint the first frame after a seek in a running animation.
    updatePlayback()
    for (const animation of [...animations, line]) animation.currentTime = position
    // The page and the recording can start their animations at different times. Each document has its own clock, and
    // the clock of the recording can be late on a busy page. The browser updates both clocks before each frame.
    Promise.all([recording.ready, line.ready]).then(() => requestAnimationFrame(() => {
      if (line.playState !== "idle") line.currentTime = recording.currentTime
    }), () => {})
  }

  terminal.addEventListener("load", prepareRecording)
  // Put the other recordings in the browser cache, so that a selection does not wait for the network.
  window.addEventListener("load", () => {
    for (const { dataset } of tabs.querySelectorAll("input:not(:checked)")) {
      fetch(dataset.recording, { priority: "low" }).then(response => response.text()).catch(() => {})
    }
  })
  if (terminal.contentDocument) prepareRecording()

  function select(choice) {
    selected = choice
    selected.checked = true
    line?.cancel()
    selected.labels[0].append(progress)
    // Announce the caption only when the reader selects a recording.
    caption.ariaLive = repeat ? "polite" : "off"
    dialog.querySelector("#demo-title").textContent = selected.labels[0].textContent.trim()
    caption.querySelector("span").textContent = selected.dataset.description
    caption.querySelector("a").href = selected.dataset.guide
    position = paused ? Number(selected.dataset.poster) : 0
    terminal.setAttribute("aria-label", selected.dataset.description)
    terminal.data = selected.dataset.recording
  }

  // A click event also follows a selection with the keyboard, and a click on the current choice.
  tabs.addEventListener("click", event => {
    if (!event.target.matches("input")) return
    repeat = true
    hint.hidden = true
    if (event.target !== selected) select(event.target)
  })

  let hintTimer
  function hideHint() {
    // Keep the link while the reader points at it or has focus on it.
    if (hint.matches(":hover, :focus-within")) hintTimer = setTimeout(hideHint, 1000)
    else hint.hidden = true
  }

  // A recording looks like a terminal, so a click on it can mean that the reader wants to type.
  showcase.addEventListener("click", event => {
    if (!event.target.matches(".demo-screen, .full-recording")) return
    hint.hidden = false
    clearTimeout(hintTimer)
    hintTimer = setTimeout(hideHint, 5000)
  })

  playback.addEventListener("click", () => {
    paused = !paused
    updatePlayback()
  })

  function movePlayer(container) {
    // Moving an embedded SVG reloads its document.
    position = terminal.contentDocument?.getAnimations()[0]?.currentTime ?? position
    container.append(terminal, hint)
  }

  expand.addEventListener("click", () => {
    movePlayer(dialog.querySelector(".full-recording"))
    dialog.querySelector("form").prepend(playback)
    dialog.showModal()
  })

  dialog.addEventListener("close", () => {
    movePlayer(frame)
    bar.insertBefore(playback, expand)
  })
}
