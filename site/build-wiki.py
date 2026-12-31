"""Render the repository handbook for GitHub Pages with Python-Markdown."""
from html import escape
from pathlib import Path
import re
import sys

import markdown

source = Path("docs/wiki")
dest = Path(sys.argv[1]) / "wiki"
dest.mkdir(exist_ok=True)


def render(path):
    html = markdown.markdown(path.read_text(), extensions=["tables", "fenced_code"])
    html = html.replace("https://raw.githubusercontent.com/Mandarancio/seatwave/main/screenshots/", "../screenshots/")
    html = html.replace("https://mandarancio.github.io/seatwave/", "../")
    html = html.replace('href="Home.md"', 'href="index.html"')
    return re.sub(r'href="([A-Za-z-]+)\.md"', r'href="\1.html"', html)


sidebar = render(source / "_Sidebar.md")
for page in source.glob("*.md"):
    if page.stem.startswith("_"):
        continue
    filename = "index.html" if page.stem == "Home" else page.with_suffix(".html").name
    nav = sidebar.replace(f'href="{filename}"', f'href="{filename}" aria-current="page"')
    title = escape(page.read_text().splitlines()[0].removeprefix("# "))
    (dest / filename).write_text(f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{title} — Seatwave</title>
  <link rel="icon" href="../mark.svg">
  <link rel="stylesheet" href="../style.css">
  <link rel="stylesheet" href="../wiki.css">
</head>
<body>
<header class="wrap"><a class="brand" href="../"><img src="../mark.svg" alt="" width="36" height="34">Seatwave</a>
<a href="https://github.com/Mandarancio/seatwave">GitHub ↗</a></header>
<main class="wrap">
<nav aria-label="Handbook">{nav}</nav>
<article>{render(page)}</article>
</main>
</body>
</html>
""")
