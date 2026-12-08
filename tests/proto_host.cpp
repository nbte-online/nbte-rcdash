// proto_host.cpp - drives RcdMonitor (the ESP32's RaceChrono Monitor logic) with a fake RaceChrono app on the host.
// Checks the INDICATE stream against the spec, the retry on "out of sequence", equation errors, value decoding and
// the line the head unit gets (parsed back with rcd_parse). Exit code 0 = all good. Run by tests/test_rcdash.py.
#include <stdio.h>
#include <string>
#include <vector>
#include "rcd_monitor.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

struct FakeApp {
    std::vector<std::string> equations;           // by monitor id, as the app assembled them
    std::string pending;
    int expectSeq = 0, pendingId = -1;
    int removeAll = 0, updateAll = 0;
    int forceOutOfSeqFor = -1;                    // answer "out of sequence" once for this id
    int rejectId = -1;                            // answer "equation error, no such variable" for this id
    std::vector<std::vector<uint8_t>> results;    // writes to 0x0005, oldest first

    void indicate(const uint8_t* b, size_t n) {
        CHECK(n >= 1 && n <= 20);
        switch (b[0]) {
            case 0: removeAll++; break;
            case 4: updateAll++; break;
            case 2: case 3: {
                CHECK(n >= 4);
                int id = b[1], seq = b[2];
                if (seq == 0) { pending.clear(); expectSeq = 0; pendingId = id; }
                CHECK(id == pendingId);
                CHECK(seq == expectSeq);
                expectSeq++;
                pending.append(reinterpret_cast<const char*>(b + 3), n - 3);
                if (b[0] == 3) {
                    if (id == forceOutOfSeqFor) { forceOutOfSeqFor = -1; results.push_back({1, (uint8_t)id}); break; }
                    if (id == rejectId) { results.push_back({2, (uint8_t)id, 0, 1, 0, 0, 0, 5}); break; }
                    if ((int)equations.size() <= id) equations.resize(id + 1);
                    equations[id] = pending;
                    results.push_back({0, (uint8_t)id});
                } else CHECK(n == 20);            // only the last chunk may be short
                break;
            }
            default: CHECK(!"unknown command");
        }
    }
};

static void put(std::vector<uint8_t>& w, uint8_t id, int32_t v) {
    uint32_t u = (uint32_t)v;
    w.insert(w.end(), {id, (uint8_t)(u >> 24), (uint8_t)(u >> 16), (uint8_t)(u >> 8), (uint8_t)u});
}

// pump the device <-> app exchange until the device is quiet; the stack acknowledges every INDICATE at once
static void pump(RcdMonitor& m, FakeApp& app, uint32_t& now, int steps = 400) {
    for (int i = 0; i < steps; i++) {
        uint8_t buf[20];
        size_t n = m.nextIndication(buf, now);
        if (n) { app.indicate(buf, n); m.onIndicateDone(); }
        while (!app.results.empty()) {
            std::vector<uint8_t> r = app.results.front();
            app.results.erase(app.results.begin());
            m.onConfigWrite(r.data(), r.size(), now);
        }
        now += 10;
    }
}

static void test_full_config_and_values() {
    RcdMonitor m;
    FakeApp app;
    app.forceOutOfSeqFor = 4;
    uint32_t now = 1000;
    m.onConnect();
    uint8_t buf[20];
    CHECK(m.nextIndication(buf, now) == 0);       // nothing before the app subscribes
    m.onSubscribe(true, now);
    pump(m, app, now);
    CHECK(app.removeAll == 1);
    CHECK(app.updateAll == 1);
    CHECK((int)app.equations.size() == kRcdMonitorCount);
    for (int i = 0; i < kRcdMonitorCount && i < (int)app.equations.size(); i++)
        CHECK(app.equations[i] == kRcdMonitors[i].equation);
    CHECK(m.live());

    char line[200];
    m.line(line, sizeof line);
    RcdFrame f;
    CHECK(rcd_parse(line, &f));
    CHECK(f.ble == 1 && f.have == 0 && !f.err[0]);

    std::vector<uint8_t> w;                       // ids follow kRcdMonitors order: lt dlt lap best | prev sec spd bl
    put(w, 0, 83456); put(w, 1, -420); put(w, 2, 5); put(w, 3, 81900);
    m.onValuesWrite(w.data(), w.size());
    w.clear();
    put(w, 4, 82300); put(w, 5, 0x7fffffff); put(w, 6, 1423); put(w, 7, 3);
    m.onValuesWrite(w.data(), w.size());
    CHECK(m.takeChanged());
    CHECK(!m.takeChanged());
    m.line(line, sizeof line);
    CHECK(rcd_parse(line, &f));
    CHECK(f.v[RCD_LT] == 83456 && f.v[RCD_DLT] == -420 && f.v[RCD_LAP] == 5 && f.v[RCD_BEST] == 81900);
    CHECK(f.v[RCD_PREV] == 82300 && f.v[RCD_SPD] == 1423 && f.v[RCD_BL] == 3);
    CHECK(!(f.have & (1u << RCD_SEC)));           // 0x7fffffff = no value
    printf("line: %s", line);

    m.onDisconnect();
    m.line(line, sizeof line);
    CHECK(rcd_parse(line, &f) && f.ble == 0 && f.have == 0);
}

static void test_rejected_equation_reported() {
    RcdMonitor m;
    FakeApp app;
    app.rejectId = 1;                             // delta_lap_time unknown to this RaceChrono version
    uint32_t now = 0;
    m.onConnect();
    m.onSubscribe(true, now);
    pump(m, app, now);
    CHECK(m.live());
    char line[200];
    m.line(line, sizeof line);
    RcdFrame f;
    CHECK(rcd_parse(line, &f));
    CHECK(!strcmp(f.err, "dlt:1"));
}

static void test_silent_app_times_out() {
    RcdMonitor m;
    uint32_t now = 0;
    m.onConnect();
    m.onSubscribe(true, now);
    int sent = 0;
    for (int i = 0; i < 4000; i++) {              // 40 s, nobody answers, no INDICATE confirmations
        uint8_t buf[20];
        if (m.nextIndication(buf, now)) sent++;
        now += 10;
    }
    CHECK(m.live());                              // gave up waiting, still runs
    CHECK(sent > kRcdMonitorCount);
}

int main() {
    test_full_config_and_values();
    test_rejected_equation_reported();
    test_silent_app_times_out();
    if (g_fail) { printf("%d check(s) failed\n", g_fail); return 1; }
    printf("proto_host: all checks passed\n");
    return 0;
}
