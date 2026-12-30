"""Build the builtin reference and the release link for MkDocs."""

import ast
import re
from pathlib import Path

import yaml
from markdown.extensions.toc import slugify

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "cjsh-core/src"
BUILTINS = SOURCE / "builtin"
METRICS = ROOT / "docs/src/metrics/report.txt"


def on_config(config):
    changelog = (ROOT / "CHANGELOG.md").read_text()
    heading = re.search(r"^## \[([0-9][^\]]*)\] - (\d{4}-\d{2}-\d{2})$", changelog, re.M)
    if not heading:
        raise ValueError("Add a dated release heading to CHANGELOG.md.")
    version, date = heading.groups()
    config.extra["release"] = version
    config.extra["release_anchor"] = slugify(f"{version} - {date}", "-")
    # Only the deployment job has the measurements. Other builds omit the home page chart.
    if METRICS.exists():
        config.extra["comparison"] = comparison(METRICS.read_text())


def comparison(report):
    """Read the shell names, average ratios, and task count from the timing table."""
    table = re.search(r"^\| Task \|.*?(?=\n\n|\Z)", report, re.M | re.S)
    if not table:
        raise ValueError("Check the timing table in the metrics report.")
    rows = [[cell.strip(" *") for cell in line.strip("|").split("|")] for line in table[0].splitlines()]
    if rows[-1][0] != "Speedup":
        raise ValueError("Check the speedup row in the metrics report.")
    ratios = [(shell, float(ratio.rstrip("×"))) for shell, ratio in zip(rows[0][1:], rows[-1][1:])]
    # The table also has a heading, a separator, and the speedup row.
    return {"tasks": len(rows) - 3, "ratios": sorted(ratios, key=lambda item: item[1]),
            "slowest": max(ratio for _, ratio in ratios)}


def builtin_help(builtins):
    # C++ and Python both join adjacent string literals in these help arrays.
    quoted = r'"(?:[^"\\]|\\.)*"'
    array = re.compile(r'\{\s*("Usage: (?:[^"\\]|\\.)*"(?:[\s,]*' + quoted + r')+,?)\s*\}')
    help_text = {}
    # Keep the shared help when a module overrides a command.
    for path in sorted(SOURCE.rglob("builtin/*.cpp")):
        source = path.read_text()
        for key, value in re.findall(r'const char\* (k\w+)\s*=\s*((?:"[^"]*"\s*)+);', source):
            source = re.sub(r'\b' + key + r'\b', lambda _: value, source)
        # The two abbreviation handlers share a file and accept long aliases.
        names = ["abbr", "unabbr"] if path.stem == "alias_abbr_commands" else [path.stem.removesuffix("_command")]
        for name in names:
            source = source.replace('"Usage: " + command_name + "', '"Usage: ' + name, 1)
        for literals in array.findall(source):
            lines = ast.literal_eval("(" + literals + ")")
            name = lines[0].split()[1]
            help_text.setdefault(name, "\n".join(lines))

    # The help command also prints usage for shell syntax such as [[.
    source = (BUILTINS / "help_command.cpp").read_text()
    for literals in re.findall(r'std::cout\s*<<\s*((?:' + quoted + r'\s*)+);', source):
        usage = ast.literal_eval("(" + literals + ")").rstrip("\n")
        if not usage.startswith("Usage: "):
            continue
        name = usage.split()[1]
        if name in builtins:
            help_text.setdefault(name, usage)

    for alias, name in {".": "source", "bye": "exit", "quit": "exit", "typeset": "declare",
                        "abbreviate": "abbr", "unabbreviate": "unabbr",
                        "readarray": "mapfile"}.items():
        help_text[alias] = help_text[name].replace("Usage: " + name, "Usage: " + alias, 1)

    # These commands construct their help at runtime or treat --help as an operand.
    selectors = re.findall(r'''CJSH_ULIMIT_SUPPORTED\(\w+,\s*'(.)',\s*"([^"]+)",\s*"([^"]+)"''',
                           (BUILTINS / "ulimit_command.cpp").read_text())
    for flag, option, description in selectors:
        help_text["ulimit"] += f"\n  -{flag}, --{option}    {description}"
    help_text["ulimit"] += "\nAvailable resources depend on the operating system."
    help_text["type"] += """
  -a       List all matching command types.
  -f       Skip only functions in native and Bash modes.
  -p, -P   Search executable paths.
  -t       Print the command type only."""
    help_text["which"] += """
  -a       List all matches.
  -s       Check silently and return the exit status."""
    help_text["cjshopt"] = "Usage: cjshopt SUBCOMMAND [OPTIONS]\nConfigure shell behavior and interactive editing."
    help_text["shopt"] = """Usage: shopt [-pqsu] [-o] [NAME ...]
  -p  Print commands that restore the current settings.
  -q  Check the settings silently.
  -s  Enable named options or list enabled options.
  -u  Disable named options or list disabled options.
  -o  Use the options from set -o."""
    tests = """Check a file, string, or integer expression.
  -e, -a                       Check whether a path exists.
  -f, -d, -s                   Check for a regular file, directory, or nonzero size.
  -r, -w, -x                   Check read, write, or execute access.
  -L, -h                       Check for a symbolic link.
  -p, -S                       Check for a FIFO or socket.
  -b, -c                       Check for a block or character device.
  -u, -g, -k                   Check the setuid, setgid, or sticky bit.
  -O, -G                       Check for the effective user or group as owner.
  -N                           Check for changes since the last read.
  -t FD                        Check whether FD refers to a terminal.
  -ef, -nt, -ot                Compare file identity, newer time, or older time.
  -z STRING, -n STRING         Check for empty or nonempty strings.
  =, ==, !=, '<', '>'          Compare strings. Quote the angle brackets.
  -eq, -ne, -lt, -le, -gt, -ge  Compare integers.
  ! EXPRESSION                 Negate the result.
  -a, -o                       Combine two expressions with AND or OR."""
    help_text["test"] = "Usage: test EXPRESSION\n" + tests
    help_text["["] = "Usage: [ EXPRESSION ]\n" + tests
    for path in sorted(SOURCE.rglob("builtin/builtin-help.yml")):
        help_text.update(yaml.safe_load(path.read_text()))
    return {key: text for key, text in help_text.items() if key in builtins}


def on_page_markdown(markdown, page, **kwargs):
    if page.file.src_uri == "reference/language-compatibility.md":
        if METRICS.exists():
            return markdown.replace("<!-- README measurements -->", METRICS.read_text())
    if page.file.src_uri != "reference/builtins.md":
        return markdown
    names = set()
    for path in SOURCE.rglob("builtin/*.cpp"):
        for count, body in re.findall(r'array<BuiltinEntry,\s*(\d+)>\s+kBuiltins\s*=\s*\{\{(.*?)\}\};',
                                      path.read_text(), re.S):
            table = re.findall(r'^\s*\{"([^"\s]+)"', body, re.M)
            if len(table) != int(count) or len(set(table)) != len(table):
                raise ValueError(f"Check the builtin count and names in {path}.")
            names.update(table)
    examples = yaml.safe_load(Path(__file__).with_name("builtin-examples.yml").read_text())
    for path in sorted(SOURCE.rglob("builtin/builtin-examples.yml")):
        examples.update(yaml.safe_load(path.read_text()))
    help_text = builtin_help(names)
    if set(names) != examples.keys() or set(names) != help_text.keys():
        raise ValueError(f"Check builtin examples {set(names) ^ examples.keys()} and help {set(names) ^ help_text.keys()}.")
    parts = [markdown]
    for name in sorted(names):
        example, status = examples[name]
        anchor = {".": "dot", ":": "colon", "[": "bracket"}.get(name, name)
        parts.extend([f"## {name} {{#{anchor}}}", f"```{{.text .no-copy}}\n{help_text[name]}\n```",
                      f"```sh title=\"Example\"\n{example}\n```", f"**Exit status**  \n{status}"])
    return "\n\n".join(parts)
