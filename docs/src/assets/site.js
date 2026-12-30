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

// The theme colors fade on the body. Other transitions stop during the fade.
document.querySelector('[data-md-component="palette"]').addEventListener("change", () => {
  // Material changes this element after the fade starts. Safari then stops the fade. The style sheet sets the color scheme.
  document.querySelector('meta[name="color-scheme"]')?.remove()
  document.body.toggleAttribute("data-fading", !reducedMotion.matches)
}, true)
document.body.addEventListener("transitionend", ({ target }) => {
  if (target !== document.body || !target.hasAttribute("data-fading")) return
  target.removeAttribute("data-fading")
  // Material reads this color at the start of the fade.
  document.querySelector('meta[name="theme-color"]').content = getComputedStyle(document.querySelector(".md-header")).backgroundColor
})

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
