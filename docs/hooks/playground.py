"""Publish docs/crt-playground as the 3D view of the playground page."""

from pathlib import Path

from mkdocs.structure.files import File

SOURCE = Path(__file__).resolve().parents[1] / "crt-playground"
# The site keeps its assets and the documentation two folders above the 3D view.
PATHS = {"./assets/": "../../assets/", '"./docs/"': '"../../"'}
# Links leave the frame. The script connects the view to the session of the playground page.
PAGE = {
    "<head>": '<head>\n  <base target="_top">',
    "<body>": '<body>\n  <script src="../../assets/playground-3d.js"></script>',
}


def on_files(files, config):
    for path in sorted(SOURCE.rglob("*")):
        name = path.relative_to(SOURCE)
        # The runtime folder and the .mjs tools run the view without the site.
        if path.is_dir() or name.parts[0] == "runtime" or name.match("*.mjs") and len(name.parts) == 1:
            continue
        uri = f"playground/3d/{name.as_posix()}"
        if len(name.parts) > 1:
            files.append(File.generated(config, uri, abs_src_path=str(path)))
            continue
        text = path.read_text(encoding="utf-8")
        for old, new in PATHS.items():
            text = text.replace(old, new)
        for old, new in PAGE.items() if path.suffix == ".html" else ():
            if text.count(old) != 1:
                raise ValueError(f"{path} must contain {old} one time.")
            text = text.replace(old, new)
        files.append(File.generated(config, uri, content=text))
    return files
