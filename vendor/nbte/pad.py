"""Main-menu tile ("pad") facts that host tests can check without an emulator.

The stock pad widgets clip a text line without an ellipsis, so a text that is too long is simply cut on screen.
LINE_ROOM holds the measured room of each text param (characters of the HMI font, ID6 light theme, 1440 x 540;
docs/connecteddrive-weather.md section 18.11, c/nbte_pad.hpp). The font is proportional, so the counts are for
ordinary mixed text. A param that is not listed was not measured.
"""

LINE_ROOM = {
    "LT_Table_ID6L_Com_Pad_NoCall": {
        "Date_TextDay": 3,
        "Date_TextMonth": 12,           # "°C Ivano-Fr." and "-12 / -10 °C" reach the right edge beside "-12"
        "Date_TextYear": 12,
        "Smartphone_Text": 13,
    },
    "LT_Table_ID6L_Not_Pad": {
        "NoMessage_Text": 20,
        "FirstNot_Text": 4,
        "SecondNot_Text": 4,
    },
    "LT_Table_ID6L_CarPlay_Pad": {
        "Phone_Text": 15,               # beside the small icon; "Kamianets-Podils" is where the line is cut
    },
    "LT_Table_ID6L_Pad_Title": {
        "Title_Text": 13,               # "Kamianets-Podi" is where the line is cut
    },
}


def overlong(widget, columns, cells):
    """Cells that do not fit their line: [(column, text, room)].

    columns: the column keys of the pad's CustomMapping model, in order; cells: the texts sent for them, in the same
    order (None for a cell that is not text). Trailing blanks do not count. Columns without a measured room pass.
    """
    if len(columns) != len(cells):
        raise ValueError("%d columns but %d cells" % (len(columns), len(cells)))
    room = LINE_ROOM.get(widget, {})
    return [(column, text, room[column]) for column, text in zip(columns, cells)
            if text is not None and column in room and len(text.rstrip()) > room[column]]
