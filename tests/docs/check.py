"""Check the rendered site, including links that MkDocs cannot see in templates."""

import json
import re
import sys
from pathlib import Path
from urllib.parse import unquote, urljoin, urlsplit

from bs4 import BeautifulSoup

sys.path.insert(0, "docs/hooks")
from reference import comparison

root = Path("docs/site").resolve()
isocline_url = "https://github.com/cjshell/isocline"
for source in ("src/edit/editline_help.c", "src/isocline.h"):
    assert isocline_url in (Path("cjsh-isocline") / source).read_text(), source
base = "https://cjshell.github.io/cjsh/"
pages = {path: BeautifulSoup(path.read_text(), "html.parser") for path in root.rglob("*.html")}
ids = {path: {tag["id"] for tag in page.select("[id]")} for path, page in pages.items()}
targets = set()
releases = pages[root / "changelog/index.html"].select(".changelog h2[id]")
latest = next((h for h in releases if re.match(r"^\d.* - \d{4}-\d{2}-\d{2}$", h.text)), None)
assert latest, "Add a dated release to the changelog."
version = "v" + latest.text.split(" - ")[0]
release_url = base + "changelog/#" + latest["id"]

for path, page in pages.items():
    page_url = base + path.relative_to(root).as_posix()
    if path != root / "playground/3d/index.html":
        links = page.select("header a.release[href]")
        assert len(links) == 1 and links[0].text.strip() == version, (path, version)
        assert urljoin(page_url, links[0]["href"]) == release_url, (path, release_url)
    for tag in page.select("[href], [src], object[data], [data-recording], [data-guide], [data-module]"):
        for attr in ("href", "src", "data", "data-recording", "data-guide", "data-module"):
            if not tag.has_attr(attr):
                continue
            link = tag[attr]
            url = urlsplit(urljoin(page_url, link))
            if url.netloc != urlsplit(base).netloc:
                continue
            assert url.path.startswith("/cjsh/"), (path, link)
            dest = (root / unquote(url.path.removeprefix("/cjsh/"))).resolve()
            if dest.is_dir():
                dest /= "index.html"
            assert dest.is_relative_to(root) and dest.is_file(), (path, link)
            if url.fragment and dest in pages:
                assert unquote(url.fragment) in ids[dest], (path, link)
            targets.add((dest, url.fragment))

assert pages[root / "how-to/editing/index.html"].find("a", href=isocline_url)
home = pages[root / "index.html"]
assert home.select_one('link[rel="canonical"]')["href"] == base
recordings = {Path(tag["data-recording"]).name for tag in home.select("[data-recording]")}
tour = "cjsh_recording.svg"
assets = {tour} | {path.name for path in Path("docs/src/demos").glob("*.svg")}
assert recordings == assets, recordings ^ assets
# The first recording on the home page is the tour at the top of the README.
assert Path(home.select_one(".terminal")["data"]).name == tour
assert f"](docs/src/{tour})" in Path("README.md").read_text(encoding="utf-8")


def pass_rate(score):
    match = re.search(r"(\d+) / (\d+) \((\d+\.\d%)\)$", score.replace(",", ""))
    assert match, score
    passed, total, rate = match.groups()
    assert rate == f"{int(passed) / int(total):.1%}", score
    return rate


compatibility = pages[root / "reference/language-compatibility/index.html"]
scores = compatibility.find(id="conformance-tests").find_next("table")
for row in scores.select("tbody tr"):
    dialect, oils, reference, yash = [cell.get_text(strip=True) for cell in row.select("td")]
    pass_rate(oils)
    if dialect == "POSIX":
        assert reference == "No comparison", reference
    else:
        pass_rate(reference)
    if yash != "No yash suite":
        pass_rate(yash)

if (root / "metrics").exists():
    for name in ("posix", "bash", "native", "bash-match", "vs-bash", "vs-zsh", "vs-fish"):
        badge = json.loads((root / "metrics" / f"{name}.json").read_text())
        assert badge["schemaVersion"] == 1 and badge["message"] in compatibility.get_text(), name

sample = """### Median elapsed time in milliseconds

| Task | cjsh | Bash | Zsh |
| --- | ---: | ---: | ---: |
| Start | 2.00 | 6.00 | 4.00 |
| Loop | 1.00 | 3.00 | 2.00 |
| **Speedup** | 1.00× | 3.00× | 2.00× |

[Download](samples.csv)
"""
assert comparison(sample) == {"tasks": 2, "ratios": [("cjsh", 1), ("Zsh", 2), ("Bash", 3)], "slowest": 3}
bars = home.select(".bars tbody tr")
assert bool(bars) == (root / "metrics").exists(), "Show the comparison only with measurements."
for bar in bars:
    ratio = bar.select_one("td").get_text(strip=True)
    assert ratio in compatibility.get_text(), ratio

index = json.loads((root / "search/search_index.json").read_text())
locations = {doc["location"] for doc in index["docs"]}
for name in ("builtins", "cjshopt"):
    article = pages[root / "reference" / name / "index.html"].article
    headings = article.select("h2")
    assert headings and "```" not in article.text, name
    label = "Exit status" if name == "builtins" else "Default"
    assert len(article.find_all("strong", string=label)) == len(headings), name
    if name == "builtins":
        type_heading = article.find("h2", id="type")
        type_help = type_heading.find_next("pre")
        assert type_help.find_previous("h2") is type_heading
        flags = [line.split() for line in type_help.get_text().splitlines()]
        descriptions = [" ".join(words[1:]) for words in flags if words[:1] == ["-f"]]
        assert descriptions == ["Skip only functions in native and Bash modes."], descriptions
        examples = article.select(".language-sh pre code")
        assert len(examples) == len(headings), "Include one example for each builtin."
        for heading, example in zip(headings, examples):
            assert example.find_previous("h2") is heading and example.text.strip(), heading.text
    for heading in headings:
        location = f"reference/{name}/#{heading['id']}"
        assert location in locations, location
    print(f"Verified {len(headings)} searchable {name} entries.")

dialect_sources = sorted(path.stem for path in Path("docs/src/reference/compatibility").glob("*.md"))
assert {"cjsh", "posix", "bash", "zsh"}.issubset(dialect_sources), dialect_sources
overview_hrefs = {
    urlsplit(urljoin(base + "reference/language-compatibility/index.html", tag["href"])).path
    for tag in compatibility.select("a[href]")
}
overview_subnav = {
    urlsplit(urljoin(base + "reference/language-compatibility/index.html", tag["href"])).path
    for tag in compatibility.select(".manual-sub a[href]")
}
for dialect in dialect_sources:
    page_path = root / f"reference/compatibility/{dialect}/index.html"
    assert page_path in pages, page_path
    expected_url_path = f"/cjsh/reference/compatibility/{dialect}/"
    assert expected_url_path in overview_hrefs, (dialect, overview_hrefs)
    assert expected_url_path in overview_subnav, (dialect, overview_subnav)
    dialect_page = pages[page_path]
    active_links = dialect_page.select('.manual-sub a[aria-current="page"]')
    assert len(active_links) == 1, dialect
    assert f"reference/compatibility/{dialect}/" in locations, dialect
print(f"Verified {len(dialect_sources)} dialect compatibility pages.")

print(f"Verified {len(pages)} pages, {len(targets)} local destinations and {len(recordings)} recordings.")
