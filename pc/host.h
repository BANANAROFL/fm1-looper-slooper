// The part of the PC app that is not Windows: the engine, the app logic and the MIDI byte stream to and from
// the FM-1. It does for the PC what android/app/src/main/cpp/native-lib.cpp does in the creator's Android app.
#pragma once
#include <Common.h>
#include <SamplerApp.h>
#include <SamplerUI.h>
#include <Session.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct Host {
    Session session{SAMPLERATE};
    std::mutex mtx;                                  // guards app, ui and the parser; audio does not take it
    std::vector<std::vector<uint8_t>> out;           // SysEx messages waiting to be sent to the FM-1
    std::unique_ptr<SamplerApp> app;
    std::unique_ptr<SamplerUI> ui;

    Host(const std::string& dataDir, const std::string& sampleDir) {
        session.setDataDir(dataDir);                 // before the app: it reads the library and loads the first samples
        session.setSampleDir(sampleDir);
        app = std::make_unique<SamplerApp>(session, [this](const uint8_t* m, size_t n) { out.emplace_back(m, m + n); });
        ui = std::make_unique<SamplerUI>(*app);
    }

    // Raw MIDI from the FM-1, in pieces of any size.
    void midiIn(const uint8_t* d, size_t n) {
        std::lock_guard<std::mutex> l(mtx);
        for (size_t i = 0; i < n; i++) byte(d[i]);
    }
    void midiReset() { std::lock_guard<std::mutex> l(mtx); inSx_ = false; sx_.clear(); len_ = 0; }

    // Call about every 16 ms; returns the messages for the FM-1, one SysEx message each.
    std::vector<std::vector<uint8_t>> tick(uint32_t nowMs) {
        std::lock_guard<std::mutex> l(mtx);
        app->tick(nowMs);
        std::vector<std::vector<uint8_t>> r;
        r.swap(out);
        return r;
    }

private:
    std::vector<uint8_t> sx_;
    bool inSx_ = false;
    uint8_t msg_[3] = {0, 0, 0};
    int len_ = 0, need_ = 3;

    void byte(uint8_t s) {
        if (s >= 0xf8) return;                       // real time: may come anywhere, even inside a SysEx
        if (inSx_) {
            if (s >= 0x80 && s != 0xf7) { inSx_ = false; byte(s); return; }   // another message ends a broken SysEx
            if (sx_.size() < 256) sx_.push_back(s);
            if (s == 0xf7) { inSx_ = false; app->onSysex(sx_.data(), sx_.size()); }
            return;
        }
        if (s == 0xf0) { inSx_ = true; sx_.assign(1, s); len_ = 0; return; }
        if (s >= 0xf0) { len_ = 0; return; }
        if (s >= 0x80) { msg_[0] = s; len_ = 1; need_ = ((s & 0xf0) == 0xc0 || (s & 0xf0) == 0xd0) ? 2 : 3; return; }
        if (len_ == 0) return;                       // a data byte without a status
        msg_[len_++] = s;
        if (len_ == need_) { if (need_ == 3) app->onMidi(msg_, 3); len_ = 1; }   // running status: the status stays
    }
};
