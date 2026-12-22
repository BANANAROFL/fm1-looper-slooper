// FM1 Sampler for Windows: the creator's engine and screen (github.com/ferluht/fm1-sampler, built in unchanged)
// with a window, mouse, sound output, microphone, file loading and the USB MIDI link to the FM-1.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>
#include <initguid.h>
#include <knownfolders.h>
#include <audioclient.h>
#include <avrt.h>
#include <commdlg.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <shlobj.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <thread>

#include "host.h"
#include "samples_list.h"   // made by gen_resources.py: the creator's sample library, carried inside the .exe

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

namespace fs = std::filesystem;

static Host* g_host = nullptr;
static std::atomic<bool> g_run{true};
static std::atomic<bool> g_midiUp{false};
static HWND g_wnd = nullptr;
static std::string g_dataDir;
constexpr UINT WM_APP_PICK = WM_APP + 1;

static std::string utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}
static bool contains(std::wstring hay, const wchar_t* needle) {
    for (auto& c : hay) c = (wchar_t)towlower(c);
    return hay.find(needle) != std::wstring::npos;
}
static void say(const std::string& s) {
    std::lock_guard<std::mutex> l(g_host->mtx);
    g_host->app->say(s);
}

// ------------------------------------------------------------------------------------------- samples ----
static bool extractSamples(const fs::path& dir) {
    if (fs::exists(dir / ".v1")) return true;
    for (const auto& s : kSamples) {
        HRSRC r = FindResourceA(nullptr, s.res, MAKEINTRESOURCEA(10));
        if (!r) return false;
        HGLOBAL g = LoadResource(nullptr, r);
        const char* data = static_cast<const char*>(LockResource(g));
        const DWORD size = SizeofResource(nullptr, r);
        const fs::path to = dir / fs::path(wide(s.path));
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        std::ofstream f(to, std::ios::binary);
        f.write(data, size);
        if (!f) return false;
    }
    std::ofstream(dir / ".v1") << "1";
    return true;
}

// --------------------------------------------------------------------------------------- the FM-1 MIDI ----
struct Midi {
    HMIDIIN in = nullptr;
    HMIDIOUT outH = nullptr;
    std::wstring inName, outName;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::mutex qm;
    std::vector<uint8_t> bytes;              // received, not yet parsed
    std::vector<MIDIHDR*> returned;          // input buffers to hand back to Windows
    std::atomic<bool> closing{false};
    MIDIHDR hdr[8] = {};
    char buf[8][512];
    struct Msg { MIDIHDR h{}; std::vector<uint8_t> d; };
    std::list<Msg> pending;                  // SysEx messages Windows is still sending
    uint32_t lastScan = 0;
    bool toldBusy = false;

    static void CALLBACK proc(HMIDIIN, UINT msg, DWORD_PTR self, DWORD_PTR p1, DWORD_PTR) {
        Midi& m = *reinterpret_cast<Midi*>(self);
        if (msg == MIM_DATA) {
            const uint8_t b[3] = {(uint8_t)(p1 & 0xff), (uint8_t)(p1 >> 8 & 0xff), (uint8_t)(p1 >> 16 & 0xff)};
            const int n = b[0] >= 0xf8 ? 1 : ((b[0] & 0xf0) == 0xc0 || (b[0] & 0xf0) == 0xd0) ? 2 : 3;
            std::lock_guard<std::mutex> l(m.qm);
            m.bytes.insert(m.bytes.end(), b, b + n);
        } else if (msg == MIM_LONGDATA || msg == MIM_LONGERROR) {
            MIDIHDR* h = reinterpret_cast<MIDIHDR*>(p1);
            std::lock_guard<std::mutex> l(m.qm);
            if (msg == MIM_LONGDATA) m.bytes.insert(m.bytes.end(), h->lpData, h->lpData + h->dwBytesRecorded);
            if (!m.closing && h->dwBytesRecorded) m.returned.push_back(h);
        } else
            return;
        SetEvent(m.event);
    }

    // The port of the FM-1: SLOOP calls itself "Felucca FM-1"; other names it may carry follow.
    static int rank(const std::wstring& n) {
        const wchar_t* keys[] = {L"felucca", L"sloop", L"fm-1", L"fm1", L"m-vave", L"mvave", L"sinco"};
        for (int i = 0; i < 7; i++) if (contains(n, keys[i])) return i;
        return 99;
    }
    static int findIn(std::wstring& name) {
        int best = -1, br = 99;
        for (UINT i = 0; i < midiInGetNumDevs(); i++) {
            MIDIINCAPSW c{};
            if (midiInGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR && rank(c.szPname) < br) { br = rank(c.szPname); best = (int)i; name = c.szPname; }
        }
        return best;
    }
    static int findOut(std::wstring& name) {
        int best = -1, br = 99;
        for (UINT i = 0; i < midiOutGetNumDevs(); i++) {
            MIDIOUTCAPSW c{};
            if (midiOutGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR && rank(c.szPname) < br) { br = rank(c.szPname); best = (int)i; name = c.szPname; }
        }
        return best;
    }

    void open() {
        std::wstring a, b;
        const int i = findIn(a), o = findOut(b);
        if (i < 0 || o < 0) return;
        MMRESULT r1 = midiInOpen(&in, (UINT)i, (DWORD_PTR)&proc, (DWORD_PTR)this, CALLBACK_FUNCTION);
        MMRESULT r2 = r1 == MMSYSERR_NOERROR ? midiOutOpen(&outH, (UINT)o, 0, 0, CALLBACK_NULL) : r1;
        if (r1 != MMSYSERR_NOERROR || r2 != MMSYSERR_NOERROR) {
            if (!toldBusy) { toldBusy = true; say("FM-1 BUSY: CLOSE OTHER MUSIC PROGRAMS AND BROWSERS"); }
            close();
            return;
        }
        toldBusy = false;
        inName = a; outName = b; closing = false;
        g_host->midiReset();
        for (int k = 0; k < 8; k++) {
            hdr[k] = MIDIHDR{};
            hdr[k].lpData = buf[k];
            hdr[k].dwBufferLength = sizeof buf[k];
            midiInPrepareHeader(in, &hdr[k], sizeof(MIDIHDR));
            midiInAddBuffer(in, &hdr[k], sizeof(MIDIHDR));
        }
        midiInStart(in);
        g_midiUp = true;
    }
    void close() {
        closing = true;
        g_midiUp = false;
        if (in) {
            midiInStop(in);
            midiInReset(in);
            for (auto& h : hdr) if (h.dwFlags & MHDR_PREPARED) midiInUnprepareHeader(in, &h, sizeof(MIDIHDR));
            midiInClose(in);
            in = nullptr;
        }
        if (outH) {
            midiOutReset(outH);
            for (auto& m : pending) midiOutUnprepareHeader(outH, &m.h, sizeof(MIDIHDR));
            midiOutClose(outH);
            outH = nullptr;
        }
        pending.clear();
        std::lock_guard<std::mutex> l(qm);
        returned.clear();
        bytes.clear();
    }
    // Connect, notice an unplug, parse what arrived.
    void service(uint32_t now) {
        if (now - lastScan >= 1000) {
            lastScan = now;
            if (!in) open();
            else {
                std::wstring a, b;
                if (findIn(a) < 0 || findOut(b) < 0 || a != inName || b != outName) close();
            }
        }
        std::vector<uint8_t> got;
        std::vector<MIDIHDR*> back;
        {
            std::lock_guard<std::mutex> l(qm);
            got.swap(bytes);
            back.swap(returned);
        }
        if (in) for (MIDIHDR* h : back) midiInAddBuffer(in, h, sizeof(MIDIHDR));
        if (!got.empty()) g_host->midiIn(got.data(), got.size());
    }
    void send(std::vector<std::vector<uint8_t>>& msgs) {
        if (!outH) return;
        for (auto it = pending.begin(); it != pending.end();) {
            if (it->h.dwFlags & MHDR_DONE) { midiOutUnprepareHeader(outH, &it->h, sizeof(MIDIHDR)); it = pending.erase(it); }
            else ++it;
        }
        if (pending.size() > 64) { close(); return; }   // nothing is leaving: reconnect
        for (auto& d : msgs) {
            pending.emplace_back();
            Msg& m = pending.back();
            m.d = std::move(d);
            m.h.lpData = reinterpret_cast<LPSTR>(m.d.data());
            m.h.dwBufferLength = m.h.dwBytesRecorded = (DWORD)m.d.size();
            if (midiOutPrepareHeader(outH, &m.h, sizeof(MIDIHDR)) != MMSYSERR_NOERROR || midiOutLongMsg(outH, &m.h, sizeof(MIDIHDR)) != MMSYSERR_NOERROR) { close(); return; }
        }
    }
};

static void surfaceThread() {
    static Midi midi;
    const auto t0 = std::chrono::steady_clock::now();
    uint32_t lastTick = 0;
    while (g_run) {
        WaitForSingleObject(midi.event, 4);
        const uint32_t now = (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        midi.service(now);
        if (now - lastTick < 16) continue;
        lastTick = now;
        auto msgs = g_host->tick(now);
        midi.send(msgs);
        bool pick;
        {
            std::lock_guard<std::mutex> l(g_host->mtx);
            g_host->ui->setLink(g_midiUp, g_midiUp);
            pick = g_host->app->wantFile();
        }
        if (pick) PostMessageW(g_wnd, WM_APP_PICK, 0, 0);
    }
    midi.close();
}

// --------------------------------------------------------------------------------------------- sound ----
template <class T> static void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }

static std::wstring deviceId(IMMDeviceEnumerator* en, EDataFlow flow) {
    IMMDevice* d = nullptr;
    std::wstring r;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &d))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id))) { r = id; CoTaskMemFree(id); }
        d->Release();
    }
    return r;
}
static std::wstring friendlyName(IMMDevice* d) {
    IPropertyStore* p = nullptr;
    std::wstring r;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &p))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(p->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) r = v.pwszVal;
        PropVariantClear(&v);
        p->Release();
    }
    return r;
}
static bool isFm1(const std::wstring& n) { return contains(n, L"felucca") || contains(n, L"fm-1") || contains(n, L"sloop"); }
// The computer's microphone. Never the FM-1's own recording input, which Windows may have made the default.
static IMMDevice* microphone(IMMDeviceEnumerator* en) {
    IMMDevice* d = nullptr;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &d))) {
        if (!isFm1(friendlyName(d))) return d;
        drop(d);
    }
    IMMDeviceCollection* all = nullptr;
    if (FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all))) return nullptr;
    UINT n = 0;
    all->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        if (FAILED(all->Item(i, &d))) continue;
        if (!isFm1(friendlyName(d))) break;
        drop(d);
    }
    all->Release();
    return d;
}
static WAVEFORMATEX floatFormat(int channels) {
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    f.nChannels = (WORD)channels;
    f.nSamplesPerSec = SAMPLERATE;
    f.wBitsPerSample = 32;
    f.nBlockAlign = (WORD)(4 * channels);
    f.nAvgBytesPerSec = SAMPLERATE * f.nBlockAlign;
    return f;
}

static void audioThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Denormals::enableOnThisThread();
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const DWORD convert = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;   // the engine runs at 44.1 kHz; Windows converts
    bool toldMic = false, toldOut = false;
    while (g_run) {
        IMMDevice *outDev = nullptr, *inDev = nullptr;
        IAudioClient *outC = nullptr, *inC = nullptr;
        IAudioRenderClient* render = nullptr;
        IAudioCaptureClient* capture = nullptr;
        const std::wstring outId = deviceId(en, eRender), inId = deviceId(en, eCapture);
        WAVEFORMATEX stereo = floatFormat(2), mono = floatFormat(1);
        UINT32 size = 0;
        bool ok = SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &outDev))
            && SUCCEEDED(outDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&outC))
            && SUCCEEDED(outC->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | convert, 200000, 0, &stereo, nullptr))
            && SUCCEEDED(outC->SetEventHandle(ready))
            && SUCCEEDED(outC->GetBufferSize(&size))
            && SUCCEEDED(outC->GetService(__uuidof(IAudioRenderClient), (void**)&render))
            && SUCCEEDED(outC->Start());
        if (ok) {
            inDev = microphone(en);
            const bool mic = inDev
                && SUCCEEDED(inDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&inC))
                && SUCCEEDED(inC->Initialize(AUDCLNT_SHAREMODE_SHARED, convert, 1000000, 0, &mono, nullptr))
                && SUCCEEDED(inC->GetService(__uuidof(IAudioCaptureClient), (void**)&capture))
                && SUCCEEDED(inC->Start());
            if (!mic) { drop(capture); if (!toldMic) { toldMic = true; say("NO MICROPHONE (CHECK WINDOWS PRIVACY SETTINGS)"); } }
            toldOut = false;
            std::deque<float> fifo;
            std::vector<float> in;
            ULONGLONG checked = GetTickCount64();
            while (g_run) {
                if (WaitForSingleObject(ready, 500) != WAIT_OBJECT_0) break;
                if (capture) {
                    UINT32 packet = 0;
                    while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet) {
                        BYTE* p = nullptr; UINT32 n = 0; DWORD flags = 0;
                        if (FAILED(capture->GetBuffer(&p, &n, &flags, nullptr, nullptr))) break;
                        const float* f = reinterpret_cast<const float*>(p);
                        for (UINT32 i = 0; i < n; i++) fifo.push_back(flags & AUDCLNT_BUFFERFLAGS_SILENT ? 0.f : f[i]);
                        capture->ReleaseBuffer(n);
                    }
                }
                UINT32 pad = 0;
                if (FAILED(outC->GetCurrentPadding(&pad))) break;
                const UINT32 frames = size - pad;
                if (frames) {
                    BYTE* p = nullptr;
                    if (FAILED(render->GetBuffer(frames, &p))) break;
                    const float* mi = nullptr;
                    if (capture) {
                        while (fifo.size() > frames + 2205u) fifo.pop_front();   // never let the microphone fall behind
                        in.assign((size_t)frames * 2, 0.f);
                        for (UINT32 i = 0; i < frames && !fifo.empty(); i++) { in[2 * i] = in[2 * i + 1] = fifo.front(); fifo.pop_front(); }
                        mi = in.data();
                    }
                    g_host->session.process(reinterpret_cast<float*>(p), mi, (int)frames);
                    render->ReleaseBuffer(frames, 0);
                }
                if (GetTickCount64() - checked > 1000) {   // headphones plugged in, another device chosen: reopen
                    checked = GetTickCount64();
                    if (deviceId(en, eRender) != outId || deviceId(en, eCapture) != inId) break;
                }
            }
        } else if (!toldOut) {
            toldOut = true;
            say("NO SOUND OUTPUT");
        }
        if (inC) inC->Stop();
        if (outC) outC->Stop();
        drop(capture); drop(render); drop(inC); drop(outC); drop(inDev); drop(outDev);
        for (int i = 0; i < 10 && g_run; i++) Sleep(50);
    }
    CloseHandle(ready);
    drop(en);
    CoUninitialize();
}

// --------------------------------------------------------------------------------------- file loading ----
// Any format Windows can decode -> a 16-bit WAV in the data folder (sample_*.wav is the user's library).
static bool importAudio(const std::wstring& file) {
    IMFSourceReader* rd = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(file.c_str(), nullptr, &rd))) return false;
    IMFMediaType *want = nullptr, *got = nullptr;
    UINT32 ch = 0, rate = 0;
    std::vector<int16_t> pcm;
    const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    bool ok = SUCCEEDED(MFCreateMediaType(&want))
        && SUCCEEDED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        && SUCCEEDED(want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM))
        && SUCCEEDED(want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
        && SUCCEEDED(rd->SetCurrentMediaType(stream, nullptr, want))
        && SUCCEEDED(rd->GetCurrentMediaType(stream, &got))
        && SUCCEEDED(got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch))
        && SUCCEEDED(got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))
        && ch >= 1 && rate >= 8000;
    const size_t limit = (size_t)90 * rate * min<UINT32>(ch, 2);   // 90 s, as on the phone
    while (ok && pcm.size() < limit) {
        DWORD flags = 0;
        IMFSample* s = nullptr;
        if (FAILED(rd->ReadSample(stream, 0, nullptr, &flags, nullptr, &s))) break;
        if (s) {
            IMFMediaBuffer* b = nullptr;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
                BYTE* p = nullptr; DWORD len = 0;
                if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
                    const int16_t* v = reinterpret_cast<const int16_t*>(p);
                    for (size_t i = 0; i + ch <= len / 2; i += ch)
                        for (UINT32 c = 0; c < min<UINT32>(ch, 2); c++) pcm.push_back(v[i + c]);
                    b->Unlock();
                }
                b->Release();
            }
            s->Release();
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    drop(got); drop(want); drop(rd);
    if (!ok || pcm.empty()) return false;
    if (pcm.size() > limit) pcm.resize(limit);

    std::string base = utf8(fs::path(file).stem().c_str()), name;
    for (char c : base) if (isalnum((unsigned char)c) || c == ' ' || c == '_' || c == '-') name += c;
    if (name.empty()) name = "import";
    const fs::path out = fs::path(wide(g_dataDir)) / wide("sample_" + name + ".wav");
    {
        const uint32_t n = (uint32_t)pcm.size() * 2, ch2 = min<UINT32>(ch, 2);
        std::ofstream f(out, std::ios::binary);
        auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
        f.write("RIFF", 4); u32(36 + n); f.write("WAVEfmt ", 8); u32(16); u16(1); u16((uint16_t)ch2); u32(rate); u32(rate * ch2 * 2); u16((uint16_t)(ch2 * 2)); u16(16);
        f.write("data", 4); u32(n);
        f.write(reinterpret_cast<const char*>(pcm.data()), n);
        if (!f) return false;
    }
    std::lock_guard<std::mutex> l(g_host->mtx);
    g_host->app->importFile(utf8(out.c_str()));
    return true;
}
static void pickFile(HWND owner) {
    wchar_t file[1024] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = owner;
    o.lpstrFilter = L"Audio files\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.ogg\0All files\0*.*\0";
    o.lpstrFile = file;
    o.nMaxFile = 1024;
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    say("READING THE FILE...");
    std::thread([path = std::wstring(file)] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (!importAudio(path)) say("CANNOT READ THIS FILE");
        CoUninitialize();
    }).detach();
}

// ------------------------------------------------------------------------------------------- drawing ----
// Replays the draw operations of the creator's phone screen, as SamplerView.java does on Android.
struct View {
    float scale = 1, offY = 0;                       // layout units -> pixels; the layout is 400 units high
    std::map<std::pair<int, int>, Gdiplus::Font*> fonts;
    Gdiplus::FontFamily family{L"Consolas"};

    void layout(int w, int h) {
        scale = max(0.1f, min(h / 400.f, w / 860.f));   // narrower than 860 units, the fourth knob is cut off
        offY = (h - 400.f * scale) / 2.f;
    }
    Gdiplus::Font* font(float px, bool bold) {
        const std::pair<int, int> key{(int)std::lround(px * 4), bold ? 1 : 0};
        auto it = fonts.find(key);
        if (it != fonts.end()) return it->second;
        if (fonts.size() > 200) { for (auto& f : fonts) delete f.second; fonts.clear(); }
        const Gdiplus::FontFamily* fam = family.IsAvailable() ? &family : Gdiplus::FontFamily::GenericMonospace();
        return fonts[key] = new Gdiplus::Font(fam, max(1.f, key.first / 4.f), bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    }
    static void rounded(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float r) {
        r = min(r, min(w, h) / 2.f);
        if (r <= 0.5f) { p.AddRectangle(Gdiplus::RectF(x, y, w, h)); return; }
        p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
        p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
        p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
        p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
        p.CloseFigure();
    }
    void draw(Gdiplus::Graphics& g, int w, int h, uint32_t now) {
        using namespace Gdiplus;
        layout(w, h);
        std::vector<UiOp> ops;
        {
            std::lock_guard<std::mutex> l(g_host->mtx);
            g_host->ui->setSize(w / scale, 400.f, 0, 0);
            g_host->ui->frame(now);
            ops = g_host->ui->ops();
        }
        // the bars above and below (a window taller than the layout) take the screen's own background
        uint32_t back = 0xff14141a;
        for (const auto& o : ops) if (o.type == UiOp::RRECT && o.f[2] >= w / scale - 1 && o.f[3] >= 399) { back = o.color; break; }
        g.ResetClip();
        g.ResetTransform();
        g.Clear(Color(0xff000000 | back));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.TranslateTransform(0, offY);
        g.ScaleTransform(scale, scale);
        std::vector<GraphicsState> saved;
        for (const auto& o : ops) {
            const float* f = o.f;
            SolidBrush brush{Color(o.color)};
            switch (o.type) {
            case UiOp::RRECT: {
                GraphicsPath p;
                rounded(p, f[0], f[1], f[2], f[3], f[4]);
                g.FillPath(&brush, &p);
                break;
            }
            case UiOp::STROKE: {
                GraphicsPath p;
                rounded(p, f[0], f[1], f[2], f[3], f[4]);
                Pen pen(Color(o.color), max(f[5], 1.f / scale));
                g.DrawPath(&pen, &p);
                break;
            }
            case UiOp::TEXT: {
                // drawn in pixels, so that the glyphs are hinted at their real size
                const GraphicsState s = g.Save();
                g.ResetTransform();
                const bool bold = f[4] != 0;
                Font* ft = font(f[2] * scale, bold);
                FontFamily fam;
                ft->GetFamily(&fam);
                const int style = bold ? FontStyleBold : FontStyleRegular;
                const float ascent = ft->GetSize() * fam.GetCellAscent(style) / fam.GetEmHeight(style);
                StringFormat fmt(StringFormat::GenericTypographic());
                fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoClip);
                const int al = (int)f[3];
                fmt.SetAlignment(al == 1 ? StringAlignmentCenter : al == 2 ? StringAlignmentFar : StringAlignmentNear);
                const std::wstring t = wide(o.text);
                g.DrawString(t.c_str(), -1, ft, PointF(f[0] * scale, f[1] * scale + offY - ascent), &fmt, &brush);
                g.Restore(s);
                break;
            }
            case UiOp::LINE: {
                Pen pen(Color(o.color), max(f[4], 1.f / scale));
                pen.SetStartCap(LineCapRound);
                pen.SetEndCap(LineCapRound);
                g.DrawLine(&pen, f[0], f[1], f[2], f[3]);
                break;
            }
            case UiOp::CIRCLE:
                g.FillEllipse(&brush, f[0] - f[2], f[1] - f[2], 2 * f[2], 2 * f[2]);
                break;
            case UiOp::TRI: {
                const PointF pts[3] = {{f[0], f[1]}, {f[2], f[3]}, {f[4], f[5]}};
                g.FillPolygon(&brush, pts, 3);
                break;
            }
            case UiOp::CLIP:
                saved.push_back(g.Save());
                g.SetClip(RectF(f[0], f[1], f[2], f[3]), CombineModeIntersect);
                break;
            case UiOp::ENDCLIP:
                if (!saved.empty()) { g.Restore(saved.back()); saved.pop_back(); }
                break;
            }
        }
        while (!saved.empty()) { g.Restore(saved.back()); saved.pop_back(); }
    }
    void touch(int action, int px, int py, uint32_t now) {
        std::lock_guard<std::mutex> l(g_host->mtx);
        g_host->ui->touch(action, px / scale, (py - offY) / scale, now);
    }
};

static View* g_view = nullptr;
static uint32_t uiNow() { return (uint32_t)GetTickCount64(); }

static void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    const int w = rc.right, ht = rc.bottom;
    static HDC mem = nullptr;
    static HBITMAP bmp = nullptr;
    static int bw = 0, bh = 0;
    if (w > 0 && ht > 0) {
        if (!mem) mem = CreateCompatibleDC(dc);
        if (w != bw || ht != bh) {
            HBITMAP n = CreateCompatibleBitmap(dc, w, ht);
            SelectObject(mem, n);
            if (bmp) DeleteObject(bmp);
            bmp = n; bw = w; bh = ht;
        }
        {
            Gdiplus::Graphics g(mem);
            g_view->draw(g, w, ht, uiNow());
        }
        BitBlt(dc, 0, 0, w, ht, mem, 0, 0, SRCCOPY);
    }
    EndPaint(h, &ps);
}
static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static bool down = false;
    switch (m) {
    case WM_TIMER: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_PAINT: paint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: down = true; SetCapture(h); g_view->touch(0, GET_X_LPARAM(l), GET_Y_LPARAM(l), uiNow()); return 0;
    case WM_MOUSEMOVE: if (down) g_view->touch(1, GET_X_LPARAM(l), GET_Y_LPARAM(l), uiNow()); return 0;
    case WM_LBUTTONUP: if (down) { down = false; g_view->touch(2, GET_X_LPARAM(l), GET_Y_LPARAM(l), uiNow()); ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: if (down) { down = false; g_view->touch(2, -1000, -1000, uiNow()); } return 0;
    case WM_APP_PICK: pickFile(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ----------------------------------------------------------------------------------------- self-test ----
// FM1Sampler.exe --selftest DIR : no FM-1 and no sound card needed. Plays the engine through the same byte
// parser the FM-1 feeds, loads a file, draws the screen; writes DIR/selftest.txt and DIR/screen.png.
static int pngEncoder(CLSID& id) {
    UINT n = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&n, &size);
    std::vector<uint8_t> buf(size);
    auto* e = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    Gdiplus::GetImageEncoders(n, size, e);
    for (UINT i = 0; i < n; i++) if (!wcscmp(e[i].MimeType, L"image/png")) { id = e[i].Clsid; return 1; }
    return 0;
}
static int selftest(const fs::path& dir) {
    std::ofstream log(dir / "selftest.txt");
    int fails = 0;
    auto check = [&](bool ok, const char* what) { log << (ok ? "ok    " : "FAIL  ") << what << std::endl; if (!ok) fails++; };
    Denormals::enableOnThisThread();
    std::vector<float> buf(512);
    float peak = 0;
    uint32_t now = 0;
    size_t sent = 0;
    auto run = [&](int ms) {
        for (int t = 0; t < ms; t += 16) {
            for (int b = 0; b < 3; b++) {
                std::fill(buf.begin(), buf.end(), 0.f);
                g_host->session.process(buf.data(), nullptr, 256);
                for (float v : buf) peak = std::max(peak, std::fabs(v));
                Sleep(1);
            }
            now += 16;
            sent += g_host->tick(now).size();
        }
    };
    auto midi = [&](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] = {a, b, c}; g_host->midiIn(m, 3); };
    run(2000);
    check(sent > 0, "the app sends messages for the FM-1");
    check(g_host->app->hasSample(0), "the bundled sample library loads");
    peak = 0; midi(0x90, 60, 100); run(500); midi(0x80, 60, 0); run(100);
    check(peak > 0.02f, "a key from the FM-1 makes sound");
    midi(0x91, 13, 100); run(64); midi(0x81, 13, 0);                      // REC
    for (int n : {60, 64, 67, 72}) { midi(0x90, (uint8_t)n, 100); run(300); midi(0x80, (uint8_t)n, 0); run(100); }
    midi(0x91, 13, 100); run(64); midi(0x81, 13, 0); run(600);            // REC again: the loop is made
    check(g_host->app->loopExists(), "REC records a loop");
    peak = 0; run(2000);
    check(peak > 0.02f, "the loop plays");

    const fs::path tone = dir / "tone test.wav";
    {
        std::ofstream f(tone, std::ios::binary);
        const uint32_t n = 44100 * 2;
        auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
        f.write("RIFF", 4); u32(36 + n); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1); u32(44100); u32(88200); u16(2); u16(16); f.write("data", 4); u32(n);
        for (int i = 0; i < 44100; i++) u16((uint16_t)(int16_t)(12000 * std::sin(i * 440.0 * 6.283185307 / 44100)));
    }
    check(importAudio(tone.wstring()), "Windows decodes a file picked from disk");
    run(1500);
    check(g_host->app->sampleLabel(g_host->app->track()).find("tone") != std::string::npos, "the file lands on the selected track");

    std::wstring a, b;
    Midi::findIn(a); Midi::findOut(b);
    log << "MIDI inputs " << midiInGetNumDevs() << ", outputs " << midiOutGetNumDevs() << " (no FM-1 expected here)" << std::endl;

    for (const auto& size : {std::pair<int, int>{1280, 600}, std::pair<int, int>{900, 640}}) {
        Gdiplus::Bitmap bmp(size.first, size.second, PixelFormat32bppARGB);
        { Gdiplus::Graphics g(&bmp); g_view->draw(g, size.first, size.second, 5000); }
        CLSID png;
        const std::wstring name = (dir / (size.first == 1280 ? "screen.png" : "screen-narrow.png")).wstring();
        check(pngEncoder(png) && bmp.Save(name.c_str(), &png, nullptr) == Gdiplus::Ok, "the screen draws");
    }
    log << (fails ? "SELFTEST FAILED" : "SELFTEST PASSED") << std::endl;
    return fails ? 1 : 0;
}

// ----------------------------------------------------------------------------------------------- main ----
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool test = argc >= 3 && !wcscmp(argv[1], L"--selftest");
    HANDLE once = CreateMutexW(nullptr, FALSE, L"FM1SamplerForPC");
    if (!test && once && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(L"FM1Sampler", nullptr)) { ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &gi, nullptr);

    fs::path data;
    if (test) data = fs::path(argv[2]) / "data";
    else {
        PWSTR p = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) return 1;
        data = fs::path(p) / L"FM1Sampler";
        CoTaskMemFree(p);
    }
    std::error_code ec;
    fs::create_directories(data / "samples", ec);
    if (!extractSamples(data / "samples")) {
        MessageBoxW(nullptr, L"Could not write the sample library to your user folder.", L"FM1 Sampler", MB_ICONERROR);
        return 1;
    }
    g_dataDir = utf8(data.c_str());
    Host host(g_dataDir, utf8((data / "samples").c_str()));
    g_host = &host;
    static View view;
    g_view = &view;

    if (test) {
        const int r = selftest(fs::path(argv[2]));
        ExitProcess((UINT)r);
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"FM1Sampler";
    RegisterClassW(&wc);
    RECT work{0, 0, 1280, 720};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int cw = min(1400, (int)(work.right - work.left) * 9 / 10), ch = cw * 400 / 860;
    RECT r{0, 0, cw, ch};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_wnd = CreateWindowW(wc.lpszClassName, L"FM1 Sampler", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;
    std::thread audio(audioThread), surface(surfaceThread);
    ShowWindow(g_wnd, show);
    SetTimer(g_wnd, 1, 30, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    g_run = false;
    surface.join();
    audio.join();
    ExitProcess(0);   // the engine's loader thread and any file import end with the process
}
