# Playground

Try cjsh in a temporary Linux session. Select **↑ Previous** for an example or type your own command in the terminal.

<link rel="stylesheet" href="../assets/playground/xterm.css">
<div class="playground">
  <div class="screen"></div>
  <div class="session">
    <output>Starting Linux and cjsh…</output>
    <button class="previous" type="button" aria-label="Previous command" disabled>↑ Previous</button>
    <button class="restart" type="button">Restart</button>
  </div>
</div>
<script type="module" src="../assets/playground.js"></script>

## Try a pipeline

Select **↑ Previous** or press ++arrow-up++ to recall `ls | grep '[.]sh$'`. Press ++enter++ to list the shell scripts.

Press ++ctrl+r++ and type `404` to find this example in the [history](how-to/using-cjsh.md#history).
Press ++tab++ to edit it or ++enter++ to run it.

```sh
grep '^404' logs/requests.log | cut -d' ' -f2 | sort | uniq -c
```

The pipeline counts requests for each missing page. It finds two requests for `/guide` and one for `/favicon.ico`.

## Edit a script in history

Select **↑ Previous** three times in a new session to see the prime calculator.
You can also press ++ctrl+r++, type a search term, and press ++tab++ to see the code.
Change the number on the last line. Press ++enter++ to run the script.

| Search term | Last line | What it does |
| --- | --- | --- |
| `primes` | `primes 50` | Lists the prime numbers through 50. |
| `fibonacci` | `fibonacci 12` | Prints the first 12 Fibonacci numbers. |
| `vampire` | `vampire 1260` | Finds two factors that use the digits of a four-digit number, such as `1260 = 21 * 60`. |

Each script defines a function for this session. After you run the first example, try `primes 100`.

## Save the output

Type `cat he` and press ++tab++ to complete the filename. Run these commands to read the script and save its output.

```sh
cat hello.sh
./hello.sh > greetings.txt
cat greetings.txt
```

Use `help` to list the shell [builtins](reference/builtins.md). Run `busybox --list` to see the other commands.

## How it works

The [v86 emulator](https://github.com/copy/v86) runs Linux, cjsh and BusyBox in your browser.
The playground uses the development branch of cjsh. It can differ from the latest release.

- The guest has no network connection or access to your computer's files.
- **Restart** and a page reload discard your changes and restore the examples.
- Use a [local installation](how-to/quick-start.md) for Git or other programs outside the guest.

### Source and licenses

The following downloads include the source and configuration for the guest.
See the [build instructions](https://github.com/cjshell/cjsh/tree/master/.github/scripts/playground) for each component.

- Linux 6.18.71 — <a href="../assets/playground/runtime/linux-source.tar.xz" download>kernel source and configuration</a>
- BusyBox 1.38.0 — <a href="../assets/playground/runtime/busybox-1.38.0.tar.bz2" download>source</a>,
  <a href="../assets/playground/runtime/busybox.config" download>configuration</a>,
  <a href="../assets/playground/runtime/busybox-LICENSE" download>license</a>
- SeaBIOS 1.16.2 — <a href="../assets/playground/runtime/seabios-1.16.2.tar.gz" download>source and licenses</a>,
  <a href="../assets/playground/runtime/seabios.config" download>configuration</a>
- v86 — <a href="../assets/playground/runtime/v86-LICENSE" download>BSD license</a>,
  <a href="../assets/playground/runtime/v86-MIT" download>MIT notices</a>
