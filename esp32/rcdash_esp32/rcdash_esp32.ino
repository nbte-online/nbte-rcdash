// rcdash_esp32.ino - RaceChrono -> NBT Evo screen. The ESP32 is a RaceChrono "DIY" BLE device that only uses the
// Monitor API: RaceChrono pushes lap time, delta, best/last lap, sector and speed; the ESP32 turns them into one
// text line (rcd_line.h) ~10 times a second on a UART. An FT232R USB-UART adapter carries it into the car's USB
// port, where the head unit opens it as /dev/serusbN by itself and RCDash shows it.
//
// Board: any ESP32 with BLE (ESP32, ESP32-S3, ESP32-C3). Arduino core 3.x, library NimBLE-Arduino 2.x.
// Wiring (3 wires): ESP32 RCD_TX_PIN -> FT232R RXD, GND -> GND, and power the ESP32 from the same USB if you like
// (FT232R 5V/VCC -> ESP32 5V/VIN). Set the FT232R jumper to 3.3 V logic. 57600 baud 8N1 (the head unit's default).
// The FT232R must be a real FTDI 0403:6001: the head unit starts its serial driver only for that ID.
//
// RaceChrono (Pro, >= 7.4): Settings -> Other devices -> Add -> "RaceChrono DIY" -> Bluetooth LE -> "RC DIY NBT".
// Files: rcd_monitor.h (protocol, tested on a PC by tests/proto_host.cpp), rcd_line.[ch] (copy of ../../src, build.sh
// keeps it in sync).
#include <NimBLEDevice.h>
#include "rcd_line.h"
#include "rcd_monitor.h"

#ifndef RCD_TX_PIN
#if CONFIG_IDF_TARGET_ESP32C3
#define RCD_TX_PIN 21
#else
#define RCD_TX_PIN 17
#endif
#endif
#ifndef RCD_RX_PIN
#define RCD_RX_PIN -1                     // nothing comes back from the head unit
#endif
#define RCD_BAUD 57600
#define RCD_NAME "RC DIY NBT"
#define LIVE_PERIOD_MS 100                // 10 lines/s while RaceChrono is live
#define IDLE_PERIOD_MS 1000               // 1 line/s "alive, waiting" otherwise

static HardwareSerial HuSerial(1);
static RcdMonitor g_mon;
static NimBLECharacteristic* g_cfg;
static SemaphoreHandle_t g_lock;      // BLE callbacks run in the NimBLE host task (not an ISR): a mutex is enough
#define LOCK() xSemaphoreTake(g_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(g_lock)

// ---- BLE callbacks: only record events; loop() does the work under the lock ------------------------------------
class ServerCb : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer*, NimBLEConnInfo& info) override {
        LOCK();
        g_mon.onConnect();
        UNLOCK();
        Serial.printf("connected %s\n", info.getAddress().toString().c_str());
    }
    void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int reason) override {
        LOCK();
        g_mon.onDisconnect();
        UNLOCK();
        Serial.printf("disconnected (%d), advertising again\n", reason);
        NimBLEDevice::startAdvertising();
    }
};

class ConfigCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
        NimBLEAttValue v = c->getValue();
        LOCK();
        g_mon.onConfigWrite(v.data(), v.size(), millis());
        UNLOCK();
        if (v.size() >= 2 && v.data()[0] != 0) Serial.printf("RaceChrono result %u for monitor %u\n", v.data()[0], v.data()[1]);
    }
    void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t subValue) override {
        LOCK();
        g_mon.onSubscribe((subValue & 0x0002) != 0, millis());
        UNLOCK();
        Serial.printf("config subscribe 0x%04x\n", subValue);
    }
    void onStatus(NimBLECharacteristic*, int) override {      // indication confirmed / timed out
        LOCK();
        g_mon.onIndicateDone();
        UNLOCK();
    }
};

class ValuesCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
        NimBLEAttValue v = c->getValue();
        LOCK();
        g_mon.onValuesWrite(v.data(), v.size());
        UNLOCK();
    }
};

static ServerCb g_serverCb;
static ConfigCb g_configCb;
static ValuesCb g_valuesCb;

void setup() {
    g_lock = xSemaphoreCreateMutex();
    Serial.begin(115200);                                     // debug: the same lines also go to the USB console
    HuSerial.begin(RCD_BAUD, SERIAL_8N1, RCD_RX_PIN, RCD_TX_PIN);

    NimBLEDevice::init(RCD_NAME);
    NimBLEServer* server = NimBLEDevice::createServer();
    server->setCallbacks(&g_serverCb);
    NimBLEService* svc = server->createService(NimBLEUUID((uint16_t)0x1ff8));
    g_cfg = svc->createCharacteristic(NimBLEUUID((uint16_t)0x0005), NIMBLE_PROPERTY::INDICATE | NIMBLE_PROPERTY::WRITE);
    g_cfg->setCallbacks(&g_configCb);
    NimBLECharacteristic* values = svc->createCharacteristic(NimBLEUUID((uint16_t)0x0006), NIMBLE_PROPERTY::WRITE_NR);
    values->setCallbacks(&g_valuesCb);
    svc->start();

    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->setName(RCD_NAME);
    adv->addServiceUUID(svc->getUUID());
    adv->enableScanResponse(true);
    adv->start();
    Serial.println("RCDash ESP32 ready, advertising " RCD_NAME);
}

void loop() {
    static uint32_t lastLine;
    uint32_t now = millis();
    uint8_t ind[20];
    char line[160];

    LOCK();
    size_t n = g_mon.nextIndication(ind, now);
    UNLOCK();
    if (n) g_cfg->indicate(ind, n);                           // outside the lock: the stack may block briefly

    LOCK();
    bool live = g_mon.live();
    bool changed = g_mon.takeChanged();
    int len = 0;
    uint32_t period = live ? LIVE_PERIOD_MS : IDLE_PERIOD_MS;
    bool due = now - lastLine >= period && (changed || !live || now - lastLine >= 5 * LIVE_PERIOD_MS);
    if (due) len = g_mon.line(line, sizeof line);
    UNLOCK();

    if (len > 0) {
        lastLine = now;
        HuSerial.write(reinterpret_cast<const uint8_t*>(line), (size_t)len);
        Serial.write(reinterpret_cast<const uint8_t*>(line), (size_t)len);
    }
    delay(5);
}
