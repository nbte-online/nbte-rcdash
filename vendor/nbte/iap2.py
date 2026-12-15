"""iAP2 route guidance: what an iPhone sends during CarPlay turn-by-turn, decoded into hints for nbte.nav.

    python3 -m nbte.iap2 demo                 a synthetic drive: the hints it decodes to, one per line
    python3 -m nbte.iap2 hudsend [TARGET]     the same drive as head unit command lines (sdk/native/hudsend)
    python3 -m nbte.iap2 media                a synthetic play queue as command lines for the cluster's media list

Pure parsing and building, no I/O. The host half of T12 (docs/carplay-nav.md): the code that will sit in the head
unit's iAP2 process is checked against the byte streams built here, and the decoded hints drive sdk/native/hudsend in
the emulator.

Framing (Apple iAP2): a link packet is FF 5A, u16 length of the whole packet, control byte, sequence, acknowledge,
session, header checksum, then payload and payload checksum; a checksum makes the byte sum zero. A control session
message is 40 40, u16 length, u16 id, then parameters: u16 length (with its 4 header bytes), u16 id, data.

Message and parameter numbers are second-hand: taken from the description of the route guidance messages in
st1ng/nbtevo-carplay-advanced (which credits mib2q-carplay-rgi), not from a capture of our own. Value widths that
the description leaves open are read tolerantly (any big-endian integer width). To be confirmed on a recorded
session before anything goes to the car.

Now playing (docs/media-list-carplay-cluster.md): the phone sends NowPlayingUpdate with the current track and its
place in the play queue, never the queue's other titles. Its numbers are from memory of the public descriptions
of the accessory protocol and equally unconfirmed.
"""
import struct
import sys
from dataclasses import dataclass, field

from nbte import hudterm, kilist, nav

LINK_START = b"\xff\x5a"
LINK_HEADER = 9
CONTROL_START = b"\x40\x40"
SYN = 0x80                               # control byte: link (re)synchronisation, sequence numbers start over

IDENTIFICATION = 0x1D01
IDENTIFICATION_ACCEPTED = 0x1D02
AUTHENTICATION_SUCCEEDED = 0xAA05
START_ROUTE_GUIDANCE = 0x5200
ROUTE_GUIDANCE_UPDATE = 0x5201
MANEUVER_UPDATE = 0x5202
STOP_ROUTE_GUIDANCE = 0x5203
LANE_GUIDANCE = 0x5204
NOW_PLAYING_UPDATE = 0x5001             # StartNowPlayingUpdates 0x5000 asks for it, 0x5002 stops it

# RouteGuidanceUpdate parameters
ROUTE_STATE, CURRENT_ROAD, DESTINATION = 1, 3, 4
DISTANCE_TO_MANEUVER, DISTANCE_TO_MANEUVER_TEXT, DISTANCE_TO_MANEUVER_UNIT = 10, 11, 12
MANEUVER_LIST = 13
# ManeuverUpdate parameters
MANEUVER_INDEX, MANEUVER_DESCRIPTION, MANEUVER_TYPE, ROAD_AFTER = 1, 2, 3, 4
DRIVING_SIDE, JUNCTION_TYPE, JUNCTION_ANGLES, EXIT_ANGLE = 8, 9, 10, 11

# NowPlayingUpdate: two groups of parameters, each a parameter list of its own
MEDIA_ITEM, PLAYBACK = 0, 1
ITEM_TITLE, ITEM_ALBUM, ITEM_ARTIST = 1, 6, 12
PLAYBACK_STATUS, PLAYBACK_QUEUE_INDEX, PLAYBACK_QUEUE_COUNT, PLAYBACK_APP_NAME = 0, 2, 3, 7
STOPPED, PLAYING, PAUSED = 0, 1, 2

UNITS = {0: "km", 1: "mi", 2: "m", 3: "yd", 4: "ft"}

# Maneuver types with a fixed direction; the others (roundabouts, forks, ramps, arrival) go by the exit angle.
ARROW_OF_TYPE = {1: "left", 20: "left", 47: "left", 2: "right", 21: "right", 48: "right",
                 49: "slight_left", 50: "slight_right", 4: "uturn", 18: "uturn", 26: "uturn", 51: "straight"}
SLIGHT_FROM, TURN_FROM, UTURN_FROM = 20, 65, 165        # degrees off straight ahead


def checksum(data):
    return -sum(data) & 0xFF


def parameter(number, data=b""):
    return struct.pack(">HH", len(data) + 4, number) + data


def control_message(message, parameters=()):
    body = b"".join(parameter(number, data) for number, data in parameters)
    return CONTROL_START + struct.pack(">HH", len(body) + 6, message) + body


def link_packet(payload, sequence, acknowledge=0, control=0x40, session=1):
    """One iAP2 link packet: header with its checksum, then the payload with its own (none when empty)."""
    length = LINK_HEADER + (len(payload) + 1 if payload else 0)
    header = LINK_START + struct.pack(">HBBBB", length, control, sequence & 0xFF, acknowledge & 0xFF, session)
    header += bytes([checksum(header)])
    return header + (payload + bytes([checksum(payload)]) if payload else b"")


def parse_parameters(body):
    """[(number, data)]; ValueError when a length runs past the end."""
    found, at = [], 0
    while at < len(body):
        if at + 4 > len(body):
            raise ValueError("parameter header cut short")
        length, number = struct.unpack_from(">HH", body, at)
        if length < 4 or at + length > len(body):
            raise ValueError("parameter %d has length %d" % (number, length))
        found.append((number, body[at + 4:at + length]))
        at += length
    return found


def parse_control(payload):
    """(message id, [(number, data)]) of one control session message."""
    if len(payload) < 6 or payload[:2] != CONTROL_START:
        raise ValueError("not a control session message")
    length, message = struct.unpack_from(">HH", payload, 2)
    if length != len(payload):
        raise ValueError("message length %d in %d bytes" % (length, len(payload)))
    return message, parse_parameters(payload[6:])


class LinkReader:
    """Splits a byte stream that arrives in arbitrary pieces into link packets.

    feed() returns [(control byte, sequence, acknowledge, session, payload)]. Bytes that are not a packet with
    correct checksums are skipped up to the next FF 5A, so a damaged stretch costs only the packets it covers.
    """

    def __init__(self):
        self.pending = b""

    def feed(self, data):
        """Adds received bytes; returns the packets completed by them."""
        self.pending += data
        packets = []
        while True:
            start = self.pending.find(LINK_START)
            if start < 0:
                self.pending = self.pending[-1:] if self.pending.endswith(LINK_START[:1]) else b""
                return packets
            self.pending = self.pending[start:]
            if len(self.pending) < LINK_HEADER:
                return packets
            length, control, sequence, acknowledge, session = struct.unpack_from(">HBBBB", self.pending, 2)
            if sum(self.pending[:LINK_HEADER]) & 0xFF or length < LINK_HEADER or length == LINK_HEADER + 1:
                self.pending = self.pending[2:]
                continue
            if len(self.pending) < length:
                return packets
            payload = self.pending[LINK_HEADER:length]
            if payload and sum(payload) & 0xFF:
                self.pending = self.pending[2:]
                continue
            packets.append((control, sequence, acknowledge, session, payload[:-1]))
            self.pending = self.pending[length:]


def number(data):
    return int.from_bytes(data, "big")


def text(data):
    return data.split(b"\x00", 1)[0].decode("utf-8", "replace")


def angle(data):
    return int.from_bytes(data, "big", signed=True)


def arrow_of(maneuver_type, exit_angle=None):
    """Name of the nbte.nav arrow for a maneuver; the exit angle is degrees clockwise from straight ahead."""
    if maneuver_type in ARROW_OF_TYPE:
        return ARROW_OF_TYPE[maneuver_type]
    if exit_angle is None:
        return "straight"
    turn = abs(exit_angle)
    if turn < SLIGHT_FROM:
        return "straight"
    if turn >= UTURN_FROM:
        return "uturn"
    side = "right" if exit_angle > 0 else "left"
    return side if turn >= TURN_FROM else "slight_" + side


@dataclass
class Maneuver:
    """One entry of the phone's manoeuvre list: what to do, at which exit angle, on which road."""

    type: int = None
    exit_angle: int = None
    description: str = ""
    road: str = ""


@dataclass
class Guidance:
    """What the phone has told so far; hint() is what the displays should show now."""
    route_state: int = None
    current_road: str = ""
    destination: str = ""
    distance_text: str = ""
    distance_unit: int = None
    upcoming: list = field(default_factory=list)            # maneuver indexes, the current one first
    maneuvers: dict = field(default_factory=dict)

    def apply(self, message, parameters):
        """Takes one control message; True when it was a route guidance message."""
        if message == ROUTE_GUIDANCE_UPDATE:
            for parameter_id, data in parameters:
                if parameter_id == ROUTE_STATE:
                    self.route_state = number(data)
                elif parameter_id == CURRENT_ROAD:
                    self.current_road = text(data)
                elif parameter_id == DESTINATION:
                    self.destination = text(data)
                elif parameter_id == DISTANCE_TO_MANEUVER_TEXT:
                    self.distance_text = text(data)
                elif parameter_id == DISTANCE_TO_MANEUVER_UNIT:
                    self.distance_unit = number(data)
                elif parameter_id == MANEUVER_LIST:
                    self.upcoming = [number(data[at:at + 2]) for at in range(0, len(data) - 1, 2)]
        elif message == MANEUVER_UPDATE:
            fields = dict(parameters)
            if MANEUVER_INDEX not in fields:
                return True
            maneuver = self.maneuvers.setdefault(number(fields[MANEUVER_INDEX]), Maneuver())
            if MANEUVER_TYPE in fields:
                maneuver.type = number(fields[MANEUVER_TYPE])
            if EXIT_ANGLE in fields:
                maneuver.exit_angle = angle(fields[EXIT_ANGLE])
            if MANEUVER_DESCRIPTION in fields:
                maneuver.description = text(fields[MANEUVER_DESCRIPTION])
            if ROAD_AFTER in fields:
                maneuver.road = text(fields[ROAD_AFTER])
        else:
            return message == LANE_GUIDANCE
        return True

    def reset(self):
        self.__init__()

    def hint(self):
        """(arrow, distance, unit) for nbte.nav, or None: nothing to show, or the current maneuver is not known yet.

        A hint is never guessed: without the maneuver's type or the phone's distance text the displays stay as
        they are (the caller hides them after its own timeout).
        """
        if not self.upcoming or self.distance_unit not in UNITS or not self.distance_text:
            return None
        maneuver = self.maneuvers.get(self.upcoming[0])
        if maneuver is None or maneuver.type is None:
            return None
        return arrow_of(maneuver.type, maneuver.exit_angle), self.distance_text, UNITS[self.distance_unit]


@dataclass
class NowPlaying:
    """What the phone has told about the track it plays. Updates are deltas: a field stays until it is sent again.

    The phone names only the current track, so the titles around it are known only once they were played:
    `titles` keeps them by queue index. A title is filed only when its message also carries the queue index,
    never paired with an index from another message; a new queue length empties it.
    """
    title: str = ""
    artist: str = ""
    album: str = ""
    app: str = ""
    status: int = None
    queue_index: int = None
    queue_count: int = None
    titles: dict = field(default_factory=dict)

    def apply(self, message, parameters):
        """Takes one control message; True when it was a now playing update."""
        if message != NOW_PLAYING_UPDATE:
            return False
        groups = dict(parameters)
        item = dict(parse_parameters(groups.get(MEDIA_ITEM, b"")))
        playback = dict(parse_parameters(groups.get(PLAYBACK, b"")))
        if PLAYBACK_QUEUE_COUNT in playback and number(playback[PLAYBACK_QUEUE_COUNT]) != self.queue_count:
            self.queue_count = number(playback[PLAYBACK_QUEUE_COUNT])
            self.titles = {}
        if PLAYBACK_QUEUE_INDEX in playback:
            self.queue_index = number(playback[PLAYBACK_QUEUE_INDEX])
        if PLAYBACK_STATUS in playback:
            self.status = number(playback[PLAYBACK_STATUS])
        if PLAYBACK_APP_NAME in playback:
            self.app = text(playback[PLAYBACK_APP_NAME])
        if ITEM_TITLE in item:
            self.title = text(item[ITEM_TITLE])
            if PLAYBACK_QUEUE_INDEX in playback:
                self.titles[self.queue_index] = self.title
        if ITEM_ARTIST in item:
            self.artist = text(item[ITEM_ARTIST])
        if ITEM_ALBUM in item:
            self.album = text(item[ITEM_ALBUM])
        return True

    def reset(self):
        self.__init__()

    def track(self):
        """kilist.Track to show now, or None: nothing plays or the title is not known. Never guessed."""
        if not self.title or self.status == STOPPED:
            return None
        index = self.queue_index
        filed = index is not None and self.titles.get(index) == self.title
        return kilist.Track(self.title, self.artist, index, self.queue_count,
                            self.titles.get(index - 1, "") if filed and index else "",
                            self.titles.get(index + 1, "") if filed else "")


class Session:
    """Phone-to-accessory byte stream in, hints out: the link reader and the guidance state together."""

    def __init__(self):
        self.reader = LinkReader()
        self.guidance = Guidance()
        self.playing = NowPlaying()

    def feed(self, data):
        """Hints that changed while these bytes were taken, in order; None means the hint went away."""
        changes, before = [], self.guidance.hint()
        for control, _sequence, _acknowledge, _session, payload in self.reader.feed(data):
            if control & SYN:
                self.guidance.reset()
                self.playing.reset()
            elif payload[:2] == CONTROL_START:
                try:
                    message, parameters = parse_control(payload)
                    self.guidance.apply(message, parameters) or self.playing.apply(message, parameters)
                except ValueError:
                    continue                                    # a message we cannot read changes nothing
            now = self.guidance.hint()
            if now != before:
                changes.append(now)
                before = now
        return changes


def demo_stream(route=nav.DEMO_ROUTE):
    """Phone-to-accessory bytes of a drive along the route [(arrow, distance, unit)], one maneuver per arrow run."""
    type_of = {"left": 1, "right": 2, "slight_left": 49, "slight_right": 50, "uturn": 4, "straight": 51}
    unit_of = {name: code for code, name in UNITS.items()}
    stream, sequence, index, previous = b"", 0, -1, None
    for arrow, distance, unit in route:
        messages = []
        if arrow != previous:
            index, previous = index + 1, arrow
            messages.append(control_message(MANEUVER_UPDATE, [
                (MANEUVER_INDEX, struct.pack(">H", index)), (MANEUVER_TYPE, bytes([type_of[arrow]]))]))
        messages.append(control_message(ROUTE_GUIDANCE_UPDATE, [
            (ROUTE_STATE, b"\x01"), (MANEUVER_LIST, struct.pack(">H", index)),
            (DISTANCE_TO_MANEUVER_TEXT, distance.encode() + b"\x00"),
            (DISTANCE_TO_MANEUVER_UNIT, bytes([unit_of[unit]]))]))
        for message in messages:
            stream += link_packet(message, sequence)
            sequence += 1
    return stream


DEMO_QUEUE = [("Autobahn", "Kraftwerk"), ("Blue Monday", "New Order"), ("Enjoy the Silence", "Depeche Mode"),
              ("Around the World", "Daft Punk")]


def now_playing_message(title=None, artist=None, queue_index=None, queue_count=None, status=None):
    """NowPlayingUpdate with the fields given."""
    item = [(ITEM_TITLE, title), (ITEM_ARTIST, artist)]
    playback = [(PLAYBACK_STATUS, status), (PLAYBACK_QUEUE_INDEX, queue_index), (PLAYBACK_QUEUE_COUNT, queue_count)]
    groups = []
    body = b"".join(parameter(number, value.encode() + b"\x00") for number, value in item if value is not None)
    if body:
        groups.append((MEDIA_ITEM, body))
    body = b"".join(parameter(number, struct.pack(">B" if number == PLAYBACK_STATUS else ">I", value))
                    for number, value in playback if value is not None)
    if body:
        groups.append((PLAYBACK, body))
    return control_message(NOW_PLAYING_UPDATE, groups)


def demo_media_stream(queue=DEMO_QUEUE, order=(0, 1, 2, 1, 3)):
    """Phone-to-accessory bytes of a phone playing the queue rows in `order`, then stopping."""
    stream = b""
    for sequence, index in enumerate(order):
        title, artist = queue[index]
        stream += link_packet(now_playing_message(title, artist, index, len(queue), PLAYING), sequence)
    return stream + link_packet(now_playing_message(status=STOPPED), len(order))


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    command, rest = (args[0], args[1:]) if args else ("", [])
    hints = Session().feed(demo_stream())
    if command == "media":
        session = Session()
        reader, stream = LinkReader(), demo_media_stream()
        for packet in reader.feed(stream):
            session.playing.apply(*parse_control(packet[4]))
            print(kilist.hudsend_command(kilist.track_messages(session.playing.track())))
    elif command == "demo":
        for hint in hints:
            print(" ".join(hint) if hint else "(hidden)")
    elif command == "hudsend":
        target = rest[0] if rest else "both"
        for hint in hints:
            print(hudterm.hudsend_command(nav.show_messages(*hint, target) if hint else nav.hide_messages(target)))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
