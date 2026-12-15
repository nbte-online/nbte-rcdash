// nbt_esp32.ino - one ESP32 firmware for our NBT Evo apps.
//
//  1. RaceChrono Display (apps/rcdash): the ESP32 is a RaceChrono "DIY" BLE device (Monitor API only). RaceChrono
//     pushes lap time, delta, best/last lap, sector and speed; the ESP32 turns them into one text line (rcd_line.h)
//     ~10x a second and sends it over the car Wi-Fi to the head unit: UDP 172.16.224.1:50010 (rcdash-qnx).
//  3. Internet for the head unit (apps/netlink, path "ESP32 by USB"): the ESP32 joins the phone hotspot and routes
//     the head unit's IPv4 packets ('P' frames) with NAPT. The head unit is 192.168.7.2 on its tun0, the ESP32 is
//     192.168.7.1 on a lwIP interface of its own (sl); the Wi-Fi station stays the default route. NetLink (netlink-qnx
//     slip) sends the hotspot with `wifi`, polls `status` and `scan`.
//  2. App Installer relay (apps/deck): plugged into a PC by USB, the ESP32 carries NDK1 packets between
//     deck_client.py (--serial PORT) and the head unit's deck-qnx (UDP 50020) over the car Wi-Fi. NDK1 is
//     authenticated end to end (pairing approved on the iDrive screen), so the ESP32 holds no keys and can install
//     nothing by itself.
// The only secret stored here is the car Wi-Fi password (NVS), set over USB: deck_client.py --serial PORT relay-wifi.
// Nothing is ever sent to the car's buses; the head unit apps only read what arrives.
//
// USB serial: 921600 8N1, SLIP frames (RFC 1055: END 0xC0, ESC 0xDB, 0xDC/0xDD). Payload, first byte = kind:
//   'D' + NDK1 datagram     PC -> ESP: to the head unit (port deckport);  ESP -> PC: datagram from the head unit
//   'C' + text command      PC -> ESP: status | wifi SSID PASS | scan | host IP | deckport N | rcport N | rc on|off | reset
//   'P' + IPv4 packet       both ways: the head unit's traffic (netlink-qnx slip <-> tun0)
//   'R' + text reply        ESP -> PC: "ok ..." / "err ..."
//   'L' + RaceChrono line   ESP -> PC: copy of every line sent to the head unit (debug; clients ignore it)
// Bytes outside frames are ignored on both sides (ROM boot messages).
//
// Board: ESP32 / ESP32-S3 / ESP32-C3 (Wi-Fi + BLE). Arduino core 3.x, NimBLE-Arduino 2.x.
// Files: rcd_monitor.h (RaceChrono protocol, tested on a PC by RCDash/tests/proto_host.cpp), rcd_line.[ch]
// (copies of RCDash sources; ../build.sh keeps them in sync).
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <Preferences.h>
#include "rcd_line.h"
#include "rcd_monitor.h"
#include <Network.h>
extern "C" {
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
#include "lwip/ip4_addr.h"
#include "lwip/lwip_napt.h"
}

#define NBT_ESP_VERSION "1.1.0"
#define SERIAL_BAUD 921600
#define DEFAULT_HOST "172.16.224.1"      // head unit on its own Wi-Fi AP (uap0)
#define DEFAULT_DECK_PORT 50020
#define DEFAULT_RC_PORT 50010
#define BLE_NAME "RC DIY NBT"
#define LIVE_PERIOD_MS 100               // 10 lines/s while RaceChrono is live
#define IDLE_PERIOD_MS 1000              // 1 line/s "alive, waiting" otherwise
#define MAX_FRAME 1600                   // NDK1 max 1136 bytes, an IPv4 packet 1500, plus room
#define LINK_MTU 1500
#define LINK_QUEUE 24                    // packets from lwIP waiting for the serial port

static const uint8_t SLIP_END = 0xC0, SLIP_ESC = 0xDB, SLIP_ESC_END = 0xDC, SLIP_ESC_ESC = 0xDD;

static Preferences g_prefs;
static WiFiUDP g_deckUdp;                // relay socket (HU answers to its source port)
static WiFiUDP g_rcUdp;                  // RaceChrono lines, send only
static bool g_udpOpen;
static String g_ssid, g_pass, g_host;
static IPAddress g_hostIp;
static uint16_t g_deckPort, g_rcPort;
static bool g_rcOn;
static uint32_t g_toHu, g_fromHu, g_dropped, g_rcLines;

static uint8_t g_rx[MAX_FRAME];
static size_t g_rxLen;
static bool g_rxEsc, g_rxOverflow;

static RcdMonitor g_mon;
static NimBLECharacteristic* g_cfg;
static SemaphoreHandle_t g_lock;         // BLE callbacks run in the NimBLE host task: a mutex is enough
#define LOCK() xSemaphoreTake(g_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(g_lock)
static volatile bool g_bleConnected;
static bool g_scanPending;

// ---- the head unit link: a lwIP interface whose wire is the USB serial port --------------------------------------
struct LinkPkt { uint8_t* data; uint16_t len; };
static struct netif g_link;
static QueueHandle_t g_linkQ;
static bool g_linkUp;
static int g_napt;
static volatile uint32_t g_linkTx, g_linkRx, g_linkDrop;

// ---- SLIP out (loop task only) -----------------------------------------------------------------------------------
static void slipPut(uint8_t b) {
    if (b == SLIP_END) { Serial.write(SLIP_ESC); Serial.write(SLIP_ESC_END); }
    else if (b == SLIP_ESC) { Serial.write(SLIP_ESC); Serial.write(SLIP_ESC_ESC); }
    else Serial.write(b);
}

static void sendFrame(char kind, const uint8_t* data, size_t n) {
    Serial.write(SLIP_END);
    slipPut((uint8_t)kind);
    for (size_t i = 0; i < n; i++) slipPut(data[i]);
    Serial.write(SLIP_END);
}

// replies end with " *XX" (XOR of the text before it, hex) so the PC can tell a damaged reply and ask again.
// Fixed buffers, no String: with BLE connected the heap is tight and String appends failed silently (cut replies).
static void replyRaw(const char* text, size_t n) {
    static char out[400];
    if (n > sizeof out - 5) n = sizeof out - 5;
    uint8_t x = 0;
    for (size_t i = 0; i < n; i++) x ^= (uint8_t)text[i];
    memcpy(out, text, n);
    int t = snprintf(out + n, sizeof out - n, " *%02X", x);
    sendFrame('R', (const uint8_t*)out, n + (size_t)t);
}
static void reply(const char* text) { replyRaw(text, strlen(text)); }
static void reply(const String& text) { replyRaw(text.c_str(), text.length()); }

// lwIP output (tcpip thread): copy the packet and leave it to loop(), which owns the serial port
static err_t linkOutput(struct netif*, struct pbuf* p, const ip4_addr_t*) {
    if (p->tot_len > LINK_MTU) { g_linkDrop++; return ERR_OK; }
    LinkPkt pk;
    pk.len = p->tot_len;
    pk.data = (uint8_t*)malloc(pk.len);
    if (!pk.data) { g_linkDrop++; return ERR_MEM; }
    pbuf_copy_partial(p, pk.data, pk.len, 0);
    if (xQueueSend(g_linkQ, &pk, 0) != pdTRUE) { free(pk.data); g_linkDrop++; }
    return ERR_OK;
}

static err_t linkInit(struct netif* nif) {
    nif->name[0] = 's';
    nif->name[1] = 'l';
    nif->output = linkOutput;
    nif->mtu = LINK_MTU;
    nif->flags = NETIF_FLAG_LINK_UP;
    return ERR_OK;
}

static void startLink() {
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&ip, 192, 168, 7, 1);
    IP4_ADDR(&mask, 255, 255, 255, 252);
    IP4_ADDR(&gw, 0, 0, 0, 0);
    g_linkQ = xQueueCreate(LINK_QUEUE, sizeof(LinkPkt));
    LOCK_TCPIP_CORE();
    g_linkUp = netif_add(&g_link, &ip, &mask, &gw, NULL, linkInit, tcpip_input) != NULL;
    if (g_linkUp) {
        netif_set_up(&g_link);
        g_napt = ip_napt_enable_netif(&g_link, 1);   // the head unit's packets leave through the station, NATed
    }
    UNLOCK_TCPIP_CORE();
}

static void packetFromHu(const uint8_t* data, size_t n) {
    if (!g_linkUp || n < 20 || n > LINK_MTU || (data[0] >> 4) != 4) { g_linkDrop++; return; }
    struct pbuf* p = pbuf_alloc(PBUF_LINK, (u16_t)n, PBUF_RAM);   // headroom: forwarded to Wi-Fi it gets an Ethernet header
    if (!p) { g_linkDrop++; return; }
    pbuf_take(p, data, (u16_t)n);
    if (g_link.input(p, &g_link) != ERR_OK) { pbuf_free(p); g_linkDrop++; return; }
    g_linkRx++;
}

static void packetsToHu() {
    LinkPkt pk;
    for (int i = 0; i < 8 && g_linkQ && xQueueReceive(g_linkQ, &pk, 0) == pdTRUE; i++) {
        sendFrame('P', pk.data, pk.len);
        free(pk.data);
        g_linkTx++;
    }
}

// `scan` answers when the scan is done: "ok scan N: name (rssi) | name (rssi) ..." strongest first
static void scanTick() {
    if (!g_scanPending) return;
    int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    g_scanPending = false;
    if (n < 0) { reply("err scan failed"); return; }
    static char s[380];
    int len = snprintf(s, sizeof s, "ok scan %d:", (int)n);
    bool used[64] = {false};
    int count = n < 64 ? n : 64;
    for (int k = 0; k < count; k++) {
        int best = -1;
        for (int i = 0; i < count; i++)
            if (!used[i] && (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best))) best = i;
        used[best] = true;
        String name = WiFi.SSID(best);
        if (!name.length()) continue;
        int add = snprintf(s + len, sizeof s - len, "%s %s (%d)", k ? " |" : "", name.c_str(), (int)WiFi.RSSI(best));
        if (add < 0 || len + add >= (int)sizeof s) break;
        len += add;
    }
    WiFi.scanDelete();
    reply(s);
}

// ---- settings ----------------------------------------------------------------------------------------------------
static void loadConfig() {
    g_prefs.begin("nbtesp", true);
    g_ssid = g_prefs.getString("ssid", "");
    g_pass = g_prefs.getString("pass", "");
    g_host = g_prefs.getString("host", DEFAULT_HOST);
    g_deckPort = g_prefs.getUShort("deckport", DEFAULT_DECK_PORT);
    g_rcPort = g_prefs.getUShort("rcport", DEFAULT_RC_PORT);
    g_rcOn = g_prefs.getBool("rc", true);
    g_prefs.end();
    if (!g_hostIp.fromString(g_host)) { g_host = DEFAULT_HOST; g_hostIp.fromString(g_host); }
}

static void putString(const char* k, const String& v) { g_prefs.begin("nbtesp", false); g_prefs.putString(k, v); g_prefs.end(); }
static void putPort(const char* k, uint16_t v) { g_prefs.begin("nbtesp", false); g_prefs.putUShort(k, v); g_prefs.end(); }

static void startWifi() {
    if (g_udpOpen) { g_deckUdp.stop(); g_rcUdp.stop(); g_udpOpen = false; }
    WiFi.disconnect(true);
    if (!g_ssid.length()) return;
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(g_ssid.c_str(), g_pass.c_str());
}

static void replyStatus() {
    static char s[360];
    char mon[96];
    bool up = WiFi.status() == WL_CONNECTED;
    LOCK();
    g_mon.state(mon, sizeof mon);
    bool live = g_mon.live();
    UNLOCK();
    int n = snprintf(s, sizeof s, "ok nbt_esp32 " NBT_ESP_VERSION " wifi=%s",
                     up ? "up" : (g_ssid.length() ? "connecting" : "not-set"));
    if (g_ssid.length()) n += snprintf(s + n, sizeof s - n, " ssid=%s", g_ssid.c_str());
    if (up) n += snprintf(s + n, sizeof s - n, " ip=%s rssi=%d", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    if (n < (int)sizeof s)
        n += snprintf(s + n, sizeof s - n, " hu=%s deck=%u tx=%lu rx=%lu drop=%lu rc=%s:%u ble=%s%s lines=%lu %s heap=%lu",
                      g_host.c_str(), (unsigned)g_deckPort, (unsigned long)g_toHu, (unsigned long)g_fromHu,
                      (unsigned long)g_dropped, g_rcOn ? "on" : "off", (unsigned)g_rcPort,
                      g_bleConnected ? "racechrono" : "advertising", live ? "/live" : "", (unsigned long)g_rcLines, mon,
                      (unsigned long)ESP.getFreeHeap());
    if (n < (int)sizeof s)
        n += snprintf(s + n, sizeof s - n, " link=%s napt=%d route=%c%c to_hu=%lu from_hu=%lu link_drop=%lu",
                      g_linkUp ? "up" : "off", g_napt, netif_default ? netif_default->name[0] : '-',
                      netif_default ? netif_default->name[1] : '-', (unsigned long)g_linkTx, (unsigned long)g_linkRx,
                      (unsigned long)g_linkDrop);
    reply(s);
}

// words may be quoted ("My Car" "p w") so spaces survive
static bool nextWord(const String& line, int& pos, String& out) {
    while (pos < (int)line.length() && line[pos] == ' ') pos++;
    if (pos >= (int)line.length()) return false;
    out = "";
    if (line[pos] == '"') {
        pos++;
        while (pos < (int)line.length() && line[pos] != '"') out += line[pos++];
        if (pos < (int)line.length()) pos++;
    } else {
        while (pos < (int)line.length() && line[pos] != ' ') out += line[pos++];
    }
    return true;
}

static bool parsePort(const String& line, int& pos, uint16_t& out) {
    String a;
    long p = nextWord(line, pos, a) ? a.toInt() : 0;
    if (p < 1 || p > 65535) return false;
    out = (uint16_t)p;
    return true;
}

static void command(const uint8_t* data, size_t n) {
    String line;
    for (size_t i = 0; i < n; i++) line += (char)data[i];
    int pos = 0;
    String cmd, a, b;
    if (!nextWord(line, pos, cmd)) { reply("err empty"); return; }
    if (cmd == "status") { replyStatus(); return; }
    if (cmd == "wifi") {
        if (!nextWord(line, pos, a)) { reply("err usage: wifi SSID PASS"); return; }
        if (!nextWord(line, pos, b)) b = "";
        g_ssid = a; g_pass = b;
        putString("ssid", g_ssid); putString("pass", g_pass);
        startWifi();
        reply("ok wifi set, connecting to " + g_ssid);
        return;
    }
    if (cmd == "host") {
        IPAddress ip;
        if (!nextWord(line, pos, a) || !ip.fromString(a)) { reply("err usage: host IP"); return; }
        g_host = a; g_hostIp = ip; putString("host", g_host);
        reply("ok host " + g_host);
        return;
    }
    if (cmd == "deckport" || cmd == "port") {
        if (!parsePort(line, pos, g_deckPort)) { reply("err usage: deckport N"); return; }
        putPort("deckport", g_deckPort);
        reply("ok deckport " + String(g_deckPort));
        return;
    }
    if (cmd == "rcport") {
        if (!parsePort(line, pos, g_rcPort)) { reply("err usage: rcport N"); return; }
        putPort("rcport", g_rcPort);
        reply("ok rcport " + String(g_rcPort));
        return;
    }
    if (cmd == "rc") {
        if (!nextWord(line, pos, a) || (a != "on" && a != "off")) { reply("err usage: rc on|off"); return; }
        g_rcOn = a == "on";
        g_prefs.begin("nbtesp", false); g_prefs.putBool("rc", g_rcOn); g_prefs.end();
        reply(String("ok rc ") + a);
        return;
    }
    if (cmd == "scan") {
        if (g_scanPending) { reply("err scan busy"); return; }
        if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
        g_scanPending = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
        if (!g_scanPending) reply("err scan failed");
        return;
    }
    if (cmd == "reset") {
        g_prefs.begin("nbtesp", false); g_prefs.clear(); g_prefs.end();
        loadConfig();
        startWifi();
        reply("ok settings cleared");
        return;
    }
    reply("err unknown command " + cmd);
}

// ---- relay -------------------------------------------------------------------------------------------------------
static void datagramToHu(const uint8_t* data, size_t n) {
    if (!g_udpOpen) { g_dropped++; return; }                          // the client retries by itself
    if (n < 4 || memcmp(data, "NDK1", 4) != 0) { g_dropped++; return; }  // only our protocol goes out
    g_deckUdp.beginPacket(g_hostIp, g_deckPort);
    g_deckUdp.write(data, n);
    if (g_deckUdp.endPacket()) g_toHu++; else g_dropped++;
}

static void frameDone() {
    if (g_rxOverflow) g_dropped++;
    else if (g_rxLen > 0 && g_rx[0] == 'D') datagramToHu(g_rx + 1, g_rxLen - 1);
    else if (g_rxLen > 0 && g_rx[0] == 'C') command(g_rx + 1, g_rxLen - 1);
    else if (g_rxLen > 0 && g_rx[0] == 'P') packetFromHu(g_rx + 1, g_rxLen - 1);
    g_rxLen = 0; g_rxEsc = false; g_rxOverflow = false;
}

static void serialIn() {
    while (Serial.available() > 0) {
        uint8_t b = (uint8_t)Serial.read();
        if (b == SLIP_END) { frameDone(); continue; }
        if (g_rxEsc) {
            g_rxEsc = false;
            b = b == SLIP_ESC_END ? SLIP_END : b == SLIP_ESC_ESC ? SLIP_ESC : b;
        } else if (b == SLIP_ESC) { g_rxEsc = true; continue; }
        if (g_rxLen < sizeof g_rx) g_rx[g_rxLen++] = b; else g_rxOverflow = true;
    }
}

static void udpIn() {
    if (!g_udpOpen) return;
    static uint8_t buf[MAX_FRAME];
    while (g_deckUdp.parsePacket() > 0) {
        bool fromHu = g_deckUdp.remoteIP() == g_hostIp && g_deckUdp.remotePort() == g_deckPort;
        int got = g_deckUdp.read(buf, sizeof buf);
        if (!fromHu || got < 4 || memcmp(buf, "NDK1", 4) != 0) { g_dropped++; continue; }
        g_fromHu++;
        sendFrame('D', buf, (size_t)got);
    }
}

// ---- RaceChrono BLE: callbacks only record events; loop() does the work under the lock -------------------------
class ServerCb : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer*, NimBLEConnInfo&) override {
        LOCK(); g_mon.onConnect(); UNLOCK();
        g_bleConnected = true;
    }
    void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
        LOCK(); g_mon.onDisconnect(); UNLOCK();
        g_bleConnected = false;
        NimBLEDevice::startAdvertising();
    }
};

class ConfigCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
        NimBLEAttValue v = c->getValue();
        LOCK(); g_mon.onConfigWrite(v.data(), v.size(), millis()); UNLOCK();
    }
    void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t subValue) override {
        LOCK(); g_mon.onSubscribe((subValue & 0x0002) != 0, millis()); UNLOCK();
    }
    void onStatus(NimBLECharacteristic*, int) override {      // indication confirmed / timed out
        LOCK(); g_mon.onIndicateDone(); UNLOCK();
    }
};

class ValuesCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
        NimBLEAttValue v = c->getValue();
        LOCK(); g_mon.onValuesWrite(v.data(), v.size()); UNLOCK();
    }
};

static ServerCb g_serverCb;
static ConfigCb g_configCb;
static ValuesCb g_valuesCb;

static void startBle() {
    NimBLEDevice::init(BLE_NAME);
    NimBLEServer* server = NimBLEDevice::createServer();
    server->setCallbacks(&g_serverCb);
    NimBLEService* svc = server->createService(NimBLEUUID((uint16_t)0x1ff8));
    g_cfg = svc->createCharacteristic(NimBLEUUID((uint16_t)0x0005), NIMBLE_PROPERTY::INDICATE | NIMBLE_PROPERTY::WRITE);
    g_cfg->setCallbacks(&g_configCb);
    NimBLECharacteristic* values = svc->createCharacteristic(NimBLEUUID((uint16_t)0x0006), NIMBLE_PROPERTY::WRITE_NR);
    values->setCallbacks(&g_valuesCb);
    svc->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->setName(BLE_NAME);
    adv->addServiceUUID(svc->getUUID());
    adv->enableScanResponse(true);
    adv->start();
}

static void raceChronoTick(uint32_t now) {
    static uint32_t lastLine;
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
    if (len <= 0) return;
    lastLine = now;
    if (g_rcOn && g_udpOpen) {
        g_rcUdp.beginPacket(g_hostIp, g_rcPort);
        g_rcUdp.write(reinterpret_cast<const uint8_t*>(line), (size_t)len);
        if (g_rcUdp.endPacket()) g_rcLines++;
    }
    sendFrame('L', reinterpret_cast<const uint8_t*>(line), (size_t)len);
}

void setup() {
    g_lock = xSemaphoreCreateMutex();
    Serial.setRxBufferSize(4096);
    Serial.begin(SERIAL_BAUD);
    loadConfig();
    Network.begin();                      // the lwIP core, also when no Wi-Fi is set yet
    startLink();
    startWifi();
    startBle();
}

void loop() {
    serialIn();
    bool up = WiFi.status() == WL_CONNECTED;
    if (up && !g_udpOpen) g_udpOpen = g_deckUdp.begin(0) && g_rcUdp.begin(0);
    if (!up && g_udpOpen) { g_deckUdp.stop(); g_rcUdp.stop(); g_udpOpen = false; }
    udpIn();
    packetsToHu();
    scanTick();
    raceChronoTick(millis());
    delay(2);
}
