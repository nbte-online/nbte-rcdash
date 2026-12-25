"""Preview static HMI screens locally.

python3 -m nbte.statepreview APP.xml [--list | --check | --sheet] [--state ID] [--out FILE.png] [--scale N]

T63 gives a 540-unit canvas and content origin (180, 63). Assume content-relative coordinates
and six equal rows in 477 units with 658 units for text (nbte.labels). Images and positioned
components overlay the list. Hidden components take no space. Lists stand for one placeholder
row. Only the initial viewport is drawn. Row sizes, text widths and overlap warnings are estimates.
No runtime models, scrolling, LT style metrics or artwork. Pillow uses its own default font.
Without Pillow the preview is a text outline on stdout.
"""

import argparse
from dataclasses import dataclass
from pathlib import Path
import sys
from xml.etree import ElementTree

WIDTH, HEIGHT = 1440, 540
LEFT, TOP = 180, 63
ROW_WIDTH = 702


@dataclass
class Box:
    """Visible component in canvas coordinates."""

    name: str
    text: str
    x: int
    y: int
    width: int
    height: int

    def overlaps(self, other):
        """Touching edges are allowed."""
        return (self.x < other.x + other.width and other.x < self.x + self.width
                and self.y < other.y + other.height and other.y < self.y + self.height)


def layout(state):
    """Place rows in XML order, preserving explicit dimensions and offsets."""
    cursor = row = 0
    for item in state.findall("components/*"):
        props = {p.get("id"): p.get("value", "") for p in item.findall("properties/property")}
        if props.get("3", "").lower() in ("false", "0"):
            continue
        overlay = item.tag == "image" or "20" in props or "21" in props
        name = f"{item.tag} {item.get('id', '?')}"
        try:
            x = int(props.get("20", 0))
            y = int(props.get("21", 0 if overlay else cursor))
            width = int(props.get("9", ROW_WIDTH))
            height = int(props.get("10", 79 + row % 2))
            if min(width, height) <= 0:
                raise ValueError
        except ValueError:
            raise ValueError(f"{name}: invalid geometry") from None
        yield Box(name, item.get("text", ""), LEFT + x, TOP + y, width, height)
        if not overlay:
            cursor += height
            row += 1


def identifiers(nodes, kind, errors):
    """Collect numeric ids within a declaration group."""
    seen = set()
    for node in nodes:
        key = node.get("id", "")
        if not key.isascii() or not key.isdecimal():
            errors.append(f"{node.tag}: missing or invalid id {key!r}")
        elif key in seen:
            errors.append(f"duplicate {kind} id {key}")
        seen.add(key)
    return seen


def validate(app, errors):
    """Check app-wide declarations and references including popup targets."""
    models = identifiers(app.findall("models/*"), "model", errors)
    actions = identifiers(app.findall("actions/*"), "action", errors)
    targets = identifiers(app.findall("hmiStates/*"), "state", errors)
    targets |= identifiers(app.iter("pad"), "pad", errors)   # a focusEvent may open a home card (pad) too
    identifiers(app.findall("events/*"), "event", errors)
    components = identifiers(app.findall("hmiStates/*/components/*"), "component", errors)
    for node in app.iter():
        name = f"{node.tag} {node.get('id', '?')}"
        if node.tag in ("hmiAction", "focusEvent", "popupEvent") and "target" not in node.attrib:
            errors.append(f"{name}: missing target")
        for key, value in node.items():
            if key == "target" and node.tag == "focusEvent":
                known = targets | components   # a focusEvent may focus a component, e.g. a list (UiLab ring lab)
            elif key in ("target", "parentId"):
                known = targets
            elif key == "model" or key.endswith("Model"):
                known = models
            elif key == "action" or key.endswith("Action"):
                known = actions
            else:
                continue
            if value not in known:
                errors.append(f"{name}: unknown {key} {value}")


def warnings(boxes):
    """Estimate 40-unit proportional text without installed font dependencies."""
    for index, box in enumerate(boxes):
        width = sum(10 if c in " ilI.,:!" else 30 if c in "MW@" else 20 for c in box.text)
        if width and width > box.width - 44:
            yield f"{box.name}: text may not fit: {box.text}"
        for previous in boxes[:index]:
            if box.overlaps(previous):
                yield f"{box.name} overlaps {previous.name}"


def screens(path, selected, errors):
    """Load regular screens and validate references against the full app."""
    root = ElementTree.parse(path).getroot()
    app = root if root.tag == "pluginApp" else root.find("pluginApp")
    if app is None:
        raise ValueError("missing pluginApp")
    validate(app, errors)
    result = []
    for state in app.findall("hmiStates/hmiState"):
        key = state.get("id", "?")
        if selected is None or selected == key:
            boxes = list(layout(state))
            errors.extend(f"state {key}: {message}" for message in warnings(boxes))
            result.append((key, state.get("text", ""), boxes))
    if not result:
        raise ValueError(f"unknown state {selected}" if selected else "no hmiState")
    return result


def picture(image, draw, font, title, boxes):
    """Draw outlines and clip each caption to its visible area."""
    canvas = image.new("RGB", (WIDTH, HEIGHT), "#101922")
    pen = draw.Draw(canvas)

    def caption(x, y, w, h, text):
        """Clip text to the box so adjacent rows remain readable."""
        w, h = min(w, WIDTH - x), min(h, HEIGHT - y)
        if w <= 0 or h <= 0 or x + w <= 0 or y + h <= 0:
            return
        mask = image.new("L", (min(w, WIDTH), min(h, HEIGHT)))
        try:
            draw.Draw(mask).text((0, 0), text, font=font, fill=255)
        except UnicodeEncodeError:
            draw.Draw(mask).text((0, 0), text.encode("ascii", "replace").decode(), font=font, fill=255)
        canvas.paste("white", (x, y), mask)

    caption(LEFT, 12, WIDTH - LEFT, TOP - 12, title)
    for box in boxes:
        x, y, w, h = box.x, box.y, box.width, box.height
        color = "#7ecce3" if box.name.startswith("label ") else "#efba70"
        pen.rectangle((x, y, x + w - 1, y + h - 1), outline=color, width=2)
        caption(x + 22, y + 4, w - 44, h - 4, box.text if box.text.strip() else box.name)
        if box.text.strip():
            caption(x + 22, y + 40, w - 44, h - 40, box.name)
    return canvas


def preview(states, args):
    """Write numbered files for multiple screens or stack them vertically."""
    try:
        from PIL import Image, ImageDraw, ImageFont
    except ImportError:
        for key, title, boxes in states:
            print(key, title)
            for box in boxes:
                print(f"  | {box.name} ({box.x},{box.y}) {box.width}x{box.height} | {box.text}")
        return
    try:
        font = ImageFont.load_default(size=26)
    except TypeError:
        font = ImageFont.load_default()
    size = int(WIDTH * args.scale), int(HEIGHT * args.scale)
    sheet = Image.new("RGB", (size[0], size[1] * len(states))) if args.sheet else None
    out = args.out or args.xml.with_suffix(".png")
    for index, (key, title, boxes) in enumerate(states):
        frame = picture(Image, ImageDraw, font, f"{key}   {title}", boxes).resize(size)
        if sheet is not None:
            sheet.paste(frame, (0, index * size[1]))
        else:
            path = out if len(states) == 1 else out.with_name(f"{out.stem}-{key}.png")
            frame.save(path, "PNG")
            print(path)
    if sheet is not None:
        sheet.save(out, "PNG")
        print(out)


def main(argv=None):
    """Run a local preview or a validation-only pass."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("xml", type=Path)
    parser.add_argument("--state")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--scale", type=float, default=1)
    mode = parser.add_mutually_exclusive_group()
    for option in ("--sheet", "--list", "--check"):
        mode.add_argument(option, action="store_true")
    args = parser.parse_args(argv)
    errors = []
    try:
        states = screens(args.xml, args.state, errors)
        if args.check:
            for error in errors:
                print(error, file=sys.stderr)
            return int(bool(errors))
        if args.list:
            for key, title, _ in states:
                print(key, title)
        else:
            if args.out and args.out.suffix.lower() != ".png":
                raise ValueError("--out must end in .png")
            if not 0.01 <= args.scale <= 4:
                raise ValueError("--scale must be between 0.01 and 4")
            preview(states, args)
    except (ElementTree.ParseError, OSError, ValueError, OverflowError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
