// rcd_monitor.h - RaceChrono DIY BLE "Monitor" API, device side, without any BLE or Arduino code.
//
// Written from the public spec (github.com/aollin/racechrono-ble-diy-device, README "Monitor"):
//   service 0x1ff8, all values big-endian
//   0x0005 config (INDICATE + WRITE): we INDICATE commands, the app WRITEs results
//       0 remove all | 1 remove id | 2 add incomplete / 3 add complete [cmd, id, seq, up to 17 bytes of equation]
//       4 update all | 5 update id
//       app result: 0 success [0, id] | 1 out of sequence [1, id] | 2 equation error [2, id, type16, pos16, len16]
//   0x0006 values (WRITE_WITHOUT_RESPONSE): repeated [id u8, int32 BE], 0x7fffffff = no value
//
// The sketch (rcdash_esp32.ino) feeds BLE events in and sends what nextIndication() hands out; tests/proto_host.cpp
// drives the same class with a fake app on the host.
#ifndef RCD_MONITOR_H
#define RCD_MONITOR_H

#include <stdint.h>
#include <string.h>
#include "rcd_line.h"

struct RcdMonitorDef {
    int key;                  // RCD_* index in the line
    const char* equation;     // scaled so the app's int32 is already in the line's unit
};

// Times in seconds (x1000 -> ms), speed in m/s (x36 -> 0.1 km/h).
static const RcdMonitorDef kRcdMonitors[] = {
    {RCD_LT, "channel(device(lap), lap_time)*1000"},
    {RCD_DLT, "channel(device(lap), delta_lap_time)*1000"},
    {RCD_LAP, "channel(device(lap), lap_number)"},
    {RCD_BEST, "channel(device(lap), best_lap_time)*1000"},
    {RCD_PREV, "channel(device(lap), previous_lap_time)*1000"},
    {RCD_SEC, "channel(device(lap), sector_time)*1000"},
    {RCD_SPD, "channel(device(gps), speed)*36"},
    {RCD_BL, "channel(device(lap), best_lap_number)"},
};
static const int kRcdMonitorCount = sizeof kRcdMonitors / sizeof kRcdMonitors[0];

class RcdMonitor {
public:
    enum { CMD_REMOVE_ALL = 0, CMD_ADD_INCOMPLETE = 2, CMD_ADD_COMPLETE = 3, CMD_UPDATE_ALL = 4 };
    enum { RES_SUCCESS = 0, RES_OUT_OF_SEQUENCE = 1, RES_EQUATION_ERROR = 2 };
    static const int kChunk = 17;                 // equation bytes per INDICATE (20-byte ATT window minus 3)
    static const uint32_t kIndicateTimeoutMs = 500, kResultTimeoutMs = 2000;
    static const int kMaxRetries = 3;

    RcdMonitor() { reset(); }

    // ---- BLE events ---------------------------------------------------------------------------------------------
    void onConnect() { reset(); connected_ = true; }
    void onDisconnect() { reset(); }
    void onSubscribe(bool indications, uint32_t nowMs) {
        if (!indications) { phase_ = IDLE; subscribed_ = false; return; }
        subscribed_ = true;
        memset(&frame_, 0, sizeof frame_);
        err_[0] = 0;
        phase_ = REMOVE_ALL;                      // start configuring from a clean slate
        mon_ = 0; seq_ = 0; retries_ = 0;
        inFlight_ = false;
        lastMs_ = nowMs;
    }
    // the stack confirmed (or gave up on) the last INDICATE
    void onIndicateDone() { inFlight_ = false; }

    // app WRITE to 0x0005
    void onConfigWrite(const uint8_t* d, size_t n, uint32_t nowMs) {
        if (n < 2 || phase_ != WAIT_RESULT || d[1] != mon_) return;
        if (d[0] == RES_SUCCESS) {
            nextMonitor(nowMs);
        } else if (d[0] == RES_OUT_OF_SEQUENCE && ++retries_ <= kMaxRetries) {
            seq_ = 0;                             // send the same equation again
            phase_ = ADDING;
        } else {
            int type = n >= 4 ? (d[2] << 8 | d[3]) : 0;
            if (!err_[0]) snprintf(err_, sizeof err_, "%s:%d", rcd_key_name(kRcdMonitors[mon_].key), d[0] == RES_EQUATION_ERROR ? type : 0);
            nextMonitor(nowMs);
        }
    }

    // app WRITE to 0x0006
    void onValuesWrite(const uint8_t* d, size_t n) {
        for (size_t i = 0; i + 5 <= n; i += 5) {
            uint8_t id = d[i];
            int32_t v = (int32_t)((uint32_t)d[i + 1] << 24 | (uint32_t)d[i + 2] << 16 | (uint32_t)d[i + 3] << 8 | d[i + 4]);
            if (id >= kRcdMonitorCount) continue;
            int key = kRcdMonitors[id].key;
            if (v == 0x7fffffff) frame_.have &= ~(1u << key);
            else { frame_.v[key] = v; frame_.have |= 1u << key; }
            changed_ = true;
        }
    }

    // ---- what to send ---------------------------------------------------------------------------------------------
    // Fills buf (up to 20 bytes) with the next INDICATE for 0x0005, or returns 0. Call it often (loop()).
    size_t nextIndication(uint8_t* buf, uint32_t nowMs) {
        if (!connected_ || !subscribed_) return 0;
        if (inFlight_) {
            if (nowMs - lastMs_ < kIndicateTimeoutMs) return 0;
            inFlight_ = false;                    // no confirmation: carry on, the app answers results anyway
        }
        switch (phase_) {
            case REMOVE_ALL:
                buf[0] = CMD_REMOVE_ALL;
                phase_ = ADDING;
                return sent(1, nowMs);
            case ADDING: {
                const char* eq = kRcdMonitors[mon_].equation;
                size_t len = strlen(eq), off = (size_t)seq_ * kChunk;
                size_t part = len - off > (size_t)kChunk ? (size_t)kChunk : len - off;
                bool last = off + part >= len;
                buf[0] = last ? CMD_ADD_COMPLETE : CMD_ADD_INCOMPLETE;
                buf[1] = (uint8_t)mon_;
                buf[2] = (uint8_t)seq_;
                memcpy(buf + 3, eq + off, part);
                if (last) phase_ = WAIT_RESULT; else seq_++;
                return sent(3 + part, nowMs);
            }
            case WAIT_RESULT:
                if (nowMs - lastMs_ >= kResultTimeoutMs) {   // app never answered: count it and go on
                    if (!err_[0]) snprintf(err_, sizeof err_, "%s:0", rcd_key_name(kRcdMonitors[mon_].key));
                    nextMonitor(nowMs);
                }
                return 0;
            case UPDATE_ALL:
                buf[0] = CMD_UPDATE_ALL;          // values come only on change: ask for all once
                phase_ = RUNNING;
                return sent(1, nowMs);
            default:
                return 0;
        }
    }

    bool live() const { return connected_ && subscribed_ && phase_ == RUNNING; }
    bool takeChanged() { bool c = changed_; changed_ = false; return c; }

    // for "status": where the RaceChrono handshake stands (connected? subscribed? which monitor is being set up?)
    int state(char* buf, int cap) const {
        static const char* const names[] = {"idle", "remove-all", "adding", "wait-result", "update-all", "running"};
        return snprintf(buf, (size_t)cap, "conn=%d sub=%d phase=%s mon=%d/%d%s%s", connected_ ? 1 : 0,
                        subscribed_ ? 1 : 0, names[phase_], mon_, kRcdMonitorCount, err_[0] ? " err=" : "", err_);
    }

    // the line for the head unit (rcd_line.h); returns its length
    int line(char* buf, int cap) const {
        RcdFrame f = frame_;
        f.ble = live() ? 1 : 0;
        if (!f.ble) f.have = 0;
        snprintf(f.err, sizeof f.err, "%s", err_);
        return rcd_format(&f, buf, cap);
    }

private:
    enum Phase { IDLE, REMOVE_ALL, ADDING, WAIT_RESULT, UPDATE_ALL, RUNNING };

    void reset() {
        connected_ = subscribed_ = inFlight_ = changed_ = false;
        phase_ = IDLE;
        mon_ = seq_ = retries_ = 0;
        lastMs_ = 0;
        memset(&frame_, 0, sizeof frame_);
        err_[0] = 0;
    }
    void nextMonitor(uint32_t nowMs) {
        lastMs_ = nowMs;
        seq_ = 0;
        retries_ = 0;
        if (++mon_ < kRcdMonitorCount) phase_ = ADDING;
        else phase_ = UPDATE_ALL;
    }
    size_t sent(size_t n, uint32_t nowMs) {
        inFlight_ = true;
        lastMs_ = nowMs;
        return n;
    }

    bool connected_, subscribed_, inFlight_, changed_;
    Phase phase_;
    int mon_, seq_, retries_;
    uint32_t lastMs_;
    RcdFrame frame_;
    char err_[24];
};

#endif
