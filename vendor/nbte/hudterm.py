"""MOST HUDTerminal (FBlock 0x82): the cluster and head-up display drawing interface.

A message is a tuple (instance, function, data). The head unit sends it as StartResultAck; the display answers
ResultAck with the same function, or ErrorAck / Error. Instances: 0 = cluster, 2 = head-up display.

Function ids used by nbte (payloads start with a big-endian u16 handle):
  0x204 SetVisibility      handle, on
  0x20E SwitchVisibility   hide handle, show handle
  0x210 TextareaSetText    handle, encoding byte, text
  0x219 LineWidth          handle, width
  0x21B FillColor          handle, palette index
  0x21D ImageAddPolygon    handle, 0, filled=3, count, count x (s16 x, s16 y)
  0x220 RemoveAllItems     handle

Protocol knowledge from the public HUDTerminal research (st1ng, PirouetteFlip, Sq00ky, JayJay3071, andytrofimov);
no code taken from it.
"""
import re

FBLOCK = 0x82
CLUSTER = 0
HEAD_UP_DISPLAY = 2

OP_START_RESULT_ACK = 0x6
OP_ERROR_ACK = 0x9
OP_RESULT_ACK = 0xD
OP_ERROR = 0xF

SET_VISIBILITY = 0x204
SWITCH_VISIBILITY = 0x20E
TEXTAREA_SET_TEXT = 0x210
LINE_WIDTH = 0x219
FILL_COLOR = 0x21B
IMAGE_ADD_POLYGON = 0x21D
REMOVE_ALL_ITEMS = 0x220

MAX_DATA = 244

_ARGUMENT = re.compile(r"^([0-9a-fA-F]+):([0-9a-fA-F]+):(?:([0-9a-fA-F]):)?((?:[0-9a-fA-F]{2})*)$")


def hudsend_argument(instance, function, data):
    """One sdk/native/hudsend argument: INST:FKT:HEX, all hex."""
    return f"{instance:x}:{function:x}:{data.hex()}"


def hudsend_command(messages, program="hudsend"):
    """Command line that sends the messages from the head unit, in order (sdk/native/hudsend)."""
    return " ".join([program] + [hudsend_argument(*message) for message in messages])


def parse_hudsend_argument(text):
    """INST:FKT:HEX or INST:FKT:OP:HEX -> (instance, function, operation, data); ValueError when malformed.

    Same rules as hs_parse_message in sdk/native/hudsend: instance 8 bits, function 12 bits, op 4 bits.
    """
    match = _ARGUMENT.match(text)
    if not match:
        raise ValueError(f"bad HUDTerminal message {text!r}, expected INST:FKT[:OP]:HEX")
    instance, function = int(match[1], 16), int(match[2], 16)
    operation = int(match[3], 16) if match[3] else OP_START_RESULT_ACK
    data = bytes.fromhex(match[4])
    if instance > 0xFF or function > 0xFFF or len(data) > MAX_DATA:
        raise ValueError(f"HUDTerminal message {text!r} out of range")
    return instance, function, operation, data
