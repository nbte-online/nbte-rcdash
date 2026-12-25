/* nbte_text.hpp - text models (raDataModel) in any script: UTF-8 in, UTF-16 string to the HMI.
 *
 * PluginApp::updateModel(id, const char*) is shown as Latin-1, so Cyrillic turns into garbage. libAppFramework also
 * exports updateModel(id, const BasicString<unsigned short>&): the HMI shows that string whole (titles, status
 * lines; checked with the Apps title in the Russian HMI).
 *
 *   nbte::updateText(app, kTitleModel, "Приложения");
 *
 * BasicString<unsigned short> is built from the characters (its constructor from const unsigned short* is
 * exported, the copy constructor is not), so the string lives on the stack only for the call. */
#ifndef NBTE_TEXT_HPP
#define NBTE_TEXT_HPP

#include "bmw_pluginapp.hpp"
#include "nbte_utf16.h"

namespace nbte {

inline void updateText(bmw::PluginApp* app, unsigned model, const char* utf8) {
    if (!app) return;
    unsigned short units[256];
    nbte_utf16(utf8 ? utf8 : "", units, 256);
    bmw::BasicString<unsigned short> text(units);
    app->updateModel(model, text);
}

}   // namespace nbte

#endif
