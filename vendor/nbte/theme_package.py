"""Theme packages: one folder with theme.json, colours and pictures named by role, not by a path of the head unit.

    python3 -m nbte.theme check THEME_FOLDER
    python3 -m nbte.theme roles
    python3 -m nbte.theme flat THEME_FOLDER --out DIR

theme.json:

    {
      "name": "Amber", "version": "1.0", "about": "...", "preview": "preview.png",
      "colours": {"Highlighted_Active": "#FFB000"}, "marker": "#FFB000",
      "pictures": {"icon.media": "icons/media.png"},
      "variants": {"red": {"about": "...", "colours": {...}, "pictures": {...}}}
    }

Only "name" and one of "colours", "pictures" or "marker" are required. A variant is laid over the base: what it does
not name stays as in the base. A bare colour file (amber.json: only "colours") is a theme too.

A colour instead of a file name ("icon.media": "#FFB000") is the unit's own picture in that colour: the installer
paints the stock file, keeps its lightness and transparency, and no picture of the car maker is in the theme.

"blink" names a second frame of some pictures by the same roles ("background.sky": "sky-b.png"): the Themes app shows
the two in turn when the owner switches the lights on. The size of such a picture must belong to one role only.

"marker" is the colour of the focus marker, its arrows and glow, and the progress bars; without it they stay stock.

ROLES says what each role is on screen, the size of its picture and where the head unit keeps the file. The same tail
exists under several roots (common, bmw/id6l, bmwm/id6l ...); an installer replaces every copy that is there and
creates none. How the roles were found: docs/themes.md.

`flat` writes the form the head unit reads (the Themes app has no JSON parser): DIR/<id>--<variant>.theme for the
base and for every variant, with the variant already laid over the base, the previews next to them and all the other
pictures in one plain tar: an app package has no folders and holds at most 128 files. Without a "pack" line the
pictures are files next to the .theme. A line is a keyword and its values, separated by tabs:

    title    Amber red
    about    ...
    preview  amber--preview.png
    pack     amber--pictures.tar
    marker   #FFB000FF
    colour   Highlighted_Active    #FFB000FF
    picture  assetDB/.../musik_.png    icons-media.png
    tint     assetDB/.../home.png      #FFB000FF
    blink    amber--red.blink
"""
import collections
import io
import json
import os
import re
import struct
import tarfile
import zlib

from nbte import png, theme, theme_blink

THEME_FILE = "theme.json"
PACK_FILE = "pictures.tar"
KNOWN_KEYS = ("name", "version", "author", "about", "preview", "marker", "colours", "pictures", "blink",
              "variants")
VARIANT_KEYS = ("about", "preview", "marker", "colours", "pictures", "blink")
# A theme sits on a nearly full read-only partition next to the stock files, so its pictures stay small.
MAX_PICTURE_BYTES = 256 * 1024
# The scene files whose warm colours are the marker colour; apps/themes/src/themes.c has the same list.
MARKER_SCENES = tuple("widgetasset/%s/scene.pbx" % name for name in (
    "cursor/Cursor", "cursor/CursorBG", "pad", "controller", "progressbar_volume_asset", "progressbar_player_asset",
    "progressbar_pad_asset", "progressbar_epg_asset", "progressbar_timeshift_bar"))

# shader: pairs (file to replace, file of the same unit to copy over it) when the stock one would not show the picture.
# mesh: the shape the picture lies on, when the stock one would show a sliver of it; floor_mesh() replaces it.
# gain: how many times brighter the head unit draws the picture; the theme holds it as it must look on the screen.
Role = collections.namedtuple("Role", "size alpha tail about shader gain limit mesh",
                              defaults=(None, 1.0, MAX_PICTURE_BYTES, None))

_ICON = (63, 54)
MAX_FLAT_NAME = 31                      # the installer skips a package file with a longer name

ROLES = {
    "icon.media": Role(_ICON, True, "assetDB/Domains/Entertainment/FM/title_track/musik_.png",
                       "Media tile header"),
    "icon.communication": Role(_ICON, True, "assetDB/Domains/Communication/Com_Calls/Call/kommunikation.png",
                               "Communication tile header"),
    "icon.navigation": Role((64, 54), True, "assetDB/Domains/Navigation/enterNav/nav.png",
                            "Navigation tile header"),
    "icon.connecteddrive": Role(
        _ICON, True, "assetDB/Domains/ConnectedDrive/CDr_BMWInternet_BIN/bookmark_nothomepage/onlineroute.png",
        "ConnectedDrive tile header"),
    "icon.myvehicle": Role(_ICON, True, "assetDB/Domains/MyVehicle/selection_vehicle/quickaccess.png",
                           "My Vehicle tile header"),
    "icon.notifications": Role(
        _ICON, True, "assetDB/Domains/Communication/icon_main_controller_notification/notification_.png",
        "Notifications tile header"),
    "icon.fuel": Role(_ICON, True, "assetDB/Domains/Navigation/Route/consumption_fueltype/verbrauchverbrenner.png",
                      "fuel row of the My Vehicle tile"),
    "icon.speed": Role(_ICON, True,
                       "assetDB/Domains/MyVehicle/DriveInfo_OnBoardComputer/averagespeed/geschwindigkeit.png",
                       "average speed row of the My Vehicle tile"),
    "button.home": Role((90, 63), True, "widgetasset/homebutton/home_icon.png",
                        "button left of the tiles when they are scrolled"),
    "button.overview": Role((90, 63), True, "widgetasset/homebutton/seeall_icon.png",
                            "button left of the first tile"),
    "button.backdrop": Role((90, 63), True, "widgetasset/homebutton/home_icon_abdecker_90x63.png",
                            "soft shadow behind the home button"),
    "picture.connecteddrive": Role(
        (378, 360), True, "assetDB/Domains/content_preview_connected_drive/connecteddrive_weltkugel.png",
        "globe of the ConnectedDrive tile"),
    "picture.notifications": Role(
        (234, 225), True, "assetDB/Domains/Main/Asset_Pad_Mitteilungen/asset_pad_mitteilungen.png",
        "picture of the Notifications tile; the number is drawn over it around x 100, y 127"),
    "picture.cover": Role(
        (324, 324), True, "assetDB/Domains/Entertainment/DefaultCover/DefaultCover_Musicalnote/320x320_musicalnote.png",
        "cover of the Media tile when the source has none"),
    "picture.coverframe": Role((328, 328), True, "widgetasset/coverArtBackground/324x324_bg.png",
                               "square behind the cover of the Media tile"),
    "line.notifications": Role((378, 9), True, "widgetasset/stripline_pad/seenow_seperator.png",
                               "line above the text of the Notifications tile"),
    "background.floor": Role((1440, 186), False,
                             "widgetasset/background/bitmaps/6617f57d6ac0b3a4wi_texture2d1_bitmap.png",
                             "everything under the horizon, behind the tiles; the top row meets the sky",
                             limit=896 * 1024,
                             mesh="widgetasset/background/meshes/043744101AA6F4FBfloorShape.rsvi"),
    "background.sky": Role((1440, 354), False,
                           "widgetasset/background/bitmaps/c0cfda1da407a286tex_sky_bitmap.png",
                           "everything above the horizon, behind the tiles; the bottom row is the horizon",
                           shader=(("widgetasset/background/shaders/mat_sky.frag.shd",
                                    "widgetasset/pad/shaders/WI_HwShader22.frag.shd"),
                                   ("widgetasset/background/shaders/mat_sky.vert.shd",
                                    "widgetasset/pad/shaders/WI_HwShader22.vert.shd")),
                           limit=896 * 1024),
    "line.horizon": Role((512, 2), False, "widgetasset/background/bitmaps/cd4f737ad73f9789tex_line_bitmap.png",
                         "bright line of the horizon; black hides it"),
    "line.horizon.soft": Role((512, 2), True, "widgetasset/background/bitmaps/502134436ae3fa15tex_subline_bitmap.png",
                              "faint line over the whole width of the horizon; transparent hides it"),
    "line.horizon.light": Role((32, 2), False, "widgetasset/background/bitmaps/8f74b8b8aba4a8d3tex_hl_bitmap.png",
                               "short highlight in the middle of the horizon; black hides it"),
    "background.glow": Role((128, 128), False, "widgetasset/background/bitmaps/43cd2c3a9e3cfb08tex_glow_bitmap.png",
                            "light under the middle of the horizon; black hides it"),
    "tile.card": Role((256, 512), True, "widgetasset/pad/bitmaps/fef148a59bf81792tex_pad_bitmap.png",
                      "left half of a tile, mirrored to the right: title bar, body, frame and the space around",
                      gain=1.5),
    "tile.arrow": Role((64, 64), True,
                       "widgetasset/pad/bitmaps/752d12d7ca77b0c0wi_texture2d18_bitmap.png",
                       "arrow beside the tile in focus"),
    "tile.glow": Role((32, 32), True, "widgetasset/pad/bitmaps/5e923f21a8e26a8bwi_texture2d22_bitmap.png",
                      "light rising from the bottom edge of the tile in focus"),
    "tile.reflection": Role((256, 64), True, "widgetasset/pad/bitmaps/b196d63b2f25cb20tex_reflection_bitmap.png",
                            "mirror image under every tile; transparent hides it"),
    "tile.reflection.focus": Role((256, 128), True,
                                  "widgetasset/pad/bitmaps/90e53826906e362atex_reflection2_bitmap.png",
                                  "light of the tile in focus on the floor; transparent hides it"),
    "button.arrow": Role((64, 128), True, "widgetasset/controller_arrow/bitmaps/49ad320bdddb5156tex_arrow_bitmap.png",
                         "large arrow at the edge of the large tiles and of a menu"),
    "button.arrow.pressed": Role((64, 128), True,
                                 "widgetasset/controller_arrow/bitmaps/a9092c249d29cbc5tex_arrow_pressed_bitmap.png",
                                 "the same arrow while the controller is pushed to its side"),
}


# The variant file of a theme's base; a variant cannot take this name.
BASE_VARIANT = "base"


class ThemeError(ValueError):
    """The theme package cannot be read at all."""


def read(path):
    """The theme.json of a folder (or the JSON file itself) as (theme, folder of its pictures)."""
    file = os.path.join(path, THEME_FILE) if os.path.isdir(path) else path
    try:
        with open(file, encoding="utf-8") as handle:
            package = json.load(handle)
    except (OSError, ValueError) as error:
        raise ThemeError("%s: %s" % (file, error)) from error
    if not isinstance(package, dict):
        raise ThemeError("%s: not a JSON object" % file)
    return package, os.path.dirname(os.path.abspath(file))


def resolve(package, variant=None):
    """The (colours, pictures) of a theme with a variant laid over the base."""
    layers = [package]
    if variant is not None:
        variants = package.get("variants") or {}
        if variant not in variants:
            raise ThemeError("no variant %r (has: %s)" % (variant, ", ".join(sorted(variants)) or "none"))
        layers.append(variants[variant])
    colours, pictures = {}, {}
    for layer in layers:
        colours.update(layer.get("colours") or {})
        pictures.update(layer.get("pictures") or {})
    return colours, pictures


def marker(package, variant=None):
    """The marker colour of a theme or of its variant, None when the marker stays stock."""
    layer = package["variants"][variant] if variant is not None else {}
    return layer.get("marker", package.get("marker"))


def blinks(package, variant=None):
    """The role -> second frame map of a theme with a variant laid over the base. A picture the variant replaces
    without a second frame of its own does not blink: the frame of the base belongs to another picture."""
    found = dict(package.get("blink") or {})
    if variant is not None:
        layer = package["variants"][variant]
        for role in layer.get("pictures") or {}:
            found.pop(role, None)
        found.update(layer.get("blink") or {})
    return found


def picture_path(folder, name):
    """The file of a picture inside the theme folder; a name that leads out of the folder is an error."""
    root = os.path.realpath(folder)
    path = os.path.realpath(os.path.join(root, name))
    if os.path.isabs(name) or os.path.commonpath([root, path]) != root:
        raise ThemeError("%s leads out of the theme folder" % name)
    return path


def is_tint(name):
    """Whether a picture is given as a colour for the unit's own one instead of a file."""
    return isinstance(name, str) and name.startswith("#")


def tinted(data, colour):
    """The PNG in one colour ("#RRGGBB"): every channel is the colour times the lightness of the pixel."""
    rgba = theme.parse_colour(colour)
    width, height, mode, pixels = png.decode(data)
    step = {"gray": 1, "graya": 2, "rgb": 3, "rgba": 4}[mode]
    out = bytearray()
    for at in range(0, width * height * step, step):
        light = pixels[at] if step < 3 else (pixels[at] * 77 + pixels[at + 1] * 150 + pixels[at + 2] * 29) >> 8
        out += bytes((rgba >> shift & 255) * light // 255 for shift in (24, 16, 8))
        out.append(255 if step % 2 else pixels[at + step - 1])
    return png.encode(width, height, bytes(out), "rgba")


def _picture_problems(folder, role, name):
    """What is wrong with one picture of a theme."""
    if role not in ROLES:
        return ["unknown role %s (see: nbte theme roles)" % role]
    if not isinstance(name, str):
        return ["%s: the picture must be a file name or a colour" % role]
    if is_tint(name):
        if ROLES[role].shader or ROLES[role].mesh:
            return ["%s: only a file, the unit's own picture cannot be tinted" % role]
        try:
            theme.parse_colour(name)
        except ValueError as error:
            return ["%s: %s" % (role, error)]
        return []
    try:
        with open(picture_path(folder, name), "rb") as handle:
            data = handle.read()
        width, height, mode, _ = png.decode(data)
    except (OSError, ValueError) as error:
        return ["%s: %s" % (role, error)]
    problems, want = [], ROLES[role]
    if (width, height) != want.size:
        problems.append("%s: %s is %dx%d, want %dx%d" % ((role, name, width, height) + want.size))
    if want.alpha and mode not in ("rgba", "graya"):
        problems.append("%s: %s has no transparency" % (role, name))
    if len(data) > want.limit:
        problems.append("%s: %s is %d KB, the limit is %d KB"
                        % (role, name, len(data) // 1024, want.limit // 1024))
    return problems


def _layer_problems(folder, layer, known_keys):
    """What is wrong with the base of a theme or with one variant."""
    if not isinstance(layer, dict):
        return ["not an object"]
    problems = ["unknown key %r" % key for key in layer if key not in known_keys]
    for key in ("colours", "pictures", "blink"):
        if not isinstance(layer.get(key, {}), dict):
            return problems + ["%r is not an object" % key]
    colours = dict(layer.get("colours", {}))
    if "marker" in layer:
        colours["marker"] = layer["marker"]
    for name, text in colours.items():
        try:
            theme.parse_colour(str(text))
        except ValueError as error:
            problems.append("%s: %s" % (name, error))
    for role, name in layer.get("pictures", {}).items():
        problems += _picture_problems(folder, role, name)
    if "preview" in layer:
        try:
            if not os.path.isfile(picture_path(folder, str(layer["preview"]))):
                problems.append("no preview file %s" % layer["preview"])
        except ThemeError as error:
            problems.append(str(error))
    return problems


def blink_frames(package, folder, variant=None):
    """The (first, second) PNG data of every blinking picture, as the head unit stores them."""
    pictures, frames = resolve(package, variant)[1], []
    for role, second in blinks(package, variant).items():
        pair = []
        for name in (pictures[role], second):
            with open(picture_path(folder, name), "rb") as handle:
                pair.append(stored(role, handle.read()))
        frames.append(tuple(pair))
    return frames


def _blink_problems(package, folder, variant=None):
    """What is wrong with the second frames of a theme whose other parts are fine."""
    problems, pictures = [], resolve(package, variant)[1]
    for role, name in blinks(package, variant).items():
        if role not in ROLES:
            problems.append("blink: unknown role %s" % role)
        elif [other.size for other in ROLES.values()].count(ROLES[role].size) > 1:
            problems.append("blink: %s has the size of another role, it cannot be told apart" % role)
        elif not isinstance(pictures.get(role), str) or is_tint(pictures[role]):
            problems.append("blink: %s has no picture file for the first frame" % role)
        else:
            problems += ["blink: " + problem for problem in _picture_problems(folder, role, name)]
            if is_tint(name):
                problems.append("blink: %s: the second frame must be a file" % role)
    if problems or not blinks(package, variant):
        return problems
    try:
        theme_blink.pack(blink_frames(package, folder, variant))
    except theme_blink.BlinkError as error:
        return ["blink: %s" % error]
    return []


def check(package, folder):
    """Every problem of a theme as text; an empty list means it can be installed."""
    problems = _layer_problems(folder, package, KNOWN_KEYS)
    if not isinstance(package.get("name"), str) or not package["name"].strip():
        problems.append("no \"name\"")
    if not any(package.get(key) for key in ("colours", "pictures", "marker")):
        problems.append("none of \"colours\", \"pictures\" and \"marker\"")
    variants = package.get("variants", {})
    if not isinstance(variants, dict):
        return problems + ["\"variants\" is not an object"]
    if BASE_VARIANT in variants:
        problems.append("a variant cannot be called %r" % BASE_VARIANT)
    for name, layer in variants.items():
        problems += ["variant %s: %s" % (name, problem) for problem in _layer_problems(folder, layer, VARIANT_KEYS)]
    if not problems:
        problems = _blink_problems(package, folder)
        for name in variants:
            problems += ["variant %s: %s" % (name, problem) for problem in _blink_problems(package, folder, name)]
    return problems


def stored(role, data):
    """The PNG as the head unit has to keep it, so that the screen shows what the theme's picture shows."""
    gain = ROLES[role].gain
    if gain == 1.0:
        return data
    width, height, mode, pixels = png.decode(data)
    darker = bytes(min(255, round(value / gain)) for value in range(256))
    changed = bytearray(bytes(pixels).translate(darker))
    alpha = {"rgba": 3, "graya": 1}.get(mode)
    if alpha is not None:
        changed[alpha::alpha + 1] = pixels[alpha::alpha + 1]
    return png.encode(width, height, bytes(changed), mode)


def load_pictures(folder, pictures):
    """The role -> PNG bytes map of the pictures of a resolved theme; a tint stays its colour."""
    loaded = {}
    for role, name in pictures.items():
        if is_tint(name):
            loaded[role] = name
            continue
        with open(picture_path(folder, name), "rb") as handle:
            loaded[role] = stored(role, handle.read())
    return loaded


def floor_mesh():
    """The shape of the floor as the head unit reads it: two rectangles, each with the whole picture.

    The first one is the floor of the home screen. In a menu the head unit moves the shape one screen to the left, and
    the second one takes its place; the stock shader multiplies u by five there, so that one gets a fifth of it. The
    stock shape spreads two ten-thousandths of the picture over the home screen.
    The file: eleven words (magic, version, ..., vertices, triangles, size of the rest), then one Snappy block, here a
    single literal, with x, y, z, u, v of each corner in pixels from the middle of the 1440x540 screen, and the
    corners of the triangles.
    """
    corners = [corner for left, u in ((-720, 1), (720, 0.2)) for corner in (
        (left, 0, -270, 0, 0), (left + 1440, 0, -270, u, 0), (left + 1440, 0, -84, u, 1), (left, 0, -84, 0, 1))]
    triangles = (0, 1, 3, 1, 2, 3, 4, 5, 7, 5, 6, 7)
    shape = b"".join(struct.pack("<5f", *corner) for corner in corners) + struct.pack("<12H", *triangles)
    block = bytes((len(shape) & 127 | 128, len(shape) >> 7, 60 << 2, len(shape) - 1)) + shape
    return b"RSVI" + struct.pack("<10I", 2, 0, 0, 0, 12, 2, 0, len(corners), 4, len(block)) + block


UKRAINIAN = dict(zip("абвгґдеєжзиіїйклмнопрстуфхцчшщьюя'’", (
    "a b v h g d e ie zh z y i i i k l m n o p r s t u f kh ts ch sh shch - iu ia - -").replace("-", "").split(" ")))


def slug(text):
    """A name as a file name: lower case letters, digits and dashes; Ukrainian letters become Latin ones."""
    latin = "".join(UKRAINIAN.get(letter, letter) for letter in text.lower())
    return re.sub(r"[^a-z0-9]+", "-", latin).strip("-") or "theme"


def _one_line(text):
    """Free text as one value of a flat file."""
    return " ".join(str(text).split())


def flat_name(package, name):
    """The name of one file of a theme in the flat form: the theme's id, two dashes, the path without folders. A
    picture whose name is too long for a file of an app package gets a checksum of the path instead of the path."""
    theme_id = slug(package["name"])
    full = "%s--%s" % (theme_id, name.replace("/", "-"))
    extension = os.path.splitext(full)[1]
    if len(full) <= MAX_FLAT_NAME or extension == ".theme":                 # the variant is read from that name
        return full
    return "%s--%08x%s" % (theme_id[:MAX_FLAT_NAME - 14], zlib.crc32(name.encode("utf-8")), extension)


def flat_text(package, variant=None):
    """The flat file of a theme's base or of one variant."""
    colours, pictures = resolve(package, variant)
    layer = package["variants"][variant] if variant is not None else package
    title = package["name"] if variant is None else "%s %s" % (package["name"], variant)
    lines = [("title", _one_line(title)), ("about", _one_line(layer.get("about", package.get("about", ""))))]
    preview = layer.get("preview", package.get("preview"))
    if preview:
        lines.append(("preview", flat_name(package, preview)))
    if marker(package, variant):
        lines.append(("marker", "#%08X" % theme.parse_colour(marker(package, variant))))
    lines += [("colour", name, "#%08X" % theme.parse_colour(text)) for name, text in colours.items()]
    if not all(is_tint(name) for name in pictures.values()):
        lines.append(("pack", flat_name(package, PACK_FILE)))
    lines += [("tint", ROLES[role].tail, "#%08X" % theme.parse_colour(name)) if is_tint(name)
              else ("picture", ROLES[role].tail, packed_name(name)) for role, name in pictures.items()]
    if blinks(package, variant):
        lines.append(("blink", blink_name(package, variant)))
    return "".join("\t".join(line) + "\n" for line in lines)


def blink_name(package, variant=None):
    """The file with the second frames of a theme's base or of one variant."""
    return flat_name(package, (BASE_VARIANT if variant is None else slug(variant)) + ".blink")


def packed_name(name):
    """The name of a picture inside the tar of its theme: its path without folders."""
    return name.replace("/", "-")


def pack_pictures(pictures):
    """A plain tar of {name: bytes}, the same bytes every time."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for name, data in sorted(pictures.items()):
            member = tarfile.TarInfo(name)
            member.size = len(data)
            archive.addfile(member, io.BytesIO(data))
    return out.getvalue()


def _add(files, name, data):
    """Adds one file; two different ones must not get the same name."""
    if files.setdefault(name, data) != data:
        raise ThemeError("two files would be called %s" % name)


def write_flat(package, folder, out):
    """Writes every variant of a checked theme and its pictures into OUT; returns the names of the files."""
    os.makedirs(out, exist_ok=True)
    layers = [(BASE_VARIANT, None, package)]
    layers += [(slug(name), name, layer) for name, layer in (package.get("variants") or {}).items()]
    files, pictures = {}, {}
    for file_name, variant, layer in layers:
        files[flat_name(package, file_name + ".theme")] = flat_text(package, variant).encode("utf-8")
        if blinks(package, variant):
            files[blink_name(package, variant)] = theme_blink.pack(blink_frames(package, folder, variant))
        for role, name in (layer.get("pictures") or {}).items():
            if is_tint(name):
                continue
            with open(picture_path(folder, name), "rb") as handle:
                _add(pictures, packed_name(name), stored(role, handle.read()))
        if layer.get("preview"):
            with open(picture_path(folder, layer["preview"]), "rb") as handle:
                _add(files, flat_name(package, layer["preview"]), handle.read())
    if pictures:
        files[flat_name(package, PACK_FILE)] = pack_pictures(pictures)
    for name, data in files.items():
        with open(os.path.join(out, name), "wb") as handle:
            handle.write(data)
    return sorted(files)
