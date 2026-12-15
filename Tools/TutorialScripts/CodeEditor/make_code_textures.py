"""Builds the textures the Kitlig code-editor shader (code_editor.glsl) reads.

    python make_code_textures.py --out <dir>                    font.png, palette.png, labels.png
    python make_code_textures.py --out <dir> --source File.lua  code_File.png, labels_File.png

font.png     96 ASCII glyphs of a monospace font, 16 x 6 cells of 40 x 80 px.
palette.png  one row per look, one pixel per colour slot (see themes.py).
code_*.png   128 x 256 data image, one texel per character:
               rows   0..119  R = character, G = token class * 8
               rows 120..239  R,G = the order the character is typed in (low, high), B = 255
                              column 127 holds the order index the line starts at
               row  240       texel 0: R,G = characters in total, B = lines
                              texel 1+i: R = width of label i / 4
                              texel 100: R = highlighted explorer row, G = same for the solution tree
labels_*.png 1024 px wide, one 40 px row per piece of window text.

code_editor_v2.glsl reads Kitlig's Code input for the code and needs only palette.png and
labels.png: the window text for Lua, C++ and C# (48 rows each) without the file's own name,
which the shader draws from the Code input's title. The last 8 columns of a row hold its width / 4.
"""

import argparse
import os
import re

from PIL import Image, ImageDraw, ImageFont

import themes

COLS = 128
LINES = 120
TEX_H = 256
CELL_W, CELL_H = 40, 80        # atlas cell
GLYPH_W, GLYPH_H = 32, 72      # the part of the cell a character occupies
LABEL_W, LABEL_ROW, LABEL_ROWS = 1024, 40, 48

MONO_FONT = r"C:\Windows\Fonts\CascadiaMono.ttf"
UI_FONT = r"C:\Windows\Fonts\segoeui.ttf"

PLAIN, KEYWORD, CONTROL, STRING, NUMBER, COMMENT, FUNCTION, TYPE, VARIABLE, CONSTANT, PUNCT = range(11)

LANGS = {
    "lua": {
        "keyword": "local function nil true false and or not in self",
        "control": "if then else elseif end for while do repeat until return break goto",
        "line_comment": "--",
        "preproc": False,
    },
    "cpp": {
        "keyword": ("void int float double bool char auto const static class struct enum public private protected "
                    "virtual override namespace using new delete nullptr true false this template typename "
                    "unsigned long short inline constexpr sizeof"),
        "control": "if else for while do return break continue switch case default try catch throw",
        "line_comment": "//",
        "preproc": True,
    },
    "cs": {
        "keyword": ("void int float double bool string var const static class struct enum public private protected "
                    "internal virtual override namespace using new null true false this readonly partial"),
        "control": "if else for foreach while do return break continue switch case default try catch throw in",
        "line_comment": "//",
        "preproc": False,
    },
}

TOKEN = re.compile(r"""
    (?P<string>"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')
  | (?P<number>\b\d+(?:\.\d+)?f?\b)
  | (?P<word>[A-Za-z_][A-Za-z0-9_]*)
  | (?P<space>\s+)
  | (?P<punct>.)
""", re.VERBOSE)


def classify(line, lang):
    """One token class per character of the line."""
    rules = LANGS[lang]
    keywords = set(rules["keyword"].split())
    control = set(rules["control"].split())
    out = [PLAIN] * len(line)

    stripped = line.lstrip()
    if rules["preproc"] and stripped.startswith("#"):
        hash_end = len(line) - len(stripped) + len(stripped.split()[0])
        for i in range(len(line)):
            out[i] = CONSTANT if i < hash_end else STRING
        return out

    comment_at = None
    for m in TOKEN.finditer(line):
        if m.lastgroup != "string" and line.startswith(rules["line_comment"], m.start()):
            comment_at = m.start()
            break
    code = line if comment_at is None else line[:comment_at]

    for m in TOKEN.finditer(code):
        kind = m.lastgroup
        text = m.group()
        cls = PLAIN
        if kind == "string":
            cls = STRING
        elif kind == "number":
            cls = NUMBER
        elif kind == "punct":
            cls = PUNCT
        elif kind == "word":
            after = code[m.end():].lstrip()
            if text in control:
                cls = CONTROL
            elif text in keywords:
                cls = KEYWORD
            elif after.startswith("("):
                cls = FUNCTION
            elif text.isupper() and len(text) > 1:
                cls = CONSTANT
            elif text[0].isupper():
                cls = TYPE
            else:
                cls = VARIABLE
        for i in range(m.start(), m.end()):
            out[i] = cls

    if comment_at is not None:
        for i in range(comment_at, len(line)):
            out[i] = COMMENT
    return out


def build_font(path):
    font = None
    for size in range(60, 30, -1):
        candidate = ImageFont.truetype(MONO_FONT, size)
        ascent, descent = candidate.getmetrics()
        if candidate.getlength("M") <= GLYPH_W and ascent + descent <= GLYPH_H:
            font = candidate
            break
    ascent, descent = font.getmetrics()
    top = (CELL_H - (ascent + descent)) // 2
    left = (CELL_W - GLYPH_W) // 2 + int((GLYPH_W - font.getlength("M")) / 2)

    img = Image.new("L", (CELL_W * 16, CELL_H * 6), 0)
    draw = ImageDraw.Draw(img)
    for code in range(32, 127):
        index = code - 32
        x = (index % 16) * CELL_W + left
        y = (index // 16) * CELL_H + top
        draw.text((x, y), chr(code), font=font, fill=255)
    Image.merge("RGB", (img, img, img)).save(path)


def build_palette(path):
    img = Image.new("RGB", (themes.SLOTS, len(themes.THEMES)), (0, 0, 0))
    for y, theme in enumerate(themes.THEMES):
        colours = theme["colours"].split()
        if len(colours) != themes.SLOTS:
            raise SystemExit("%s has %d colours, expected %d" % (theme["name"], len(colours), themes.SLOTS))
        for x, value in enumerate(colours):
            img.putpixel((x, y), tuple(int(value[i:i + 2], 16) for i in (0, 2, 4)))
    img.save(path)


EXTENSION = {"lua": ".lua", "cpp": ".cpp", "cs": ".cs"}


def generic_labels(lang):
    """default_labels with every piece that names the open file left for the shader to draw."""
    labels, tree_row, solution_row = default_labels("File" + EXTENSION[lang], lang)
    labels[0] = "-  MyGame"
    labels[1] = ""
    labels[4] = labels[4].split("  >  ")[0] + "  >"
    labels[9 + tree_row] = (1, "file", "")
    labels[28] = ""
    labels[31 + solution_row] = (3, "file", "")
    return labels


def default_labels(file_name, lang):
    """Window text by label index. A tree row is (indent, kind, text): kind is 'open', 'closed' or 'file'."""
    project = "MyGame"
    language = {"lua": "Lua", "cpp": "C++", "cs": "C#"}[lang]
    other = {"lua": ["Enemy.lua", "GameMode.lua"], "cpp": ["Enemy.h", "GameMode.cpp"], "cs": ["Enemy.cs", "GameMode.cs"]}[lang]
    folder = "Scripts" if lang != "cpp" else "Source"
    stem = os.path.splitext(file_name)[0]

    labels = [""] * LABEL_ROWS
    labels[0] = "%s - %s" % (file_name, project)
    labels[1] = file_name
    labels[2] = other[0]
    labels[3] = other[1]
    labels[4] = "%s  >  %s  >  %s" % (folder, file_name, stem)
    labels[5] = "main"
    labels[6] = "Ln 1, Col 1      Spaces: 4      UTF-8      CRLF      %s" % language
    labels[7] = "EXPLORER"
    labels[8] = project.upper()
    tree = [
        (0, "closed", "Assets"),
        (0, "closed", "Packages"),
        (0, "open", folder),
        (1, "file", other[0]),
        (1, "file", other[1]),
        (1, "file", file_name),
        (1, "file", "Pickup" + os.path.splitext(file_name)[1]),
        (0, "closed", "Scenes"),
        (0, "file", "Config.ini"),
        (0, "file", project + ".octp"),
    ]
    for i, row in enumerate(tree):
        labels[9 + i] = row
    # the menu bar is wider than one atlas row, so it is two labels
    labels[21] = "File     Edit     View     Git     Project     Build     Debug"
    labels[44] = "Test     Analyze     Tools     Extensions     Window     Help"
    labels[22] = "Solution Explorer"
    labels[23] = "Debug"
    labels[24] = "x64"
    labels[25] = "Local Windows Debugger"
    labels[26] = "Ready"
    labels[27] = project
    labels[28] = stem
    labels[29] = "Tick(float deltaTime)" if lang != "lua" else "Tick(deltaTime)"
    labels[30] = "Search"
    solution = [
        (0, "open", "Solution '%s' (1 of 1 project)" % project),
        (1, "open", project),
        (2, "closed", "References"),
        (2, "closed", "External Dependencies"),
        (2, "open", folder),
        (3, "file", other[0]),
        (3, "file", other[1]),
        (3, "file", file_name),
        (2, "closed", "Scenes"),
        (2, "file", "Config.ini"),
    ]
    for i, row in enumerate(solution):
        labels[31 + i] = row
    labels[43] = "Error List        Output        Find Results"
    return labels, 5, 7


def build_labels(path, labels, widths_in_image=False):
    font = ImageFont.truetype(UI_FONT, 26)
    img = Image.new("L", (LABEL_W, LABEL_ROW * len(labels)), 0)
    draw = ImageDraw.Draw(img)
    widths = []
    for i, label in enumerate(labels):
        y = i * LABEL_ROW
        x = 0
        text = label
        if isinstance(label, tuple):
            indent, kind, text = label
            x = indent * 26
            cx, cy = x + 12, y + 21
            if kind == "closed":
                draw.line([(cx - 3, cy - 7), (cx + 4, cy), (cx - 3, cy + 7)], fill=255, width=2)
            elif kind == "open":
                draw.line([(cx - 7, cy - 3), (cx, cy + 4), (cx + 7, cy - 3)], fill=255, width=2)
            x += 30
        draw.text((x, y + 2), text, font=font, fill=255)
        widths.append(min(LABEL_W - 12, int(x + font.getlength(text)) + 2) if text else 0)
        if widths_in_image:
            draw.rectangle([LABEL_W - 12, y, LABEL_W - 1, y + LABEL_ROW - 1], fill=0)
            draw.rectangle([LABEL_W - 8, y, LABEL_W - 1, y + LABEL_ROW - 1], fill=min(255, (widths[-1] + 3) // 4))
    Image.merge("RGB", (img, img, img)).save(path)
    return widths


def build_code(path, source, lang, widths, tree_row, solution_row):
    lines = source.replace("\t", "    ").splitlines()[:LINES]
    img = Image.new("RGB", (COLS, TEX_H), (0, 0, 0))
    px = img.load()
    order = 0
    for row, line in enumerate(lines):
        line = line.rstrip()[:COLS - 2]
        classes = classify(line, lang)
        px[COLS - 1, LINES + row] = (order & 255, order >> 8, 255)
        indent = len(line) - len(line.lstrip())
        for col, ch in enumerate(line):
            code = ord(ch) if 32 <= ord(ch) < 127 else 63
            px[col, row] = (code, classes[col] * 8, 0)
            if col >= indent:
                px[col, LINES + row] = (order & 255, order >> 8, 255)
                order += 1
        # the cell after the last character stands for the Enter key
        px[max(len(line), 0), LINES + row] = (order & 255, order >> 8, 255)
        order += 1
    for row in range(len(lines), LINES):
        px[COLS - 1, LINES + row] = (255, 255, 255)

    px[0, 240] = (order & 255, order >> 8, len(lines))
    for i, width in enumerate(widths):
        px[1 + i, 240] = (min(255, (width + 3) // 4), 0, 0)
    px[100, 240] = (tree_row, solution_row, 0)
    img.save(path)
    return order, len(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    parser.add_argument("--source")
    parser.add_argument("--lang", choices=sorted(LANGS))
    parser.add_argument("--name", help="file name shown on the tab (default: the source file's)")
    args = parser.parse_args()

    os.makedirs(args.out, exist_ok=True)
    if not args.source:
        build_font(os.path.join(args.out, "font.png"))
        build_palette(os.path.join(args.out, "palette.png"))
        shared = []
        for lang in ("lua", "cpp", "cs"):
            shared += generic_labels(lang)
        build_labels(os.path.join(args.out, "labels.png"), shared, widths_in_image=True)
        print("font.png, palette.png (%d looks), labels.png" % len(themes.THEMES))
        return

    file_name = args.name or os.path.basename(args.source)
    stem, ext = os.path.splitext(file_name)
    lang = args.lang or {".lua": "lua", ".cs": "cs"}.get(ext.lower(), "cpp")
    with open(args.source, encoding="utf-8") as handle:
        source = handle.read()

    labels, tree_row, solution_row = default_labels(file_name, lang)
    widths = build_labels(os.path.join(args.out, "labels_%s.png" % stem), labels)
    total, count = build_code(os.path.join(args.out, "code_%s.png" % stem), source, lang, widths, tree_row, solution_row)
    print("code_%s.png: %d lines, %d typed characters" % (stem, count, total))


if __name__ == "__main__":
    main()
