/* nbte_pad.hpp - content of a main-menu tile ("pad") for a plugin app, drawn by a stock HMI pad widget.
 *
 * How a pad gets content (all verified in the emulator with apps/weather 0.3.7, docs/connecteddrive-weather.md
 * sections 14-18):
 *   1. The app XML declares a pad and names the stock widget that draws it; layoutType is ignored by the generator:
 *        <pad id="950" model="96" textModel="97" iconModel="98" weight="10" UUID="..." widgetName="LT_Table_..."/>
 *   2. The pad model is a raListModel with modelType="CustomMapping"; its column keys are the widget's param names
 *      and the column order is the cell order used here:
 *        <raListModel id="96" modelType="CustomMapping"><columns>
 *          <column key="Date_TextDay" targetType="String" defaultValue="2" />     String needs an existing TextDB id
 *          <column key="Smartphone_Icon" targetType="Asset" />
 *          <column key="SmartphoneVisible" targetType="Boolean" />
 *        </columns></raListModel>
 *      A key the widget does not have breaks the pad.
 *   3. The app fills one table row: nbte::PadRow().text("21").text("Kyiv").image(56010).flag(true).show(app, 96);
 *   4. The user picks the pad once in Options > Contents of main menu; the choice is stored per pad UUID and survives
 *      HMI restarts. Until then the tile keeps its stock content. Several pads per app work (own models each).
 *
 * Stock widgets that take a plugin ImageDB picture and draw it without a frame (ID6 light theme, 1440 x 540):
 *   LT_Table_ID6L_Com_Pad_NoCall   Communication tile. Date_TextDay (big number, 3 characters), Date_TextMonth,
 *                                  Date_TextYear (two text lines), Smartphone_Icon (small icon), Smartphone_Text
 *                                  (bottom line), SmartphoneVisible, Smartphone_FirstPhoneVisible,
 *                                  Smartphone_IconVisible (Boolean, all true).
 *   LT_Table_ID6L_Not_Pad          Notifications tile. Notification_Icon (large centred picture), Notification_Text
 *                                  (big text over the picture; send " "), NoMessageVisible (true), NoMessage_Text
 *                                  (one centred line, about 20 characters). With NoMessageVisible false the bottom
 *                                  row is FirstNot_Icon/_Text and SecondNot_Icon/_Text, about 4 characters each.
 *   LT_Table_ID6L_MyV_Pad_VehicleTable   hero car. Vehicle_Graphic: one large picture, no text; scaled to 361 px
 *                                  wide whatever its size (sides in proportion), so draw it 361 px wide.
 *   LT_Table_ID6L_CarPlay_Pad      Carplay_Icon (picture scaled to 150 px wide), under it one centred row:
 *                                  Phone_battery_Icon (scaled to 33 px wide) + Phone_Text (grey, about 15 characters).
 *   LT_Table_ID6L_Pad_Title        a second title row in the tile: Title_Icon (scaled to 53 px wide),
 *                                  Title_IconVisible, Title_Text (about 13 characters); the rest of the tile is empty.
 * Not usable: LT_Table_ID6L_Ent_Pad (opaque 198 x 198 cover box), LT_Table_ID6L_CDr_Pad (plugin pictures get a
 * 0 x 0 frame, only theme pictures show), LT_Table_ID6L_Nav_Pad (only Map_Graphic is drawn), the BON/PSS weather
 * tables (interface only, the factory asserts).
 *
 * Text: text() is rendered as Latin-1, convert UTF-8 before calling it; wtext() takes UTF-8 and is shown whole.
 * textId() sends an id of the app's TextDB
 * zip instead: the HMI shows it in its own language and any script of the UTF-8 "<lang>.txt" renders (Cyrillic
 * verified). Lines clip without an ellipsis; measured room: about 12 characters on the two Com_Pad_NoCall lines
 * beside a 3-character number, about 13 on Smartphone_Text, about 20 on NoMessage_Text (sdk/nbte/pad.py
 * LINE_ROOM; a host test checks an app's texts against it).
 * Pictures come from the app's ImageDB zip (manifest ImageDBFile, "<imageId>.png"); themeImage() takes a
 * preinstalled HMI resource handle instead.
 * HmiMain3D puts plugin pads only in the ConnectedDrive tile (padState 2230); nbte_tilestate.hpp moves them to
 * another home tile at run time (Deck > Widget tile, docs/connecteddrive-weather.md 18.13). A touch on the tile
 * runs the pad "action" (an hmiAction opens its state); a knob press opens the tile's own menu, as for stock tiles
 * (docs/connecteddrive-weather.md 18.12).
 * Params of any stock widget: devtools/padspec/padspec.py pads.
 *
 * Testing a pad, fastest first (apps/README.md, "Як тестувати плитку головного меню"):
 *   1. host pre-render, about a second, no emulator: devtools/tilesim/tilesim.py draw WIDGET Param=text
 *      Param=@picture.png draws the tile the way the stock widget does (HMI font, measured positions) and warns
 *      about lines that would clip; an app wraps it to feed its own cell templates (apps/weather/tools/
 *      tile_preview.py). The MCP tool tile_preview of the idrive-hmi server does the same for an agent.
 *      Widgets it knows: tilesim.py widgets (the five above). It is an approximation, about 98 % of the pixels
 *      of a real frame. The code is sdk/nbte/tilesim; nbte.tilesim.preview is the base of an app's wrapper.
 *   2. the real HMI in the emulator: apps/weather/tools/tile_review.py (set / icons / names, --check GOLDEN.png;
 *      bring puts the tile on screen and picks the pad after an emulator restart). It is a thin user of
 *      sdk/nbte/emu/tiles.py, which does the same for any app.
 *      The app's own screen is reviewed the same way: nbte_dev.hpp + sdk/nbte/emu/screens.py.
 *   3. host tests: line lengths against LINE_ROOM, the pre-render against real frames (apps/weather/tests). */
#ifndef NBTE_PAD_HPP
#define NBTE_PAD_HPP

#include "bmw_pluginapp.hpp"
#include "nbte_utf16.h"

namespace nbte {

class PadRow {
public:
    static const unsigned kMaxColumns = 12;

    PadRow() : m_count(0) {}

    /* Cells are appended in the column order of the CustomMapping model. An empty text is sent as one space: an
     * empty string leaves the previous value on screen. */
    PadRow& text(const char* latin1) {
        const char* value = latin1 && latin1[0] ? latin1 : " ";
        return put(new bmw::Variant::ObjectContainer< bmw::BasicString<char> >(bmw::BasicString<char>(value)));
    }
    /* UTF-8 text sent as a UTF-16 string: the HMI shows it whole, Cyrillic too (no Latin-1 conversion). */
    PadRow& wtext(const char* utf8) {
        unsigned short value[128];
        nbte_utf16(utf8 && utf8[0] ? utf8 : " ", value, 128);
        return put(new bmw::Variant::ObjectContainer< bmw::BasicString<unsigned short> >(value));
    }
    /* A text of the app's TextDB zip (manifest TextDBFile): the HMI picks the language and it is not limited to
     * Latin-1. */
    PadRow& textId(unsigned textDbId) {
        return put(new bmw::Variant::ObjectContainer<bmw::TextID>(bmw::TextID(textDbId)));
    }
    PadRow& image(unsigned imageDbId) {
        return put(new bmw::Variant::ObjectContainer<bmw::ImageID>(bmw::ImageID(imageDbId)));
    }
    PadRow& themeImage(unsigned resourceHandle) {
        return put(new bmw::Variant::ObjectContainer<bmw::PreinstImageID>(bmw::PreinstImageID(resourceHandle)));
    }
    PadRow& flag(bool on) { return put(new bmw::Variant::ObjectContainer<bool>(on)); }

    unsigned count() const { return m_count; }

    /* Sends the row to the pad's raListModel. The cell count must equal the model's column count. */
    void show(bmw::PluginApp* app, unsigned model) {
        if (!m_count) return;
        bmw::DataTableBase table(m_columns, m_count);
        app->updateModel(model, table);
    }

private:
    PadRow(const PadRow&);
    PadRow& operator=(const PadRow&);

    PadRow& put(bmw::Variant::IObjectContainer* cell) {
        if (m_count < kMaxColumns)
            m_columns[m_count++][0].m_obj = cell;
        else
            delete cell;
        return *this;
    }

    bmw::Map<unsigned, bmw::Variant> m_columns[kMaxColumns];
    unsigned m_count;
};

}   // namespace nbte

#endif
