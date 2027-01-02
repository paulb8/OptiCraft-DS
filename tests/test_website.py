#!/usr/bin/env python3
"""Static and JavaScript syntax checks for the standalone OptiCraft website."""
from html.parser import HTMLParser
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PAGES = ("index.html", "demo.html", "controller.html")

class PageParser(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.keys = set()
        self.slots = set()
        self.scripts = []
        self.in_script = False
        self.current_script = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            self.ids.add(attrs["id"])
        if "data-key" in attrs:
            self.keys.add(attrs["data-key"])
        if "data-slot" in attrs:
            self.slots.add(attrs["data-slot"])
        if tag == "script":
            if attrs.get("src"):
                raise AssertionError("Website pages must not depend on external JavaScript")
            self.in_script = True
            self.current_script = []

    def handle_data(self, data):
        if self.in_script:
            self.current_script.append(data)

    def handle_endtag(self, tag):
        if tag == "script" and self.in_script:
            self.scripts.append("".join(self.current_script))
            self.in_script = False

for filename in PAGES:
    path = ROOT / "website" / filename
    assert path.is_file(), f"Missing website page: {filename}"
    source = path.read_text(encoding="utf-8")
    parser = PageParser()
    parser.feed(source)
    parser.close()
    assert 'name="viewport"' in source, f"{filename}: responsive viewport is missing"
    assert parser.scripts, f"{filename}: no inline application script found"
    for index, script in enumerate(parser.scripts):
        with tempfile.NamedTemporaryFile("w", suffix=".js", encoding="utf-8") as js:
            js.write(script)
            js.flush()
            subprocess.run(["node", "--check", js.name], check=True)
    if filename == "demo.html":
        assert {"W", "A", "S", "D", "SPACE", "E", "Q", "ESC", "SHIFT"} <= parser.keys
        assert not parser.slots, "Controller demo must not show a hotbar"
        assert {"look", "feed", "count", "reset"} <= parser.ids
    if filename == "controller.html":
        assert ".hidden{display:none!important}" in source.replace(" ", "")
        assert {"lookPad", "controls", "waiting"} <= parser.ids
    if filename == "index.html":
        assert "demo.html" in source, "Homepage must link to the controller demo"
    print(f"PASS {filename}: HTML structure and inline JavaScript syntax")

print("PASS OptiCraft website checks")
