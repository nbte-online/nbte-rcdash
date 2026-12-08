/* nbte_dev.hpp - hooks that let host tools review an app in the emulator without walking the HMI menus.
 *
 * Opening the app's screen on request (sdk/nbte/emu/screens.py takes the pictures):
 *   1. the app XML gets an event whose target is the screen's hmiState:
 *        <events><focusEvent id="965" target="900" /></events>
 *   2. the app calls, from the timer it already has:
 *        if (nbte::requested("/dev/shmem/<app>/open")) app->triggerEvent(965);
 *   3. the host tool creates the file in the guest (": > /dev/shmem/<app>/open") and the HMI shows the screen, the
 *      same as choosing the app's menu entry.
 * The file lives in the app's own state folder, and nothing creates it on a car. apps/weather is the model user
 * (weather_app.cpp openOnRequest, tools/tile_review.py screen). */
#ifndef NBTE_DEV_HPP
#define NBTE_DEV_HPP

#include "qnxmini.h"

namespace nbte {

/* True once for every time the file was created: the request is consumed by removing the file. */
inline bool requested(const char* path) { return unlink(path) == 0; }

}   // namespace nbte

#endif
