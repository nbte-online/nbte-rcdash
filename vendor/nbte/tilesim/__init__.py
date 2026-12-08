"""tilesim - draw a main-menu tile on the host the way the stock HMI pad widget draws it, in milliseconds.

No emulator: a clean tile background cut from a real HMI frame, the app's own pictures, and text set in the HMI
font at the positions measured on real frames (LAYOUTS). It predicts layout, clipping risk and the look of a tile;
the emulator stays the reference (apps/weather/tools/tile_review.py --check compares real frames with goldens, and
tilesim's own test compares its output with those goldens).

  devtools/tilesim/tilesim.py fonts           copy the HMI fonts from the running emulator into work/fonts
  devtools/tilesim/tilesim.py widgets         the widgets and params that can be drawn
  devtools/tilesim/tilesim.py draw WIDGET Param=text Param=@file.png ... [--out FILE.png]

An app's own tiles, from its records and cell templates: nbte.tilesim.preview (apps/weather/tools/tile_preview.py).

Needs Pillow; the repo keeps a private environment for such tools:
  python3 -m venv work/venv && work/venv/bin/pip install pillow && work/venv/bin/python devtools/tilesim/tilesim.py
The fonts and the tile backgrounds (work/fonts, work/tilesim-backgrounds) are BMW's and stay in the workspace, never
in this package, a release or a public repo: take the fonts from your own head unit image with `tilesim.py fonts`
and cut the backgrounds from frames of your own emulator.
"""
import os
import sys

from nbte import workspace
from nbte.emu import guest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = workspace.root()                 # fonts, the Pillow environment and outputs live in the workspace
SDK_DIR = os.path.dirname(os.path.dirname(HERE))                        # the directory that holds the nbte package
FONT_DIR = os.path.join(ROOT, "work", "fonts")
BACKGROUND_DIR = os.path.join(ROOT, "work", "tilesim-backgrounds")
GUEST_FONT_DIR = "/fs/sda0/opt/hmi/ID5/data/ro/common/font"
LIGHT, REGULAR = "BMWTALG.ttf", "BMWTARG.ttf"
WHITE = (255, 255, 255)

from nbte import pad

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:                                                         # the pure helpers still import
    Image = None

# A tile picture is 395 x 462: the 375 px tile with a 10 px margin, as tile_review crops it (ID6 light, 1440 x 540).
SIZE = (395, 462)

# Per widget: param -> how the widget draws it. All values were fitted to real emulator frames (ID6 light theme);
# params that are missing here are flags or were not measured.
# Text: font file, pixel size, anchor (Pillow: l/m/r + s = baseline) and its point; "colour" when not white;
#   "right": the line is cut there; "after": the text starts behind another text, see DAY_END.
# Picture: "image" = top-left corner, drawn 1:1; with "size" stretched to that box; with "width" scaled to that
#   width, sides in proportion (the widget's picture box is as wide as that and grows downwards).
# "row": the picture and the text make one centred row, see PHONE_ROW; the x of "at" / "image" is then ignored and
#   the picture's y is its middle.
# Where the two lines beside the big number start: measured on 1-, 2- and 3-character numbers, the widget gives
# the number 0.85 of its advance plus 27 px, and never more than 135 px.
DAY_END = {"of": "Date_TextDay", "scale": 0.85, "gap": 27, "most": 135}
# The CarPlay tile's bottom row: icon, gap, text, centred as one group; a long text pushes the icon no further
# left than "left" and is cut at the text's "right".
PHONE_ROW = {"icon": "Phone_battery_Icon", "text": "Phone_Text", "centre": 213, "gap": 9, "left": 81}
GREY = (191, 182, 151)

LAYOUTS = {
    "LT_Table_ID6L_Com_Pad_NoCall": {
        "Date_TextDay": {"font": REGULAR, "size": 95, "anchor": "ls", "at": (49, 237)},
        "Date_TextMonth": {"font": LIGHT, "size": 35, "anchor": "ls", "at": (0, 192), "after": DAY_END},
        "Date_TextYear": {"font": LIGHT, "size": 35, "anchor": "ls", "at": (0, 237), "after": DAY_END},
        "Smartphone_Text": {"font": LIGHT, "size": 35, "anchor": "ls", "at": (49, 426)},
        "Smartphone_Icon": {"image": (311, 389), "size": (62, 44)},
    },
    "LT_Table_ID6L_Not_Pad": {
        "Notification_Icon": {"image": (82, 108)},
        "NoMessage_Text": {"font": LIGHT, "size": 35, "anchor": "ms", "at": (203, 426)},
    },
    "LT_Table_ID6L_MyV_Pad_VehicleTable": {
        "Vehicle_Graphic": {"image": (30, 98), "width": 361},
    },
    "LT_Table_ID6L_CarPlay_Pad": {
        "Carplay_Icon": {"image": (97, 100), "width": 150},
        "Phone_battery_Icon": {"image": (0, 293), "width": 33, "row": PHONE_ROW},
        "Phone_Text": {"font": LIGHT, "size": 31, "anchor": "ls", "at": (0, 306), "colour": GREY, "right": 362,
                       "row": PHONE_ROW},
    },
    "LT_Table_ID6L_Pad_Title": {
        "Title_Icon": {"image": (44, 107), "width": 53},
        "Title_Text": {"font": LIGHT, "size": 36, "anchor": "ls", "at": (115, 148), "right": 366},
    },
}


def require_pillow():
    if Image is None:
        sys.exit("tilesim needs Pillow: python3 -m venv work/venv && work/venv/bin/pip install pillow, then run "
                 "this tool with work/venv/bin/python")


def font(name, size):
    """A BMW font from the local font folder; stops with a hint when it was not fetched yet."""
    path = os.path.join(FONT_DIR, name)
    if not os.path.exists(path):
        sys.exit("no %s: run `tilesim.py fonts` with the emulator up" % path)
    return ImageFont.truetype(path, size)


def have_fonts():
    """True when the local BMW material tilesim draws with is present: the fonts and the tile backgrounds."""
    return (all(os.path.exists(os.path.join(FONT_DIR, name)) for name in (LIGHT, REGULAR))
            and os.path.isdir(BACKGROUND_DIR))


def background(widget):
    """The clean tile picture of a stock widget from the local background folder."""
    path = os.path.join(BACKGROUND_DIR, widget + ".png")
    if not os.path.exists(path):
        sys.exit("no %s: cut a clean tile of this widget from a frame of your own emulator" % path)
    return Image.open(path).convert("RGB")


def scaled(picture, place):
    """The picture at the size the widget draws it."""
    if "size" in place:
        return picture.resize(place["size"], Image.LANCZOS)
    if "width" in place:
        return picture.resize((place["width"], round(picture.height * place["width"] / picture.width)),
                              Image.LANCZOS)
    return picture


def row_start(layout, row, cells):
    """The x where a centred picture + text row starts, and where its text starts."""
    icon, text = layout[row["icon"]], layout[row["text"]]
    advance = font(text["font"], text["size"]).getlength(cells.get(row["text"]) or " ")
    lead = icon["width"] + row["gap"] if cells.get(row["icon"]) is not None else 0
    start = max(row["left"], row["centre"] - (lead + advance) / 2)
    return start, start + lead


def draw_text(tile, place, x, y, text):
    """One line; with "right" it is cut there, as the widgets cut a line that is too long."""
    layer = Image.new("RGBA", tile.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).text((x, y), text, font=font(place["font"], place["size"]),
                               fill=place.get("colour", WHITE), anchor=place["anchor"])
    if "right" in place:
        layer.paste((0, 0, 0, 0), (place["right"], 0, tile.width, tile.height))
    tile.paste(layer, (0, 0), layer)


def draw(widget, cells):
    """The tile as a Pillow image. cells: param -> text, or a Pillow RGBA image for a picture param."""
    require_pillow()
    layout = LAYOUTS[widget]
    tile = background(widget)
    for param, value in cells.items():
        place = layout.get(param)
        if place is None or value is None:
            continue
        if "image" in place:
            picture = scaled(value, place)
            x, y = place["image"]
            if "row" in place:
                x, y = round(row_start(layout, place["row"], cells)[0]), y - picture.height // 2
            tile.paste(picture, (x, y), picture)
            continue
        x, y = place["at"]
        if "row" in place:
            x = row_start(layout, place["row"], cells)[1]
        if "after" in place:
            after = place["after"]
            lead = layout[after["of"]]
            advance = font(lead["font"], lead["size"]).getlength(cells.get(after["of"]) or "")
            x = lead["at"][0] + min(advance * after["scale"] + after["gap"], after["most"])
        draw_text(tile, place, x, y, value)
    return tile


def warnings(widget, cells):
    """Human-readable lines for texts that the widget would clip (measured room, nbte/pad.py)."""
    columns = [param for param, value in cells.items() if isinstance(value, str)]
    return ["%s: \"%s\" is longer than the %d characters the line holds" % found
            for found in pad.overlong(widget, columns, [cells[column] for column in columns])]


def fetch_fonts():
    """Copies the two HMI fonts from the running emulator's guest into the local font folder."""
    os.makedirs(FONT_DIR, exist_ok=True)
    for name in (LIGHT, REGULAR):
        with open(os.path.join(FONT_DIR, name), "wb") as target:
            if guest.ssh("cat %s/%s" % (GUEST_FONT_DIR, name), stdout=target).returncode:
                sys.exit("the emulator's guest did not give %s (python3 tools/emu.py up)" % name)
        print(os.path.join(FONT_DIR, name))


def main(argv):
    if argv[:1] == ["fonts"]:
        fetch_fonts()
    elif argv[:1] == ["widgets"]:
        for widget, layout in LAYOUTS.items():
            print("%s: %s" % (widget, " ".join(layout)))
    elif argv[:1] == ["draw"] and len(argv) > 1 and argv[1] in LAYOUTS:
        require_pillow()
        out = os.path.join(ROOT, "work", "tilesim.png")
        if "--out" in argv:
            at = argv.index("--out")
            out = os.path.abspath(argv[at + 1])
            argv = argv[:at] + argv[at + 2:]
        cells = {}
        for item in argv[2:]:
            param, value = item.split("=", 1)
            cells[param] = Image.open(value[1:]).convert("RGBA") if value.startswith("@") else value
        for line in warnings(argv[1], cells):
            print("warning: " + line)
        draw(argv[1], cells).save(out)
        print(out)
    else:
        sys.exit(__doc__)
