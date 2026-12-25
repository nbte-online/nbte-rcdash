// header_probe.cpp - references every out-of-line declaration of bmw_pluginapp.hpp, so the linked probe plugin's
// undefined-symbol table is exactly the set of firmware symbols the header relies on. Built and checked by
// apps/sdk/check_symbols.py; never deployed or run.
#include "bmw_pluginapp.hpp"
#include "nbte_pad.hpp"

namespace {

bool stub(void*, const bmw::Parcel&) { return true; }
bool mapStub(void*, const bmw::Map<unsigned, bmw::Variant>&) { return true; }

} // namespace

extern "C" __attribute__((visibility("default"))) void header_probe(bmw::PluginApp* app, bmw::IDispatcher& dispatcher,
                                                                    const bmw::Bundle& bundle, bmw::Runnable* runnable) {
    // BasicString
    bmw::BasicString<char> text("probe");
    bmw::BasicString<char> copy(text);
    copy = text;

    // Parcel: constructors, writers, readers
    unsigned char bytes[4] = {0, 0, 0, 1};
    bmw::Parcel empty;
    bmw::Parcel fromBool(true);
    bmw::Parcel fromInt(1);
    bmw::Parcel fromUnsigned(1u);
    bmw::Parcel fromFloat(1.0f);
    bmw::Parcel fromString(text);
    bmw::Parcel fromBytes(bytes, sizeof bytes);
    bmw::Parcel fromCopy(fromBytes);
    empty.writeBool(true);
    empty.writeInt32(1);
    empty.writeUInt32(1u);
    empty.writeFloat32(1.0f);
    empty.writeString(text);
    empty.writeData(bytes, sizeof bytes);
    bool b;
    int i;
    unsigned u;
    short sh;
    unsigned char uc;
    float f;
    fromCopy.readBool(b);
    fromCopy.readInt32(i);
    fromCopy.readUInt32(u);
    fromCopy.readInt16(sh);
    fromCopy.readUInt8(uc);
    fromCopy.readFloat32(f);
    fromCopy.readString(copy);
    fromCopy.readData(bytes, 1);
    fromCopy.setDataPos(fromCopy.size() - fromCopy.dataAvail() + (fromCopy.getRawData() ? 0 : 1));

    // Variant / Map / DataTableBase / Image / TextID / ImageID
    bmw::Map<unsigned, bmw::Variant> map;
    bmw::Variant& v = map[0];
    (void)v;
    {
        bmw::Variant standalone;
        standalone.m_obj = 0;
    }
    bmw::DataTableBase table(&map, 1);
    unsigned char imageMem[sizeof(bmw::Image)];
    bmw::Image* image = new (imageMem) bmw::Image(bytes, sizeof bytes);
    bmw::TextID textId(1);
    bmw::ImageID imageId(1);

    // nbte::PadRow (nbte_pad.hpp): every cell type, then the table update
    nbte::PadRow().text("probe").textId(1).image(1).themeImage(1).flag(true).show(app, 1);

    // PluginApp
    unsigned char appMem[bmw::kPluginAppStorage];
    new (appMem) bmw::PluginApp(dispatcher, bmw::BasicString<char>("probe"), 1, 0, bmw::RHMI_INTERFACE_VERSION_1,
                                bundle, bundle);
    bmw::ActionDelegate d = {app, &stub};
    bmw::MapDelegate md = {app, &mapStub};
    app->addHandler(1, d);
    app->addHandler(1, bmw::kHandlerShown, d);
    app->addHandlerWithMap(1, md);
    app->removeHandler(1);
    app->removeHandler(1, bmw::kHandlerShown);
    app->post(runnable, 1);
    app->triggerEvent(1);
    app->triggerEvent(1, fromInt);
    app->triggerEventWithMap(1, map);
    app->updateModel(1, "text");
    app->updateModel(1, text);
    app->updateModel(1, table);
    app->updateModel(1, *image);
    image->~Image();
    app->updateModel(1, textId);
    app->updateModel(1, imageId);
    app->updateModel(1, 1);
    app->updateModel(1, 1u);
    app->updateModel(1, true);
    app->updateModel(1, 1.0f);
    app->updateModel(1, fromInt, static_cast<unsigned char>(0));
    app->updateModelWithMap(1, map);
    app->setProperty(1, bmw::kPropVisible, fromBool);
    app->setPropertyWithMap(1, bmw::kPropVisible, map);
    app->onInit();
    app->onFinalize();

    void* heap = ::operator new(4);
    ::operator delete(heap);
}
