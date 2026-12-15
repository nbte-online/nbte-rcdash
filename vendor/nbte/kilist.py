"""KIList: the list a 6WB instrument cluster shows inside the rev counter, e.g. the media list.

The head unit hosts MOST FBlock 0xCA KombiMiscFkts and sends three Status messages; the cluster only displays:

    0xC01 KIListInfo       view, icon, title, subtitle
    0xC02 KIListContent    the rows on screen (the cluster shows three; the head unit does the scrolling)
    0xC03 KIListPosition   which of the rows on screen has the cursor

The cluster takes a set only when the list id is the same in all three: byte 0 of Info and of Position, and the
third byte of the first Content row (its parser skips that byte in every row). Position is the message that
makes it take the set, so it goes last. Pure building and parsing, no I/O.

Layouts were read from the cluster firmware's parsers (BO03 GSS 007_003_005: Info 0x80126a40, Content 0x80126d10),
big-endian, texts UTF-16BE with a NUL, at most 25 characters. What the numbers do was seen on the emulated 6WB
(bimmulator tools/kombi_kilist.py, pictures in docs/img/kilist-*.png); fields that changed nothing there keep a
neutral name. Still to be compared with a head unit trace (docs/media-list-carplay-cluster.md).
"""
import struct
from dataclasses import dataclass

FBLOCK = 0xCA
INFO, CONTENT, POSITION = 0xC01, 0xC02, 0xC03
OP_STATUS = 0xC
KOMBI_NODE = 0x0102                      # MOST node address of the instrument cluster
MAX_ROWS = 30                            # rows the Content parser takes
VISIBLE_ROWS = 3                         # rows the list view draws
MAX_TEXT = 25                            # the parsers stop at 26 UTF-16 units including the NUL
END_OF_ROWS = b"\xff\xff"

# Info: what the rev counter area shows.
VIEW_OFF, VIEW_TITLE_WAIT, VIEW_TITLE, VIEW_MENU, VIEW_LIST = range(5)
# VIEW_TITLE_WAIT: title + subtitle and a spinner; VIEW_TITLE: title + subtitle; VIEW_LIST: three rows + cursor.
# VIEW_MENU (five rows with a selection in the firmware) left the dials on screen in the emulator.
ICON_NONE, ICON_MUSIC, ICON_PHONE, ICON_VOICE_ACTIVE, ICON_VOICE = 0, 1, 8, 10, 11     # 1-7 music, 8-9 phone
MAX_LEVEL = 5                            # bars at the right of the first row; above 5 none are drawn
NO_LEVEL = MAX_LEVEL + 1                 # none of the bars lit (their outline stays in the list view)
# Row.kind 3 draws no text (the firmware puts a symbol there instead).
KIND_TEXT, KIND_SYMBOL = 0, 3


@dataclass(frozen=True)
class Row:
    """One row of the list in the 6WB rev counter."""

    text: str
    number: int = 0                      # u16 the head unit gives the row
    kind: int = KIND_TEXT                # < 4
    dimmed: int = 1                      # < 2: 1 grey like the stock lists, 0 white
    extra: int = 0                       # < 4, no visible effect in the list view
    symbol: int = 0                      # < 3, used by rows of KIND_SYMBOL


def utf16(text):
    """Text field: encoding byte 0 (UTF-16), the text cut to what the cluster reads, NUL.

    The limit counts UTF-16 units; a character that needs two of them is never cut in half.
    """
    units = text.encode("utf-16-be", "replace")[:2 * MAX_TEXT]
    if len(units) >= 2 and 0xD8 <= units[-2] <= 0xDB:
        units = units[:-2]
    return b"\x00" + units + b"\x00\x00"


def below(value, limit, name):
    if not 0 <= value < limit:
        raise ValueError("%s must be below %d, got %d" % (name, limit, value))
    return value


def info(list_id, title, subtitle="", view=VIEW_LIST, icon=ICON_MUSIC, flag=1, level=0, top=1, line=4):
    """KIListInfo payload. top: the upper separator (0 none); line: the lower line (0 none, 1-4 its colour)."""
    return (bytes([list_id & 0xFF, below(icon, 12, "icon"), below(flag, 2, "flag")]) + struct.pack(">H", level)
            + utf16(title) + utf16(subtitle)
            + bytes([below(view, 5, "view"), below(top, 5, "top"), below(line, 5, "line")]))


def content(list_id, rows, first=0):
    """KIListContent payload; first is the u16 after the list id (no visible effect in the emulator)."""
    if len(rows) > MAX_ROWS:
        raise ValueError("the cluster takes at most %d rows, got %d" % (MAX_ROWS, len(rows)))
    data = bytes([list_id & 0xFF]) + struct.pack(">H", first)
    for row in rows:
        data += struct.pack(">HBBBB", row.number, list_id & 0xFF, below(row.kind, 4, "kind"),
                            below(row.dimmed, 2, "dimmed"), below(row.extra, 4, "extra"))
        data += utf16(row.text) + bytes([below(row.symbol, 3, "symbol")])
    return data + END_OF_ROWS


def position(list_id, cursor_row, first=0, second=0):
    """KIListPosition payload. cursor_row: 1-3 = the row on screen with the cursor, 0 = no cursor.

    The cursor is the third u16; the two before it changed nothing in the list view.
    """
    return bytes([list_id & 0xFF]) + struct.pack(">HHH", first, second, below(cursor_row, VISIBLE_ROWS + 1, "cursor"))


def window(texts, current, list_id=1, title="", level=0, icon=ICON_MUSIC):
    """The three messages [(function, payload)] that show a long list scrolled to its current row."""
    if not 0 <= current < len(texts):
        raise ValueError("current row %d of %d" % (current, len(texts)))
    first = max(0, min(current - 1, len(texts) - VISIBLE_ROWS))
    rows = [Row(text, number=first + offset) for offset, text in enumerate(texts[first:first + VISIBLE_ROWS])]
    return [(INFO, info(list_id, title, level=level, icon=icon)), (CONTENT, content(list_id, rows, first)),
            (POSITION, position(list_id, current - first + 1, first, len(texts)))]


def title(list_id, first_line, second_line="", icon=ICON_MUSIC, waiting=False):
    """The three messages for two lines of text without a list (e.g. track and artist)."""
    view = VIEW_TITLE_WAIT if waiting else VIEW_TITLE
    return [(INFO, info(list_id, first_line, second_line, view=view, icon=icon, line=0)),
            (CONTENT, content(list_id, [Row("")])), (POSITION, position(list_id, 0))]


@dataclass(frozen=True)
class Track:
    """The track a phone plays; index and count place it in the play queue (None unknown), the neighbours are
    the titles before and after it when they are known ("" otherwise)."""
    title: str
    artist: str = ""
    index: int = None
    count: int = None
    previous: str = ""
    following: str = ""


def place(track):
    """"3/12", or "" when the phone gave no usable place in the queue."""
    if track.index is None or not track.count or track.index >= track.count:
        return ""
    return "%d/%d" % (track.index + 1, track.count)


def track_messages(track, list_id=1):
    """The three messages for a track: a list with the cursor on it when a neighbour is known, else two lines
    (title; place and artist). None gives the area back to the dials."""
    if track is None:
        return off(list_id)
    texts = [text for text in (track.previous, track.title, track.following) if text]
    if len(texts) > 1:
        current = 1 if track.previous else 0
        rows = [Row(text) for text in texts]
        return [(INFO, info(list_id, place(track), level=NO_LEVEL)), (CONTENT, content(list_id, rows)),
                (POSITION, position(list_id, current + 1))]
    return title(list_id, track.title, " ".join(part for part in (place(track), track.artist) if part))


def off(list_id=1):
    """The three messages that give the area back to the dials."""
    return [(INFO, info(list_id, "", view=VIEW_OFF)), (CONTENT, content(list_id, [Row("")])),
            (POSITION, position(list_id, 0))]


def hudsend_command(messages, program="hudsend", target=KOMBI_NODE, instance=1):
    """Command line that publishes [(function, payload)] from the head unit: sdk/native/hudsend hosts FBlock 0xCA there
    and sends each message as Status to the cluster node."""
    arguments = ["%x:%x:%x:%s" % (instance, function, OP_STATUS, data.hex()) for function, data in messages]
    return " ".join([program, "-H", "%x@%x" % (FBLOCK, target)] + arguments)


def read_text(data, at):
    """(text, offset after it) of a text field at `at`."""
    if data[at] != 0:
        raise ValueError("text encoding %d at %d" % (data[at], at))
    end = at + 1
    while data[end:end + 2] != b"\x00\x00":
        end += 2
        if end + 2 > len(data):
            raise ValueError("text without its NUL")
    return data[at + 1:end].decode("utf-16-be"), end + 2


def parse_content(data):
    """(list id, first, [Row]) of a KIListContent payload."""
    list_id, first = data[0], struct.unpack_from(">H", data, 1)[0]
    rows, at = [], 3
    while data[at:at + 2] != END_OF_ROWS:
        if at + 7 > len(data):
            raise ValueError("rows without the FF FF end")
        number, _row_list_id, kind, dimmed, extra = struct.unpack_from(">HBBBB", data, at)
        text, at = read_text(data, at + 6)
        rows.append(Row(text, number, kind, dimmed, extra, data[at]))
        at += 1
    return list_id, first, rows
