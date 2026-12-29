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
      await page.locator('.release-index summary').click()
      await page.locator('.release-index a').last().click()
      await expect(page.locator('.changelog h2').last()).toHaveAttribute('id', new URL(page.url()).hash.slice(1))
      const top = page.getByRole('button', { name: 'Back to top' })
      for (const y of [0, 849, 850, 2400, 1700, 2700]) {
        await page.evaluate(y => window.scrollTo({ top: y, behavior: 'instant' }), y)
        await expect(top).toBeVisible({ visible: y >= 850 })
      }
      await expect(top).toHaveCSS('background-color', 'rgb(32, 32, 36)')
      await expect(top).toHaveCSS('color', 'rgb(250, 250, 250)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(48, 48, 53)')
      await page.locator('.md-header__option label:visible').click()
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'default')
      await expect(top).toHaveCSS('background-color', 'rgb(246, 246, 248)')
      await expect(top).toHaveCSS('color', 'rgb(23, 23, 25)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(230, 230, 233)')
      await page.locator('.md-header__option label:visible').click()
      await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'slate')
      await expect(top).toHaveCSS('background-color', 'rgb(32, 32, 36)')
      await expect(top).toHaveCSS('color', 'rgb(250, 250, 250)')
      await expect(top).toHaveCSS('border-top-color', 'rgb(48, 48, 53)')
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
  await expect(page.getByRole('button', { name: 'Previous command' })).toBeDisabled()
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
  await fromHistory('primes', /primes\(\).*n % p.*primes 50/s, '2 3 5 7 11 13 17 19 23 29 31 37 41 43 47')
  await fromHistory('fibonacci', /fibonacci\(\).*a \+ b.*fibonacci 12/s, '0 1 1 2 3 5 8 13 21 34 55 89')
  await fromHistory('vampire', /vampire\(\).*digits=.*vampire 1260/s, '1260 = 21 * 60')
  await run('echo "again: $(primes 11) / $(fibonacci 4)"', 'again: 2 3 5 7 11 / 0 1 1 2')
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
  const previous = page.getByRole('button', { name: 'Previous command' })
  await previous.click()
  await expect(screen).toContainText("ls | grep '[.]sh$'")
  await expect(screen).not.toContainText('hello.sh')
  await run('', 'hello.sh')
  await previous.click()
  await expect(screen).toContainText(/hello\.sh.*ls \| grep/s)
  await previous.click()
  await expect(screen).toContainText('logs/requests.log')
  await run('', '2 /guide')
  await previous.click()
  await previous.click()
  await previous.click()
  await expect(screen).toContainText(/primes\(\).*primes 50/s)
  await page.keyboard.press('Backspace')
  await page.keyboard.press('Backspace')
  await run('11', '2 3 5 7 11')
  await expect(screen).not.toContainText('11 13 17')
  await page.setViewportSize({ width: 1440, height: 900 })
  await run('test ! -e demo && echo "reset $((2 + 3))"', 'reset 5')
  await submit('exit', 'cjsh exit')
  await expect(status).toContainText('cjsh stopped')
  await expect(previous).toBeDisabled()
})

async function expectRecording(page, filename, state) {
  await expect.poll(() => page.locator('.terminal').evaluate(element => {
    const doc = element.contentDocument
    return [doc?.URL.split('/').pop(), doc?.getAnimations()[0]?.playState]
  })).toEqual([filename, state])
}

test('all ten recordings load and update their captions and guide links', async ({ page }) => {
  await page.setViewportSize({ width: 390, height: 844 })
  await page.goto('./')
  await page.getByRole('button', { name: 'Show more demos' }).click()
  const previous = page.getByRole('button', { name: 'Show earlier demos' })
  await previous.click()
  await expect(previous).toBeDisabled()
  const choices = page.locator('.demo-controls input')
  await expect(choices).toHaveCount(10)
  for (const choice of await choices.all()) {
    const { recording, guide, description } = await choice.evaluate(el => ({ ...el.dataset }))
    await choice.locator('..').click()
    await expect(choice).toBeChecked()
    await expectRecording(page, recording.split('/').pop(), 'paused')
    await expect(page.locator('.demo-info p span')).toHaveText(description)
    await expect(page.locator('.demo-info a')).toHaveAttribute('href', guide)
  }
})

test('keyboard selection and playback survive the enlarged view', async ({ page }) => {
  await page.goto('./')
  await page.getByRole('radio', { name: 'Completions' }).press('ArrowRight')
  await expectRecording(page, 'highlighting.svg', 'paused')
  await page.getByRole('button', { name: 'Play', exact: true }).click()
  await expectRecording(page, 'highlighting.svg', 'running')
  const enlarge = page.getByRole('button', { name: 'Enlarge recording' })
  await enlarge.click()
  const dialog = page.getByRole('dialog', { name: 'Syntax highlighting' })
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
      await expect(page.locator('.demo-info p span')).toHaveText(await choices.nth(index).getAttribute('data-description'))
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

  test('autoplay and animated theme change', async ({ page }) => {
    await page.goto('./')
    await expectRecording(page, 'cjsh_recording.svg', 'running')
    await expect(page.locator('body')).toHaveCSS('transition-property', /background-color/)
    await page.locator('.md-header__option label:visible').click()
    await expect(page.locator('body')).toHaveAttribute('data-md-color-scheme', 'default')
  })
})
