"""Generate sample test files into testdata/ for FTP upload to sdmc:/switch/Testdir/."""
import os
import zipfile
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(__file__), "..", "testdata")
os.makedirs(OUT, exist_ok=True)

# Picture: gradient sky + sun + mountains
img = Image.new("RGB", (960, 640))
d = ImageDraw.Draw(img)
for y in range(640):
    t = y / 640
    r = int(30 + 90 * t); g = int(90 + 60 * t); b = int(180 - 70 * t)
    d.line([(0, y), (960, y)], fill=(r, g, b))
d.ellipse([720, 70, 860, 210], fill=(255, 214, 64))
d.polygon([(0, 640), (260, 380), (520, 640)], fill=(52, 96, 64))
d.polygon([(300, 640), (620, 400), (960, 640)], fill=(38, 74, 52))
d.rectangle([0, 560, 960, 640], fill=(24, 54, 38))
img.save(os.path.join(OUT, "sample-photo.jpg"), quality=88)

notes = [
    "File Explorer Premium - reader test notes",
    "",
    "This paragraph is deliberately long so the plain-text reader has to wrap it onto multiple lines at the pane width. Word wrapping should break at spaces, keep punctuation attached to the preceding word, and never overflow the right margin of the reading area.",
    "",
]
for i in range(1, 31):
    notes.append(f"Line {i:02d}: The quick brown fox jumps over the lazy dog. Pack my box with five dozen liquor jugs. How vexingly quick daft zebras jump!")
notes.append("")
notes.append("SupercalifragilisticexpialidociousLongWordWithoutSpaces0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz end of the long word line.")
notes.append("Final line.")
with open(os.path.join(OUT, "notes.txt"), "w", encoding="utf-8") as f:
    f.write("\n".join(notes))

md_lines = [
    "# Test Document",
    "",
    "Welcome to the **markdown** sample file used to test the plain-text reader.",
    "",
    "## Features to check",
    "",
    "- Word wrapping at the pane edge",
    "- Scrolling with the stick, D-pad and mouse wheel",
    "- Font size changes with ZL / ZR",
    "- Long lines and lists like this one",
    "",
    "### Code block",
    "",
    "```",
    "fn main() {",
    '    println!("hello, reader");',
    "}",
    "```",
    "",
    "> A blockquote line that should also wrap nicely when it gets long enough to reach the right edge of the screen area.",
    "",
    "1. Numbered item one",
    "2. Numbered item two",
    "3. Numbered item three",
    "",
    "Final paragraph with a [link](https://example.com) and some *emphasis* text.",
    "",
]
with open(os.path.join(OUT, "readme.md"), "w", encoding="utf-8") as f:
    f.write("\n".join(md_lines))

js = """{
  "app": "FileExplorerPremium",
  "version": 1,
  "enabled": true,
  "darkMode": false,
  "accent": "teal",
  "window": {
    "width": 1920,
    "height": 1080,
    "fullscreen": true,
    "opacity": 0.92
  },
  "tags": ["s2", "homebrew", "files"],
  "limits": {
    "maxConnections": 5,
    "thumbCacheMB": 64,
    "nested": {
      "deep": {
        "flag": false,
        "label": "deep value"
      }
    }
  },
  "notes": null
}
"""
with open(os.path.join(OUT, "sample.json"), "w", encoding="utf-8") as f:
    f.write(js)

with zipfile.ZipFile(os.path.join(OUT, "archive.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("hello.txt", "Hello from inside the ZIP archive.\nSecond line of the greeting.\n")
    z.writestr("nested/inner.json", '{\n  "inside": true,\n  "count": 42\n}\n')
    z.writestr("nested/deep/readme.md", "# Inside the archive\n\nThis file lives in a nested folder inside the ZIP.\n")
    z.writestr("data/values.csv", "name,value\nalpha,1\nbeta,2\ngamma,3\n")

print("fixtures written to", OUT)
