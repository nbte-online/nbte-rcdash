"""An app's main-menu tiles drawn on the host from its own records and cell templates, without the emulator.

The app gives its pads (widget, column keys, cell template), its named sets of records and one function that turns
a record into the cells of a pad, the way its code on the head unit fills them; the rest is here: the options, the
drawing (nbte.tilesim), the clipping warnings and the sheet. apps/weather/tools/tile_preview.py is the example.

  <tool> set KEY=VALUE...   one record, every pad tilesim can draw, side by side
  <tool> <NAME>             a named set of records
  options: --lang LANG      language of TextDB texts (default en-UK)
           --pad N          only the app's N-th pad (default: all)
           --out FILE.png   (default work/tile-preview-<command>.png)
"""
import os
import sys
from xml.etree import ElementTree

from nbte import tilesim

COLUMNS = 4
DEFAULT_LANGUAGE = "en-UK"


def pads_of(xml_path, templates):
    """[(widget, column keys, cell template)] for templates = [(model id, cell template)], from the app XML."""
    views = ElementTree.parse(xml_path)
    found = []
    for model, template in templates:
        columns = [column.get("key") for column in views.find(".//raListModel[@id='%s']" % model).iter("column")]
        found.append((views.find(".//pad[@model='%s']" % model).get("widgetName"), columns, template))
    return found


def sheet(pictures):
    """The tile pictures on one picture, row by row, COLUMNS per row."""
    width, height = tilesim.SIZE
    rows = (len(pictures) + COLUMNS - 1) // COLUMNS
    out = tilesim.Image.new("RGB", (width * min(COLUMNS, len(pictures)), height * rows))
    for index, picture in enumerate(pictures):
        out.paste(picture, (index % COLUMNS * width, index // COLUMNS * height))
    return out


def tiles_of(pads, cells_of, fields, lang=DEFAULT_LANGUAGE, only=None):
    """One picture per pad that tilesim can draw (or the pad number `only`), plus the clipping warnings.

    cells_of(fields, columns, template, lang) -> {param: text, Pillow RGBA picture or None}.
    """
    pictures, notes = [], []
    for index, (widget, columns, template) in enumerate(pads):
        if widget not in tilesim.LAYOUTS or only not in (None, index):
            continue
        cells = cells_of(fields, columns, template, lang)
        pictures.append(tilesim.draw(widget, cells))
        notes += tilesim.warnings(widget, cells)
    return pictures, notes


def main(argv, usage, pads, cells_of, case_sets):
    """The command line of an app's preview tool. case_sets: name -> list of records; pads: a function, called
    after the arguments were checked (it may need the app built)."""
    if not argv or argv[0] not in ("set", *case_sets):
        sys.exit(usage)
    tilesim.require_pillow()
    out = os.path.join(tilesim.ROOT, "work", "tile-preview-%s.png" % argv[0])
    lang, only = DEFAULT_LANGUAGE, None
    for option in ("--out", "--lang", "--pad"):
        if option in argv:
            at = argv.index(option)
            if option == "--out":
                out = os.path.abspath(argv[at + 1])
            elif option == "--lang":
                lang = argv[at + 1]
            else:
                only = int(argv[at + 1])
            argv = argv[:at] + argv[at + 2:]
    cases = [dict(item.split("=", 1) for item in argv[1:])] if argv[0] == "set" else case_sets[argv[0]]
    app_pads = pads()
    pictures = []
    for fields in cases:
        drawn, notes = tiles_of(app_pads, cells_of, fields, lang, only)
        pictures += drawn
        for note in notes:
            print("warning: " + note)
    if not pictures:
        sys.exit("no pad to draw: tilesim knows %s" % ", ".join(tilesim.LAYOUTS))
    sheet(pictures).save(out)
    print(out)
