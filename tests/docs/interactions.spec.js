const { test, expect } = require('@playwright/test')

test.afterEach(async ({ page }) => {
  expect(await page.pageErrors()).toEqual([])
})

for (const width of [1440, 390]) {
  test.describe(width + 'px', () => {
    test.use({ viewport: { width, height: 850 } })

    test('search closes on Escape and outside clicks, then opens a result', async ({ page }) => {
      await page.goto('./')
      const input = page.locator('.md-search__input')
      const toggle = page.locator('#__search')
      const opener = width === 390 ? page.getByRole('button', { name: 'Search documentation' }) : input
      async function open() {
        await opener.click()
        await expect(toggle).toBeChecked()
        await expect(input).toBeFocused()
      }
      await open()
      await input.press('Escape')
      await expect(toggle).not.toBeChecked()
      for (const value of ['', 'noSuchCjshCommand']) {
        await open()
        await input.pressSequentially(value)
        if (value) await expect(page.getByText('No matching documents', { exact: true })).toBeVisible()
        await page.mouse.click(100, 470)
        await expect(toggle).not.toBeChecked()
        await expect(input).not.toBeFocused()
      }

      const result = page.locator('.md-search-result a[href*="cjshopt/"][href$="#completion-preview"]:visible').first()
      async function findSetting() {
        await open()
        // Material searches on keyup. Enter the last character with the keyboard.
        await input.fill('completion-previe')
        await input.press('w')
        await expect(result).toBeVisible()
      }
      await findSetting()
      if (width === 1440) {
        await page.mouse.click(100, 470)
        await expect(toggle).not.toBeChecked()
        await findSetting()
      }
      await result.click()
      await expect(page.locator('#completion-preview')).toBeInViewport()
      await expect(toggle).not.toBeChecked()
    })

    test('release link, release index and persistent back to top', async ({ page }) => {
      await page.goto('./')
      const release = page.locator('header .release')
      const version = (await release.innerText()).slice(1)
      await release.click()
      await expect(page.locator('.changelog h2:target')).toContainText(version)
      const releases = page.locator('.release-index')
      await expect(releases).toBeVisible({ visible: width === 390 })
      if (width === 390) await releases.locator('summary').click()
      await (width === 390 ? releases : page.locator('.md-nav--secondary')).locator('a').last().click()
      await expect(page.locator('.changelog h2').last()).toHaveAttribute('id', new URL(page.url()).hash.slice(1))
      const top = page.getByRole('button', { name: 'Back to top' })
      for (const y of [0, 849, 850, 2400, 1700, 2700]) {
        await page.evaluate(y => window.scrollTo({ top: y, behavior: 'instant' }), y)
        await expect(top).toBeVisible({ visible: y >= 850 })
      }
      await expect(top).toHaveCSS('background-color', 'rgb(24, 27, 36)')
      await expect(top).toHaveCSS('color', 'rgb(236, 238, 244)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(42, 47, 60)')
      await page.locator('.md-header__option label:visible').click()
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'default')
      await expect(top).toHaveCSS('background-color', 'rgb(237, 238, 241)')
      await expect(top).toHaveCSS('color', 'rgb(27, 30, 39)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(214, 217, 224)')
      await page.locator('.md-header__option label:visible').click()
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'slate')
      await expect(top).toHaveCSS('background-color', 'rgb(24, 27, 36)')
      await expect(top).toHaveCSS('color', 'rgb(236, 238, 244)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(42, 47, 60)')
      await top.click()
      await expect(top).toBeHidden()
      await expect(page.locator('.wordmark')).toBeFocused()
      await expect.poll(() => page.evaluate(() => scrollY)).toBe(0)
    })

    test('theme choice survives reload and both themes fit the viewport', async ({ page }) => {
      await page.goto('./')
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'slate')
      for (const scheme of ['default', 'slate']) {
        await page.locator('.md-header__option label:visible').click()
        await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', scheme)
        await page.reload()
        await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', scheme)
        expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(width)
      }
    })
  })
}

test('keyboard navigation opens and closes the mobile drawer and follows a link', async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 600 })
  await page.goto('./')
  const opener = page.getByRole('button', { name: 'Open navigation' })
  const close = page.getByRole('button', { name: 'Close navigation' })
  await opener.press('Enter')
  await expect(close).toBeFocused()
  await close.press('Enter')
  await expect(opener).toBeFocused()
  await opener.click()
  await page.locator('.manual').getByText('Changelog').click()
  await expect(page.locator('.changelog h1')).toBeVisible()
})

test('installation tabs show the correct package and source commands', async ({ page }) => {
  await page.goto('./')
  const commands = page.locator('.tabbed-block:visible pre')
  await expect(commands).toContainText('brew install cjshell/tap/cjsh')
  await page.locator('.tabbed-labels').getByText('Arch Linux').click()
  await expect(commands).toHaveText('yay -S cjsh-bin')
  await expect(page.locator('.tabbed-block:visible p')).toContainText('yay -S cjsh')
  await page.locator('.tabbed-labels').getByText('From source').click()
  await expect(commands).toContainText('git clone https://github.com/cjshell/cjsh')
  await expect(commands).toContainText('cmake --build --preset release')
})

test('playground reports a missing emulator', async ({ page }) => {
  await page.route('**/v86.wasm', route => route.fulfill({ status: 404 }))
  await page.goto('playground/')
  await expect(page.locator('.playground output')).toContainText('stopped with an error')
})

test('playground runs pipelines, executables and interactive commands, then starts fresh', async ({ page }) => {
  test.slow() // This test boots Linux twice.
  await page.goto('playground/')
  const screen = page.locator('.playground .xterm-rows')
  const status = page.locator('.playground output')
  async function submit(command, output) {
    await page.keyboard.type(command)
    await page.keyboard.press('Enter')
    await expect(screen).toContainText(output)
  }
  async function run(command, output) {
    await submit(command, output)
    // The terminal can show output before the editor accepts the next command.
    await expect(screen).toContainText('help: f1')
  }
  async function fromHistory(query, code, output) {
    await page.keyboard.press('Control+r')
    await page.keyboard.type(query)
    await page.keyboard.press('Tab')
    await expect(screen).toContainText(code)
    await expect(screen).not.toContainText(/Unknown command:|defined but never used/)
    await run('', output)
  }
  async function expectPrompt() {
    await expect(status).toContainText('cjsh runs in this page', { timeout: 30_000 })
    await expect(screen).toContainText('Created 2024 @ Abilene Christian University')
    await expect(screen).toContainText(/Started in \d/)
    await expect(screen).toContainText('help: f1')
    await expect(screen).not.toContainText('give us a star')
    await expect(screen).not.toContainText('firstboot')
  }
  await expectPrompt()
  await page.locator('.playground .screen').click()
  await page.keyboard.press('ArrowUp')
  await expect(screen).toContainText("ls | grep '[.]sh$'")
  await run('', 'hello.sh')
  await fromHistory('404', 'logs/requests.log', '2 /guide')
  await fromHistory('primes', /MAX=1000.*i % p.*done/s, '997')
  await fromHistory('fibonacci', /fibonacci\(\).*a \+ b.*fibonacci 12/s, '0 1 1 2 3 5 8 13 21 34 55 89')
  await fromHistory('vampire', /vampire\(\).*digits=.*vampire 1260/s, '1260 = 21 * 60')
  await run('echo "again: $(fibonacci 4)"', 'again: 0 1 1 2')
  await run('vampire 1395', '1395 = 15 * 93')
  await run('size=$(stty size); echo "uid-$(id -u)"', 'uid-1000')
  await page.setViewportSize({ width: 560, height: 900 })
  await run('test "$size" != "$(stty size)" && echo resized-$?', 'resized-0')
  await page.setViewportSize({ width: 1440, height: 900 })
  await run('echo "$((6 * 7)) $(echo nested)"', '42 nested')
  await run('source hello.sh', 'Hello, WebAssembly')
  await run("ls | grep '^hello' | sed 's/^/found: /'", 'found: hello.sh')
  await run("mkdir demo && printf 'pear\\napple\\npear\\n' > demo/fruit && echo wrote-$?", 'wrote-0')
  await run('sort demo/fruit | uniq | paste -sd, -', 'apple,pear')
  await run("printf '#!/bin/cjsh\\necho ran $((6 * 7))\\n' > demo/run && echo saved-$?", 'saved-0')
  await run('chmod +x demo/run && ./demo/run', 'ran 42')
  await run('echo "subshell $(cat demo/fruit | wc -l)"', 'subshell 3')
  // Paste across the guest's 4096-byte buffer with a two-byte character at the boundary.
  await submit('stty raw -echo; echo "paste-$?"; head -c 4100 >demo/text; stty sane; tail -c 5 demo/text', 'paste-0')
  await page.locator('.playground textarea').evaluate(textarea => {
    const clipboardData = new DataTransfer()
    clipboardData.setData('text/plain', 'a'.repeat(4095) + 'é-ok')
    const event = new Event('paste', { bubbles: true, cancelable: true })
    textarea.dispatchEvent(Object.assign(event, { clipboardData }))
  })
  await expect(screen).toContainText('é-ok')
  await expect(screen).toContainText('help: f1')
  await run('nosuchcommand', 'command not found')
  await run('./hello.sh | tr a-z A-Z', 'HELLO, WEBASSEMBLY')
  await submit('echo "r$((1 + 0))"; read -r reply; echo "got $reply"', 'r1')
  await run('answer', 'got answer')
  // Ctrl-U removes the line. Ctrl-W removes one word.
  await submit('echo "r$((1 + 1))"; read -r reply; echo "edited [$reply]"', 'r2')
  await page.keyboard.type('wrong')
  await page.keyboard.press('Control+u')
  await page.keyboard.type('two words')
  await page.keyboard.press('Control+w')
  await run('right', 'edited [two right]')
  // Ctrl-C ends read. The prompt returns and the rest of the line does not run.
  await submit('echo "r$((1 + 2))"; read -r reply; echo "not $((40 + 2))"', 'r3')
  await page.keyboard.press('Control+c')
  await expect(screen).toContainText('help: f1')
  await run('echo "interrupted $((6 * 7))"', 'interrupted 42')
  await expect(screen).not.toContainText('not 42')
  // A busy loop must not stop the page from starting a new session.
  await submit('echo "loop-$((1 + 3))"; while true; do :; done', 'loop-4')
  await page.getByRole('button', { name: 'Restart' }).click()
  await expect(screen).not.toContainText('nested')
  await expectPrompt()
  await page.setViewportSize({ width: 390, height: 844 })
  const previous = () => page.keyboard.press('ArrowUp')
  await previous()
  await expect(screen).toContainText("ls | grep '[.]sh$'")
  await expect(screen).not.toContainText('hello.sh')
  await run('', 'hello.sh')
  await previous()
  await expect(screen).toContainText(/hello\.sh.*ls \| grep/s)
  await previous()
  await expect(screen).toContainText('logs/requests.log')
  await run('', '2 /guide')
  await previous()
  await previous()
  await previous()
  await expect(screen).toContainText(/MAX=1000.*for p in \$primes/s)
  await previous()
  await expect(screen).toContainText(/fibonacci\(\).*fibonacci 12/s)
  await page.keyboard.press('Backspace')
  await page.keyboard.press('Backspace')
  await run('5', '0 1 1 2 3')
  await expect(screen).not.toContainText('0 1 1 2 3 5')
  await page.setViewportSize({ width: 1440, height: 900 })
  await run('test ! -e demo && echo "reset $((2 + 3))"', 'reset 5')
  await submit('exit', 'cjsh exit')
  await expect(status).toContainText('cjsh stopped')
})

// The test image has no graphics processor. Set its name, and set the time between two frames.
async function setGraphics(page, name, milliseconds) {
  await page.addInitScript(({ name, milliseconds }) => {
    const { getContext } = HTMLCanvasElement.prototype
    HTMLCanvasElement.prototype.getContext = function (type, options) {
      if (options?.failIfMajorPerformanceCaveat && !name) return null
      return getContext.call(this, type, { ...options, failIfMajorPerformanceCaveat: false })
    }
    const { getParameter } = WebGL2RenderingContext.prototype
    WebGL2RenderingContext.prototype.getParameter = function (key) {
      const { UNMASKED_RENDERER_WEBGL } = this.getExtension('WEBGL_debug_renderer_info') ?? {}
      return [this.RENDERER, UNMASKED_RENDERER_WEBGL].includes(key) ? name : getParameter.call(this, key)
    }
    // The tests do not examine the image, and drawing is slow here.
    for (const draw of ['drawArrays', 'drawArraysInstanced', 'drawElements', 'drawElementsInstanced']) {
      WebGL2RenderingContext.prototype[draw] = () => {}
    }
    if (self !== top) return
    const request = window.requestAnimationFrame
    let last, time = 0
    window.requestAnimationFrame = callback => request(now => {
      if (now !== last) time += milliseconds
      last = now
      callback(time)
    })
  }, { name, milliseconds })
}

// The 3D view comes from docs/crt-playground. It must show the session of the playground page.
test('a change between the 3D and the flat playground keeps the session', async ({ browserName, page }) => {
  test.skip(browserName === 'firefox', 'Firefox has no WebGL in the test image.')
  test.slow() // The browser draws the 3D view without a graphics processor.
  await setGraphics(page, 'Test GPU', 16)
  // Hold the emulator binary until the test checks the loading screen.
  let start
  const held = new Promise(resolve => { start = resolve })
  await page.route('**/v86.wasm', async route => {
    await held
    await route.continue()
  })
  await page.goto('how-to/quick-start/')
  await expect(page.locator('.menu a')).toHaveText(['Playground', 'Quick start', 'Install'])
  await page.locator('.menu').getByRole('link', { name: 'Playground' }).click()
  await expect(page).toHaveURL(/playground\/#3d$/)
  const monitor = page.frameLocator('.crt iframe')
  const flat = page.locator('.playground .xterm-rows')
  const loading = page.locator('.loading')
  try {
    await expect(loading).toBeVisible()
  } finally {
    start()
  }
  await expect(monitor.locator('.xterm-rows')).toContainText('help: f1', { timeout: 60_000 })
  await expect(loading).toBeHidden({ timeout: 60_000 })
  await expect(monitor.locator('.webgl-layer canvas')).toBeVisible()
  await monitor.locator('.screen textarea').focus()
  await page.keyboard.type('name=carried; echo "3d-$((40 + 2))"')
  await page.keyboard.press('Enter')
  await expect(monitor.locator('.xterm-rows')).toContainText('3d-42')
  await page.keyboard.type('echo "flat-$name')
  await expect(monitor.locator('.xterm-rows')).toContainText('flat-$name')

  // The click removes the frame, so it must occur after this call ends.
  await monitor.getByRole('button', { name: 'Flat view' }).evaluate(button => { setTimeout(() => button.click()) })
  await expect(page).toHaveURL(/playground\/$/)
  await expect(page.locator('.crt')).toBeHidden()
  await expect(flat).toContainText('3d-42')
  await page.keyboard.type('-$((1 + 1))"')
  await page.keyboard.press('Enter')
  await expect(flat).toContainText('flat-carried-2')
  await expect(flat).toContainText('help: f1')

  await page.getByRole('link', { name: '3D view' }).click()
  await expect(monitor.locator('.xterm-rows')).toContainText('flat-carried-2')
  await page.goBack()
  await expect(flat).toContainText('flat-carried-2')
})

test('scrolling in the 3D playground scrolls the focused terminal and zooms only when unfocused', async ({ browserName, page }) => {
  test.skip(browserName === 'firefox', 'Firefox has no WebGL in the test image.')
  test.slow() // The browser draws the 3D view without a graphics processor.
  await setGraphics(page, 'Test GPU', 16)
  await page.goto('playground/#3d')
  const monitor = page.frameLocator('.crt iframe')
  const rows = monitor.locator('.xterm-rows')
  const screen = monitor.locator('.crt-screen-shell .screen')
  const loading = page.locator('.loading')
  await expect(rows).toContainText('help: f1', { timeout: 60_000 })
  await expect(loading).toBeHidden({ timeout: 60_000 })

  const waitFrames = () => monitor.locator('body').evaluate(() => new Promise(resolve => {
    requestAnimationFrame(() => requestAnimationFrame(() => requestAnimationFrame(resolve)))
  }))
  const cameraDistance = () => monitor.locator('body').evaluate(() => window.__crtCameraState().distance)

  const box = await screen.boundingBox()
  const centerX = box.x + box.width / 2
  const centerY = box.y + box.height / 2

  await page.mouse.click(centerX, centerY)
  await expect(monitor.locator('.screen textarea')).toBeFocused()
  await page.keyboard.type('i=1; while [ $i -le 80 ]; do echo "SCROLL-$i"; i=$((i + 1)); done')
  await page.keyboard.press('Enter')
  await expect(rows).toContainText('SCROLL-80')

  const initialDistance = await cameraDistance()

  // Scrolling over the focused terminal scrolls the terminal without zooming the camera.
  await page.mouse.move(centerX, centerY)
  for (let i = 0; i < 4; i++) await page.mouse.wheel(0, -240)
  await expect(rows).not.toContainText('SCROLL-80')
  await waitFrames()
  expect(Math.abs((await cameraDistance()) - initialDistance)).toBeLessThan(0.01)

  // Scrolling back to and past the bottom does not zoom the camera.
  for (let i = 0; i < 8; i++) await page.mouse.wheel(0, 240)
  await expect(rows).toContainText('SCROLL-80')
  await waitFrames()
  expect(Math.abs((await cameraDistance()) - initialDistance)).toBeLessThan(0.01)

  // Scrolling outside the glass while focused still scrolls the terminal without zooming.
  await page.mouse.move(120, 420)
  for (let i = 0; i < 4; i++) await page.mouse.wheel(0, -240)
  await expect(rows).not.toContainText('SCROLL-80')
  await waitFrames()
  expect(Math.abs((await cameraDistance()) - initialDistance)).toBeLessThan(0.01)

  // Clicking outside the monitor unfocuses the terminal so scrolling over the glass zooms the camera.
  await page.mouse.click(120, 420)
  await expect(monitor.locator('.screen textarea')).not.toBeFocused()
  await page.mouse.move(centerX, centerY)
  const beforeUnfocusedRows = await rows.textContent()
  await page.mouse.wheel(0, 480)
  await expect.poll(cameraDistance).toBeGreaterThan(initialDistance + 0.1)
  const zoomedOutDistance = await cameraDistance()
  expect(await rows.textContent()).toBe(beforeUnfocusedRows)

  for (let i = 0; i < 3; i++) await page.mouse.wheel(0, -480)
  await expect.poll(cameraDistance).toBeLessThan(zoomedOutDistance - 0.1)
  expect(await rows.textContent()).toBe(beforeUnfocusedRows)

  // Scrolling outside the glass while unfocused also zooms the camera.
  const beforeOutsideZoom = await cameraDistance()
  await page.mouse.move(120, 420)
  for (let i = 0; i < 2; i++) await page.mouse.wheel(0, 480)
  await expect.poll(cameraDistance).toBeGreaterThan(beforeOutsideZoom + 0.1)
  expect(await rows.textContent()).toBe(beforeUnfocusedRows)
})

test('the loading screen of the 3D view stays until the shell starts and links to the flat view', async ({ browserName, page }) => {
  test.skip(browserName === 'firefox', 'Firefox has no WebGL in the test image.')
  test.slow()
  await setGraphics(page, 'Test GPU', 16)
  let start
  const held = new Promise(resolve => { start = resolve })
  await page.route('**/v86.wasm', async route => {
    await held
    await route.continue()
  })
  await page.goto('playground/#3d')
  const loading = page.locator('.loading')
  await expect(page.frameLocator('.crt iframe').locator('.webgl-layer canvas')).toBeAttached({ timeout: 60_000 })
  await expect(loading).toBeVisible()
  await expect(loading.locator('output')).toHaveText('Starting Linux and cjsh…')
  await loading.getByRole('link', { name: 'Flat view' }).click()
  await expect(page).toHaveURL(/playground\/$/)
  await expect(loading).toBeHidden()
  await page.getByRole('link', { name: '3D view' }).click()
  await expect(loading).toBeVisible()
  start()
  await expect(loading).toBeHidden({ timeout: 60_000 })
  await expect(page).toHaveURL(/playground\/#3d$/)
})

test('a 3D view that does not load shows the flat playground', async ({ browserName, page }) => {
  test.skip(browserName === 'firefox', 'Firefox has no WebGL in the test image.')
  await setGraphics(page, 'Test GPU', 16)
  await page.route('**/three.core.min.js', route => route.abort())
  await page.goto('playground/#3d')
  await expect(page).toHaveURL(/playground\/$/)
  await expect(page.locator('.loading')).toBeHidden()
  await expect(page.locator('.playground .xterm-rows')).toContainText('help: f1', { timeout: 60_000 })
})

test('a browser that draws the 3D view slowly shows the flat playground', async ({ browserName, page }) => {
  test.skip(browserName === 'firefox', 'Firefox has no WebGL in the test image.')
  test.slow()
  await setGraphics(page, 'Test GPU', 100)
  await page.goto('playground/#3d')
  await expect(page.locator('.crt iframe')).toHaveCount(1)
  await expect(page).toHaveURL(/playground\/$/, { timeout: 90_000 })
  await expect(page.locator('.playground .xterm-rows')).toContainText('help: f1', { timeout: 60_000 })
  await expect(page.getByRole('link', { name: '3D view' })).toBeHidden()
  // The page does not try the 3D view again.
  await page.locator('.menu').getByRole('link', { name: 'Playground' }).click()
  await page.reload()
  await expect(page).toHaveURL(/playground\/$/)
  await expect(page.getByRole('button', { name: 'Restart' })).toBeVisible()
  await expect(page.locator('.crt iframe')).toHaveCount(0)
  await expect(page.getByRole('link', { name: '3D view' })).toBeHidden()
})

for (const name of ['', 'SwiftShader driver']) {
  test(`${name || 'no graphics processor'} › the page never offers the 3D view`, async ({ page }) => {
    await setGraphics(page, name, 16)
    await page.goto('playground/3d/')
    await expect(page).toHaveURL(/playground\/$/)
    await expect(page.locator('.playground .xterm-rows')).toBeVisible()
    await expect(page.locator('.crt iframe')).toHaveCount(0)
    await expect(page.getByRole('link', { name: '3D view' })).toBeHidden()
  })
}

test('a small screen shows the flat playground', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 })
  await page.goto('playground/#3d')
  await expect(page.locator('.playground output')).toBeVisible()
  await expect(page.locator('.playground .xterm-rows')).toBeVisible()
  await expect(page.locator('.crt iframe')).toHaveCount(0)
  await expect(page.getByRole('link', { name: '3D view' })).toBeHidden()
})

async function expectRecording(page, filename, state) {
  await expect.poll(() => page.locator('.terminal').evaluate(element => {
    const doc = element.contentDocument
    return [doc?.URL.split('/').pop(), doc?.getAnimations()[0]?.playState]
  })).toEqual([filename, state])
}

// The choices must look like the controls of the terminal, so they share its frame.
for (const width of [320, 390, 1240, 1440]) {
  test(`${width}px › the recording choices are visible inside the terminal frame`, async ({ page }) => {
    await page.setViewportSize({ width, height: 900 })
    await page.goto('./')
    const box = locator => locator.evaluate(el => el.getBoundingClientRect().toJSON())
    const frame = await box(page.locator('.demo-frame'))
    const screen = await box(page.locator('.demo-screen'))
    await expect(page.getByRole('heading', { name: 'Choose a demo' })).toBeVisible()
    expect((await box(page.locator('.demo-controls'))).top - screen.bottom).toBeLessThan(8)
    for (const choice of await page.locator('.demo-controls :is(label, h2, button)').all()) {
      const { left, right, top, bottom } = await box(choice)
      expect(left).toBeGreaterThanOrEqual(frame.left)
      expect(right).toBeLessThanOrEqual(frame.right)
      expect(top).toBeGreaterThan(screen.bottom)
      expect(bottom).toBeLessThanOrEqual(frame.bottom)
      expect(await choice.evaluate(el => el.scrollWidth <= el.clientWidth)).toBe(true)
      // Each name stays on one line.
      expect(bottom - top).toBeLessThan(45)
    }
  })
}

test('all ten recordings load and update their captions and guide links', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 })
  await page.goto('./')
  const choices = page.locator('.demo-controls input')
  await expect(choices).toHaveCount(10)
  for (const choice of await choices.all()) {
    const { recording, guide, description } = await choice.evaluate(el => ({ ...el.dataset }))
    await choice.locator('..').click()
    await expect(choice).toBeChecked()
    await expectRecording(page, recording.split('/').pop(), 'paused')
    await expect(page.locator('.demo-info span')).toHaveText(description)
    await expect(page.locator('.demo-info a')).toHaveAttribute('href', guide)
  }
})

test('the page loads the other recordings before the reader selects one', async ({ page }) => {
  const loaded = new Set()
  page.on('requestfinished', request => loaded.add(request.url().split('/').pop()))
  await page.goto('./')
  const names = await page.locator('.demo-controls input').evaluateAll(inputs => inputs.map(el => el.dataset.recording.split('/').pop()))
  expect(names).toHaveLength(10)
  await expect.poll(() => names.filter(name => !loaded.has(name))).toEqual([])
})

test('keyboard selection and playback survive the enlarged view', async ({ page }) => {
  await page.goto('./')
  await page.getByRole('radio', { name: 'Completions' }).press('ArrowRight')
  await expectRecording(page, 'highlighting.svg', 'paused')
  await page.getByRole('button', { name: 'Play', exact: true }).click()
  await expectRecording(page, 'highlighting.svg', 'running')
  const enlarge = page.getByRole('button', { name: 'Enlarge recording' })
  await enlarge.click()
  const dialog = page.getByRole('dialog', { name: 'Highlighting' })
  await expect(dialog).toBeVisible()
  await expectRecording(page, 'highlighting.svg', 'running')
  await dialog.getByRole('button', { name: 'Pause' }).click()
  await expectRecording(page, 'highlighting.svg', 'paused')
  await page.keyboard.press('Escape')
  await expect(dialog).toBeHidden()
  await expect(page.locator('.demo-frame .terminal')).toBeVisible()
  await expectRecording(page, 'highlighting.svg', 'paused')
  await enlarge.click()
  await dialog.getByRole('button', { name: 'Close demo' }).click()
  await expect(dialog).toBeHidden()
  await expect(page.locator('.demo-bar button')).toHaveText(['Pause Play', ''])
})

test('a click on a recording offers the playground for a short time', async ({ page }) => {
  await page.clock.install()
  await page.goto('./')
  const hint = page.locator('.demo-hint')
  await expect(hint).toBeHidden()
  await page.locator('.demo-screen').click()
  await expect(hint).toBeVisible()
  await page.clock.fastForward(5000)
  await expect(hint).toBeHidden()
  await page.locator('.demo-screen').click()
  await hint.hover()
  await page.clock.fastForward(5000)
  await expect(hint).toBeVisible()
  await page.locator('.demo-controls label').last().click()
  await expect(hint).toBeHidden()
  await page.getByRole('button', { name: 'Enlarge recording' }).click()
  await page.locator('.full-recording').click()
  const link = hint.getByRole('link', { name: 'Try cjsh in the playground' })
  await expect(link).toHaveAttribute('href', /playground\/#3d$/)
  await link.click()
  await expect(page).toHaveURL(/playground\//)
})

test('the header shows the number of stars next to the GitHub logo', async ({ page }) => {
  await page.route('https://api.github.com/**', route => route.fulfill({
    json: { tag_name: 'v9', stargazers_count: 51, forks_count: 7 },
    headers: { 'access-control-allow-origin': '*' },
  }))
  await page.goto('./')
  const link = page.getByRole('link', { name: 'cjsh on GitHub' })
  await expect(link.locator('svg')).toBeVisible()
  await expect.poll(() => link.innerText()).toBe('51')
  await expect(link).toHaveAccessibleName('cjsh on GitHub Stars 51')
  await expect(link.locator('.md-source__fact--stars')).toHaveCSS('animation-name', 'none')
  await link.hover()
  await expect(link).toHaveCSS('color', 'rgb(146, 152, 170)')
  await expect(link.locator('.md-source__facts')).toHaveCSS('color', 'rgb(146, 152, 170)')
  await page.setViewportSize({ width: 390, height: 844 })
  await expect(link).toHaveAccessibleName('cjsh on GitHub')
})

for (const width of [390, 1440]) {
  test(`${width}px › the parts of each page line up`, async ({ page }) => {
    await page.setViewportSize({ width, height: 900 })
    const gutter = width === 390 ? 20 : 40
    const box = selector => page.locator(selector).first().evaluate(el => el.getBoundingClientRect().toJSON())
    const middle = ({ top, bottom }) => (top + bottom) / 2
    for (const path of ['./', 'how-to/quick-start/', '404.html']) {
      await page.goto(path)
      await page.evaluate(() => document.fonts.ready)
      expect((await box('.md-copyright')).left).toBe(gutter)
      if (width === 1440) {
        const icon = await box('.md-social a:last-child svg')
        expect(icon.right).toBeCloseTo(width - gutter, 0)
        expect(Math.abs(middle(icon) - middle(await box('.md-copyright')))).toBeLessThan(1)
      }
      if (path === '404.html') {
        // The page has no previous or next link, so the footer needs only one line.
        await expect(page.locator('.md-footer-meta')).toHaveCSS('border-top-width', '0px')
        continue
      }
      const title = page.locator('.md-footer__link--next .md-ellipsis')
      expect(await title.evaluate(el => el.scrollWidth <= el.clientWidth)).toBe(true)
      await page.locator('pre').first().hover()
      const line = await page.locator('pre > code').first().evaluate(code => {
        const range = document.createRange()
        range.selectNodeContents(code)
        return range.getClientRects()[0].toJSON()
      })
      expect(Math.abs(middle(await box('.md-code__button')) - middle(line))).toBeLessThan(1.5)
    }
    // The button to go to the top must not cover the links in the footer.
    await page.goto('how-to/editing/')
    await page.evaluate(() => scrollTo(0, document.body.scrollHeight))
    await expect(page.locator('.back-to-top')).toBeVisible()
    expect((await box('.back-to-top')).bottom).toBeLessThanOrEqual((await box('.md-footer')).top)
    await page.goto('./')
    expect((await box('.about h3 + p')).top - (await box('.about h3')).bottom).toBeCloseTo(10, 0)
  })
}

test('fast clicks on the theme button change the theme each time and select no text', async ({ page }) => {
  await page.goto('./')
  await page.locator('.md-header__option label:visible').dblclick()
  await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'slate')
  expect(await page.evaluate(() => getSelection().toString())).toBe('')
  await page.locator('.md-header__option label:visible').click()
  await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'default')
})

test('search text has contrast with the field in the light theme', async ({ page }) => {
  await page.goto('./')
  await page.locator('.md-header__option label:visible').click()
  await page.keyboard.press('/')
  await expect(page.locator('.md-search__form')).toHaveCSS('background-color', 'rgb(237, 238, 241)')
  await expect(page.locator('.md-search__input')).toHaveCSS('color', 'rgb(27, 30, 39)')
})

// A saturated color behind a full page is hard on the eyes. Use strong colors only on small parts.
test('large surfaces use quiet colors in both themes', async ({ page }) => {
  for (const path of ['./', 'how-to/quick-start/', 'playground/']) {
    await page.goto(path)
    for (const scheme of ['slate', 'default']) {
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', scheme)
      const loud = await page.evaluate(() => [...document.querySelectorAll('body, body *')].flatMap(element => {
        const { width, height } = element.getBoundingClientRect()
        const [red, green, blue, alpha = 1] = getComputedStyle(element).backgroundColor.match(/[\d.]+/g).map(Number)
        const range = Math.max(red, green, blue) - Math.min(red, green, blue)
        return width * height > innerWidth * innerHeight / 8 && alpha && range > 16 ? [`${element.className}: ${red}, ${green}, ${blue}`] : []
      }))
      expect(loud).toEqual([])
      await page.locator('.md-header__option label:visible').click()
    }
  }
})

test.describe('normal motion', () => {
  test.use({ reducedMotion: 'no-preference' })
  test('recordings play in order until the reader selects one, which then repeats', async ({ page }) => {
    await page.setViewportSize({ width: 390, height: 844 })
    await page.goto('./')
    const finish = () => page.locator('.terminal').evaluate(element => {
      const [animation] = element.contentDocument.getAnimations()
      animation.currentTime = animation.effect.getTiming().duration - 100
    })
    const iteration = () => page.locator('.terminal').evaluate(element =>
      element.contentDocument.getAnimations()[0]?.effect.getComputedTiming().currentIteration)
    const choices = page.locator('.demo-controls input')
    for (const index of [1, 2]) {
      await expectRecording(page, (await choices.nth(index - 1).getAttribute('data-recording')).split('/').pop(), 'running')
      await finish()
      await expect(choices.nth(index)).toBeChecked()
      await expect(page.locator('.demo-info span')).toHaveText(await choices.nth(index).getAttribute('data-description'))
      await expect(page.locator('label:has(:checked) .progress')).toHaveCount(1)
    }
    expect(await page.evaluate(() => window.scrollY)).toBe(0)
    await expectRecording(page, 'highlighting.svg', 'running')
    // A click on the recording that plays already also selects it.
    await choices.nth(2).locator('..').click()
    await finish()
    await expect.poll(iteration).toBe(1)
    await expect(choices.nth(2)).toBeChecked()
    await choices.nth(2).press('ArrowLeft')
    await expectRecording(page, 'completions.svg', 'running')
    await finish()
    await expect.poll(iteration).toBe(1)
    await expect(choices.nth(1)).toBeChecked()
  })

  test('the line below the selected name follows the recording', async ({ page }) => {
    await page.goto('./')
    await expectRecording(page, 'cjsh_recording.svg', 'running')
    const timing = () => page.locator('.showcase').evaluate(showcase => {
      const [recording, line] = [showcase.querySelector('.terminal').contentDocument, showcase.querySelector('.progress')]
        .map(source => source.getAnimations()[0])
      return {
        gap: Math.abs(recording.currentTime - line.currentTime),
        sameClock: recording.timeline === line.timeline,
      }
    })
    await expect.poll(async () => (await timing()).gap).toBeLessThan(100)
    expect((await timing()).sameClock).toBe(true)
  })

  test('the playground terminal updates inside the theme wave transition', async ({ page }) => {
    await page.goto('playground/')
    const text = page.locator('.playground .xterm-rows span', { hasText: 'Created' }).first()
    const screen = page.locator('.playground .screen')
    await expect(text).toHaveCSS('color', 'rgb(236, 238, 244)', { timeout: 60_000 })
    await expect(screen).toHaveCSS('background-color', 'rgb(24, 27, 36)')
    const result = await page.evaluate(async () => {
      const button = document.querySelector('.md-header__option label:not([hidden])')
      const rect = button.getBoundingClientRect()
      const start = document.startViewTransition.bind(document)
      let transition
      document.startViewTransition = callback => {
        transition = start(callback)
        return transition
      }
      button.click()
      await transition.ready
      // Let site.js schedule the clip-path wave on transition.ready.
      await new Promise(resolve => setTimeout(resolve, 0))
      const rows = document.querySelector('.playground .xterm-rows')
      const span = [...rows.querySelectorAll('span')].find(item => item.textContent.includes('Created'))
      const wave = document.getAnimations().find(animation => animation.effect?.pseudoElement === '::view-transition-new(root)')
      const keyframes = wave?.effect.getKeyframes().map(frame => frame.clipPath) ?? []
      const readyColors = {
        text: getComputedStyle(span).color,
        screen: getComputedStyle(document.querySelector('.playground .screen')).backgroundColor,
      }
      await transition.finished
      return {
        buttonCenter: [rect.left + rect.width / 2, rect.top + rect.height / 2],
        keyframes,
        readyColors,
      }
    })
    expect(result.readyColors).toEqual({
      text: 'rgb(27, 30, 39)',
      screen: 'rgb(237, 238, 241)',
    })
    expect(result.keyframes).toHaveLength(2)
    const startCircle = result.keyframes[0].match(/circle\(([\d.]+)(?:px)? at ([\d.]+)(?:px)? ([\d.]+)(?:px)?\)/)
    const endCircle = result.keyframes[1].match(/circle\(([\d.]+)(?:px)? at ([\d.]+)(?:px)? ([\d.]+)(?:px)?\)/)
    expect(startCircle).not.toBeNull()
    expect(endCircle).not.toBeNull()
    expect(Number(startCircle[1])).toBe(0)
    expect(Number(startCircle[2])).toBeCloseTo(result.buttonCenter[0], 0)
    expect(Number(startCircle[3])).toBeCloseTo(result.buttonCenter[1], 0)
    expect(Number(endCircle[1])).toBeGreaterThan(800)
    await expect(text).toHaveCSS('color', 'rgb(27, 30, 39)')
    await expect(screen).toHaveCSS('background-color', 'rgb(237, 238, 241)')
  })

  test('the theme transition expands in a circular wave from the theme button', async ({ page }) => {
    for (const path of ['./', 'how-to/quick-start/', 'changelog/']) {
      await page.goto(path)
      await page.evaluate(() => document.fonts.ready)
      if (path === 'changelog/') await page.evaluate(() => window.scrollTo(0, 600))
      const result = await page.evaluate(async () => {
        const button = document.querySelector('.md-header__option label:not([hidden])')
        const rect = button.getBoundingClientRect()
        const bx = rect.left + rect.width / 2
        const by = rect.top + rect.height / 2
        const expectedRadius = Math.hypot(Math.max(bx, innerWidth - bx), Math.max(by, innerHeight - by))
        const start = document.startViewTransition.bind(document)
        let transition
        document.startViewTransition = callback => {
          transition = start(callback)
          return transition
        }
        button.click()
        await transition.ready
        await new Promise(resolve => setTimeout(resolve, 0))
        const wave = document.getAnimations().find(animation => animation.effect?.pseudoElement === '::view-transition-new(root)')
        const keyframes = wave?.effect.getKeyframes().map(frame => frame.clipPath) ?? []
        const duration = wave?.effect.getTiming().duration
        const cssTransitions = document.getAnimations().filter(animation => animation instanceof CSSTransition).length
        await transition.finished
        return { bx, by, expectedRadius, keyframes, duration, cssTransitions }
      })
      expect(result.duration).toBe(420)
      expect(result.cssTransitions).toBe(0)
      expect(result.keyframes).toHaveLength(2)
      const startCircle = result.keyframes[0].match(/circle\(([\d.]+)(?:px)? at ([\d.]+)(?:px)? ([\d.]+)(?:px)?\)/)
      const endCircle = result.keyframes[1].match(/circle\(([\d.]+)(?:px)? at ([\d.]+)(?:px)? ([\d.]+)(?:px)?\)/)
      expect(startCircle).not.toBeNull()
      expect(endCircle).not.toBeNull()
      expect(Number(startCircle[1])).toBe(0)
      expect(Number(startCircle[2])).toBeCloseTo(result.bx, 0)
      expect(Number(startCircle[3])).toBeCloseTo(result.by, 0)
      expect(Number(endCircle[1])).toBeCloseTo(result.expectedRadius, 0)
      expect(Number(endCircle[2])).toBeCloseTo(result.bx, 0)
      expect(Number(endCircle[3])).toBeCloseTo(result.by, 0)
      await expect(page.locator('body')).not.toHaveAttribute('data-fading')
      await expect(page.locator('body')).toHaveCSS('background-color', 'rgb(247, 247, 248)')
      // Browsers use the first element. Material adds a second one.
      await expect(page.locator('meta[name="theme-color"]').first()).toHaveAttribute('content', 'rgb(247, 247, 248)')
      await page.evaluate(() => localStorage.clear())
    }
  })

  test('fast clicks on the theme button work during view transitions', async ({ page }) => {
    await page.goto('./')
    await page.locator('.md-header__option label:visible').dblclick()
    await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'slate')
    expect(await page.evaluate(() => getSelection().toString())).toBe('')
    await page.locator('.md-header__option label:visible').click()
    await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'default')
  })

  test('all parts of the page fade together when view transitions are unavailable', async ({ page }) => {
    await page.addInitScript(() => {
      Object.defineProperty(Document.prototype, 'startViewTransition', {
        configurable: true,
        value: undefined,
      })
    })
    await page.goto('./')
    await page.evaluate(() => document.fonts.ready)
    const { changed, others } = await page.evaluate(() => {
      const visible = [...document.querySelectorAll('body, .md-container *')].filter(element => element.checkVisibility())
      const colors = () => visible.map(element => {
        const { color, backgroundColor, borderTopColor, borderBottomColor, fill } = getComputedStyle(element)
        return [element.className, color, backgroundColor, borderTopColor, borderBottomColor, fill].join()
      })
      const before = colors()
      document.querySelector('.md-header__option label:not([hidden])').click()
      const fades = document.body.getAnimations()
      for (const fade of fades) {
        fade.pause()
        fade.currentTime = 0
      }
      // At the start of the fade, each part must still have its old colors.
      const after = colors()
      const others = document.getAnimations().filter(animation => animation instanceof CSSTransition && animation.effect.target !== document.body)
      for (const fade of fades) fade.play()
      return { changed: after.filter((color, index) => color !== before[index]), others: others.length }
    })
    expect(changed).toEqual([])
    expect(others).toBe(0)
    await expect(page.locator('body')).not.toHaveAttribute('data-fading')
    await expect(page.locator('body')).toHaveCSS('background-color', 'rgb(247, 247, 248)')
    // Browsers use the first element. Material adds a second one.
    await expect(page.locator('meta[name="theme-color"]').first()).toHaveAttribute('content', 'rgb(247, 247, 248)')
  })
})
