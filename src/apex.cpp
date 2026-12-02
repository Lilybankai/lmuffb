// Apex mode: MyFFB as a hidden child process of Apex AIO, driven over NDJSON (docs/wheel-contract.md).
//
// Threads:
//   main      hidden window (DirectInput needs an HWND) + message loop; owns g_set and handles every
//             command, the 10 Hz status and saving. Nothing on it blocks for long.
//   stdin     reads command lines, parses them, posts them to main. EOF -> quit.
//   stdout    writes queued event lines. A failed write (Apex gone) -> quit.
//   stderr    free-form log lines (never blocks anything; dropped if Apex doesn't read them).
//   ticker    posts a tick to main every 100 ms.
//   engine / telemetry / device list: as in the standalone app.
//
// Safety: stdin EOF, a broken stdout pipe, `quit`, WM_CLOSE and logoff all go through RequestQuit:
// the engine is stopped (force zeroed, effects stopped, wheel released), settings saved, exit 0.
// A watchdog terminates the process 3 s later if that ever hangs.
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "apex.h"
#include "engine.h"
#include "json.h"
#include "settings.h"
#include "sliders.h"
#include "telemetry.h"
#include "version.h"
#include "vjoy.h"
#include "wheel.h"

namespace {

enum { WM_APP_CMD = WM_APP + 1, WM_APP_TICK, WM_APP_QUIT };

DWORD g_mainThread = 0;
std::atomic<bool> g_quitting{false};
std::atomic<int> g_exitCode{0};
std::atomic<bool> g_tickPending{false};

void RequestQuit(int code, const char* why);

// ---------------------------------------------------------------------------
// Line writer on its own thread, so a slow or stuck reader never blocks the caller.
// ---------------------------------------------------------------------------
class LineOut {
public:
    void Start(HANDLE h, bool quitOnError) {
        h_ = h; quitOnError_ = quitOnError;
        if (!h_ || h_ == INVALID_HANDLE_VALUE) { broken_ = true; return; }
        std::thread(&LineOut::Run, this).detach();
    }
    void Send(std::string line, bool droppable) {
        if (broken_) return;
        line += '\n';
        std::lock_guard<std::mutex> g(m_);
        if (droppable && q_.size() > 500) return;   // reader isn't keeping up: drop status / log lines
        q_.push_back(std::move(line));
        cv_.notify_all();
    }
    // Wait (at most ms) until everything queued has been written.
    void Flush(DWORD ms) {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return broken_ || (q_.empty() && !writing_); });
    }
private:
    void Run() {
        for (;;) {
            std::string s;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return !q_.empty(); });
                s = std::move(q_.front()); q_.pop_front();
                writing_ = true;
            }
            bool ok = true;
            const char* p = s.data(); DWORD left = (DWORD)s.size();
            while (left > 0) {
                DWORD n = 0;
                if (!WriteFile(h_, p, left, &n, nullptr) || n == 0) { ok = false; break; }
                p += n; left -= n;
            }
            {
                std::lock_guard<std::mutex> g(m_);
                writing_ = false;
                if (!ok) { broken_ = true; q_.clear(); }
                cv_.notify_all();
            }
            if (!ok) {
                if (quitOnError_) RequestQuit(0, "stdout closed");
                return;
            }
        }
    }
    HANDLE h_ = nullptr;
    bool quitOnError_ = false;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::string> q_;
    bool writing_ = false;
    std::atomic<bool> broken_{false};
};

LineOut g_out, g_err;

void ErrLog(const std::string& msg) { g_err.Send("[MyFFB] " + msg, true); }

void Emit(const JsonWriter& w, bool droppable = false) { g_out.Send(w.Text(), droppable); }

void Log(const char* level, const std::string& msg) {
    ErrLog(std::string(level) + ": " + msg);
    JsonWriter w;
    w.Begin().Str("type", "log").Str("level", level).Str("msg", msg).End();
    Emit(w, true);
}

void RequestQuit(int code, const char* why) {
    if (g_quitting.exchange(true)) return;
    g_exitCode = code;
    ErrLog(std::string("shutting down: ") + why);
    PostThreadMessageW(g_mainThread, WM_APP_QUIT, 0, 0);
    // Last resort: never outlive Apex. Process exit releases the wheel even if the clean path hangs.
    std::thread([code] { Sleep(3000); TerminateProcess(GetCurrentProcess(), (UINT)code); }).detach();
}

// ---------------------------------------------------------------------------
// State owned by the main thread
// ---------------------------------------------------------------------------
Settings g_set;
Telemetry g_tel;
Engine g_eng;
HWND g_hwnd = nullptr;

std::mutex g_cmdM;
std::deque<JsonObject> g_cmds;

bool g_dirty = false;
ULONGLONG g_saveDue = 0;
int g_recSeen = 0;
bool g_wheelOpenSeen = false;
std::wstring g_wheelNameSeen;
uint64_t g_wheelsSeq = 0;
bool g_wheelsReply = false, g_wheelsEverSent = false;
std::vector<std::wstring> g_wheelsSent;   // guid|name of the last list sent
bool g_vjoyInstalled = false;
ULONGLONG g_vjoyCheckAt = 0;
// A calibration the engine was asked for and hasn't answered yet: 0 = none. The push is 0.4 s of
// wall clock; if no result comes by this deadline (the engine loop stalled inside a DirectInput
// call), Apex is told "timeout" and the engine is told to drop it, so a calibration always ends.
ULONGLONG g_calibDeadline = 0;
const ULONGLONG kCalibAnswerMs = 3000;

// ---------------------------------------------------------------------------
// Settings keys (contract section 4)
// ---------------------------------------------------------------------------
enum KType { KF, KB, KI, KS };
struct KeyDef {
    const char* name; KType t;
    float Settings::* f; bool Settings::* b; int Settings::* i; std::wstring Settings::* s;
    int lo, hi;
};
#define KEY_F(n) { #n, KF, &Settings::n, nullptr, nullptr, nullptr, 0, 0 }
#define KEY_B(n) { #n, KB, nullptr, &Settings::n, nullptr, nullptr, 0, 0 }
#define KEY_I(n, lo, hi) { #n, KI, nullptr, nullptr, &Settings::n, nullptr, lo, hi }
#define KEY_S(n) { #n, KS, nullptr, nullptr, nullptr, &Settings::n, 0, 0 }
const KeyDef kKeys[] = {
    KEY_F(ffbGain), KEY_F(dynamicDamping), KEY_F(minimumDamper), KEY_F(damperGain),
    KEY_F(curbs), KEY_F(road), KEY_F(slips), KEY_F(abs), KEY_F(audio),
    KEY_F(refTorqueNm), KEY_F(refTorqueIrNm), KEY_F(smoothingMs), KEY_F(centerBoost), KEY_F(prediction),
    KEY_F(hsDamping), KEY_F(lowSpeedDamping), KEY_F(parkingForce), KEY_F(masterLimit),
    KEY_B(useGameFfb), KEY_B(invert), KEY_B(vjoyPassthrough), KEY_I(vjoyId, 1, 16),
    KEY_F(oversteerCue), KEY_F(understeer), KEY_F(lockups), KEY_F(wheelspin), KEY_F(surfaceFx), KEY_F(impacts),
    KEY_B(autoStrength), KEY_B(wobbleGuard), KEY_B(autoUndersteer), KEY_B(autoOversteer),
    KEY_B(autoRotation), KEY_F(baseRotation), KEY_F(rotGT), KEY_F(rotProto), KEY_F(softLock),
    KEY_I(dirSign, -1, 1), KEY_I(irTorqueSign, -1, 1), KEY_F(irLead), KEY_F(irDetail),
    KEY_F(lmuSpikeLimiter),
    KEY_S(deviceGuid), KEY_S(deviceMatch),
};
#undef KEY_F
#undef KEY_B
#undef KEY_I
#undef KEY_S

const SliderDef* SliderFor(float Settings::* f) {
    for (const auto& d : kSliders) if (d.field == f) return &d;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
void EmitSettings() {
    JsonWriter w;
    w.Begin().Str("type", "settings").Begin("settings");
    for (const auto& k : kKeys) {
        switch (k.t) {
        case KF: w.Num(k.name, g_set.*(k.f)); break;
        case KB: w.Bool(k.name, g_set.*(k.b)); break;
        case KI: w.Int(k.name, g_set.*(k.i)); break;
        case KS: w.Str(k.name, g_set.*(k.s)); break;
        }
    }
    w.End().End();
    Emit(w);
}

void EmitWheels(const std::vector<WheelInfo>& list) {
    int sel = PickWheel(list, g_set.deviceGuid, g_set.deviceMatch);
    JsonWriter w;
    w.Begin().Str("type", "wheels").BeginArr("list");
    for (size_t i = 0; i < list.size(); ++i)
        w.Begin().Str("name", list[i].name).Str("guid", list[i].guidStr).Str("product", list[i].productStr)
         .Bool("selected", (int)i == sel).End();
    w.EndArr().End();
    Emit(w);
    g_wheelsSent.clear();
    for (const auto& d : list) g_wheelsSent.push_back(d.guidStr + L"|" + d.name);
    g_wheelsEverSent = true;
}

void EmitCalibration(bool ok, int dirSign, const char* error) {
    JsonWriter w;
    w.Begin().Str("type", "calibration").Bool("ok", ok);
    if (ok) w.Int("dirSign", dirSign); else w.Str("error", error);
    w.End();
    Emit(w);
}

const char* LmuClassName(int c) {
    switch (c) {
    case 0: return "Hypercar"; case 2: return "LMP2 (ELMS)"; case 3: return "LMP2"; case 4: return "LMP3";
    case 5: return "GTE"; case 6: return "GT3"; case 8: return "Pace car"; default: return "";
    }
}

void EmitStatus() {
    TelemSnap t = g_tel.Get();
    EngineStatus e = g_eng.Status();
    const bool connected = g_tel.Connected();
    const Sim game = connected ? g_tel.Game() : Sim::None;
    const bool ir = game == Sim::IRacing;
    const AutoTuneStatus& at = e.at;

    JsonWriter w;
    w.Begin().Str("type", "status")
        .Str("game", game == Sim::LMU ? "lmu" : ir ? "iracing" : "none")
        .Bool("connected", connected)
        .Bool("onTrack", connected && t.onTrack)
        .Bool("active", e.active)
        .Bool("enabled", g_eng.Enabled())
        .Str("reason", e.reason)
        .Bool("calibrated", g_set.dirSign != 0);
    w.Begin("wheel").Bool("open", e.wheelOpen).Str("name", e.wheelOpen ? e.wheelName : std::wstring()).Int("fxRestarts", e.fxRestarts).End();
    w.Begin("vjoy").Bool("installed", g_vjoyInstalled).Bool("open", e.vjoyOpen).Str("text", e.vjoyStatus).End();
    w.Str("car", connected ? std::string(t.car, strnlen(t.car, sizeof(t.car))) : std::string())
     .Str("carClass", !connected ? "" : ir ? std::string(t.carClass, strnlen(t.carClass, sizeof(t.carClass))) : std::string(LmuClassName(t.vehClass)))
     .Num("rotationDeg", e.rotation)
     .Num("carLockDeg", ir ? t.carLockDeg : 0.f)
     .Num("steerDeg", e.steerDeg)
     .Num("gameSteerDeg", ir ? t.gameSteerDeg : 0.f)
     .Num("speedKmh", connected ? t.speedMs * 3.6 : 0.0)
     .Int("gear", connected ? t.gear : 0)
     .Num("rpm", connected ? t.rpm : 0.0)
     .Num("output", e.output).Num("baseNorm", e.baseNorm).Num("clipPct", e.clipPct).Num("damper", e.damper);
    w.Begin("effects").Num("road", e.road).Num("curb", e.curb).Num("slip", e.slip).Num("abs", e.abs).Num("audio", e.audio).End();
    w.Begin("feel")
        .Str("surface", WideToUtf8(e.rf.surfaceName ? e.rf.surfaceName : L"asphalt"))
        .Num("oversteer", e.rf.oversteer).Num("understeer", e.rf.understeer)
        .Num("lock", e.rf.lock).Num("spin", e.rf.spin).Num("impact", e.rf.impact)
        .Bool("slideDirLearned", e.rf.slipDirLearned != 0)
        .Num("slideLearnPct", e.rf.slipDirLearned != 0 ? 100.0 : std::round(e.rf.learnProgress * 100.0))
        .End();
    const bool signKnown = ir ? t.torqueSignKnown : g_set.irTorqueSign != 0;
    w.Begin("iracing")
        .Bool("torqueSignKnown", signKnown)
        .Num("signLearnPct", signKnown ? 100.0 : std::round((ir ? t.signLearn : 0.f) * 100.0))
        .Bool("torque360", ir && t.hasTorqueST).Bool("shocks", ir && t.hasShocks).Bool("surface", ir && t.hasSurface)
        .End();
    w.Begin("autotune")
        .Bool("refLearned", at.refLearned).Num("refNm", at.refNm).Num("p98Nm", at.p98Nm)
        .Num("refLearnPct", at.refLearned ? 100 : std::min(100, at.refSamples * 100 / 2000))
        .Bool("usLearned", at.usLearned).Num("usOnsetDeg", at.usOnsetDeg)
        .Bool("osLearned", at.osLearned).Num("osDeadbandDeg", at.osDeadbandDeg)
        .Num("wobbleBoost", at.wobbleBoost).Int("wobbleEvents", at.wobbleEvents)
        .End();
    w.Begin("rates").Num("telemHz", connected ? g_tel.TelemHz() : 0.0).Num("torqueHz", connected ? g_tel.FfbHz() : 0.0).Num("loopHz", e.loopHz).End();
    w.Num("recordingLeft", std::max(0.0, g_eng.RecordingLeft()));
    w.End();
    Emit(w, true);
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
void SettingsChanged() {
    g_eng.SetSettings(g_set);
    g_dirty = true;
    g_saveDue = GetTickCount64() + 1000;   // saved after 1 s of no changes
    EmitSettings();
}

void DoSet(const JsonObject& c) {
    auto ki = c.find("key"), vi = c.find("value");
    if (ki == c.end() || ki->second.type != JsonValue::Str || vi == c.end()) { Log("warn", "set: needs key and value"); return; }
    const std::string& key = ki->second.s;
    const JsonValue& v = vi->second;
    const KeyDef* k = nullptr;
    for (const auto& d : kKeys) if (key == d.name) { k = &d; break; }
    if (!k) { Log("warn", "set: unknown key '" + key + "'"); return; }
    bool ok = false;
    switch (k->t) {
    case KF:
        if (v.type == JsonValue::Num) {
            double x = v.n;
            if (const SliderDef* d = SliderFor(k->f)) x = std::min<double>(std::max<double>(x, d->lo), d->hi);
            g_set.*(k->f) = (float)x; ok = true;
        }
        break;
    case KB:
        if (v.type == JsonValue::Bool) { g_set.*(k->b) = v.b; ok = true; }
        else if (v.type == JsonValue::Num && (v.n == 0 || v.n == 1)) { g_set.*(k->b) = v.n != 0; ok = true; }
        break;
    case KI:
        if (v.type == JsonValue::Num && v.n == std::floor(v.n) && v.n >= k->lo && v.n <= k->hi) { g_set.*(k->i) = (int)v.n; ok = true; }
        break;
    case KS:
        if (v.type == JsonValue::Str && v.s.size() <= 200) { g_set.*(k->s) = Utf8ToWide(v.s); ok = true; }
        break;
    }
    if (!ok) { Log("warn", "set: bad value for '" + key + "'"); EmitSettings(); return; }
    if (k->i == &Settings::irTorqueSign) g_tel.SetIrTorqueSign(g_set.irTorqueSign);
    SettingsChanged();
    if (k->s) {   // wheel choice changed: re-mark "selected"
        std::vector<WheelInfo> list;
        if (DeviceList::Get().List(list) != 0) EmitWheels(list);
    }
}

void HandleCommand(const JsonObject& c) {
    auto ti = c.find("type");
    if (ti == c.end() || ti->second.type != JsonValue::Str) { ErrLog("command without a type ignored"); return; }
    const std::string& type = ti->second.s;
    if (type == "set") DoSet(c);
    else if (type == "enable") {
        auto o = c.find("on");
        if (o != c.end() && o->second.type == JsonValue::Bool) g_eng.SetEnabled(o->second.b);
        else Log("warn", "enable: needs on (bool)");
    } else if (type == "calibrate") {
        if (!g_eng.Status().wheelOpen) EmitCalibration(false, 0, "no-wheel");
        else {
            Log("info", "calibrating direction - hands off the wheel");
            g_eng.Calibrate();
            g_calibDeadline = GetTickCount64() + kCalibAnswerMs;
        }
    } else if (type == "testPulse") {
        if (g_set.dirSign == 0) Log("warn", "test pulse ignored: direction not calibrated");
        else if (!g_eng.Status().wheelOpen) Log("warn", "test pulse ignored: no wheel");
        else g_eng.TestPulse();
    } else if (type == "forgetCar") {
        g_eng.ResetAutoTune();
        Log("info", "auto-tune data for this car cleared");
    } else if (type == "record") {
        double secs = 30;
        auto s = c.find("seconds");
        if (s != c.end() && s->second.type == JsonValue::Num) secs = s->second.n;
        secs = std::min(600.0, std::max(1.0, secs));
        g_eng.Record(secs);
    } else if (type == "listWheels") {
        std::vector<WheelInfo> list;
        if (DeviceList::Get().List(list) != 0) EmitWheels(list);   // answer now from the last scan...
        else g_wheelsReply = true;                                  // ...or when the first scan finishes
        DeviceList::Get().Request();                                 // and look again (sent if it changed)
    } else if (type == "reconnect") {
        g_eng.Reconnect();
        g_vjoyCheckAt = 0;
    } else if (type == "quit") {
        RequestQuit(0, "quit command");
    } else {
        ErrLog("unknown command type '" + type + "' ignored");
    }
}

void DrainCommands() {
    for (;;) {
        JsonObject c;
        {
            std::lock_guard<std::mutex> g(g_cmdM);
            if (g_cmds.empty()) return;
            c = std::move(g_cmds.front()); g_cmds.pop_front();
        }
        if (g_quitting) return;
        HandleCommand(c);
    }
}

// ---------------------------------------------------------------------------
// 10 Hz tick
// ---------------------------------------------------------------------------
void Tick() {
    ULONGLONG now = GetTickCount64();

    // iRacing torque direction learned (or being relearned)
    int irs = g_tel.IrTorqueSign();
    if (irs != g_set.irTorqueSign) {
        g_set.irTorqueSign = irs;
        g_eng.SetSettings(g_set);
        SaveSettings(g_set); g_dirty = false;
        Log("info", irs ? "iRacing torque direction learned" : "iRacing torque direction looked wrong: learning it again");
        EmitSettings();
    }

    // calibration result: every code the engine can give ends in exactly one `calibration` event
    int r = g_eng.TakeCalibResult();
    if (r != 0) g_calibDeadline = 0;
    if (r == 1 || r == -1) {
        g_set.dirSign = r;
        g_eng.SetSettings(g_set);
        SaveSettings(g_set); g_dirty = false;
        EmitCalibration(true, r, nullptr);
        EmitSettings();
    } else if (r == 99) EmitCalibration(false, 0, "wheel-didnt-move");
    else if (r == 98) EmitCalibration(false, 0, "no-wheel");
    else if (r == 97) EmitCalibration(false, 0, "no-reading");
    else if (r != 0) EmitCalibration(false, 0, "failed");
    else if (g_calibDeadline && now >= g_calibDeadline) {
        g_calibDeadline = 0;
        g_eng.CancelCalibration();
        EngineStatus es = g_eng.Status();
        Log("warn", "calibration got no answer from the engine in 3 s (loop " + std::to_string((int)es.loopHz) + " Hz)");
        EmitCalibration(false, 0, "timeout");
    }

    // recording finished
    int rs = g_eng.RecordedSeq();
    if (rs != g_recSeen) {
        g_recSeen = rs;
        JsonWriter w;
        w.Begin().Str("type", "recorded").Str("path", g_eng.LastLog()).End();
        Emit(w);
    }

    // wheel list: reply to listWheels, or tell Apex when it changed
    uint64_t seq = DeviceList::Get().Seq();
    if (seq != g_wheelsSeq) {
        g_wheelsSeq = seq;
        std::vector<WheelInfo> list;
        DeviceList::Get().List(list);
        std::vector<std::wstring> keys;
        for (const auto& d : list) keys.push_back(d.guidStr + L"|" + d.name);
        if (g_wheelsReply || !g_wheelsEverSent || keys != g_wheelsSent) EmitWheels(list);
        g_wheelsReply = false;
    }

    EngineStatus e = g_eng.Status();
    if (e.wheelOpen != g_wheelOpenSeen || (e.wheelOpen && e.wheelName != g_wheelNameSeen)) {
        if (e.wheelOpen) Log("info", "wheel opened: " + WideToUtf8(e.wheelName));
        else if (g_wheelOpenSeen) Log("warn", "wheel closed");
        g_wheelOpenSeen = e.wheelOpen; g_wheelNameSeen = e.wheelName;
    }

    if (now >= g_vjoyCheckAt) { g_vjoyInstalled = VJoy::DllPresent(); g_vjoyCheckAt = now + 5000; }

    if (g_dirty && now >= g_saveDue) { SaveSettings(g_set); g_dirty = false; }

    EmitStatus();
}

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------
void HandleLine(std::string& line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    if (line.find_first_not_of(" \t") == std::string::npos) return;
    JsonObject c;
    if (!ParseFlatObject(line, c)) { ErrLog("malformed line ignored"); return; }
    {
        std::lock_guard<std::mutex> g(g_cmdM);
        if (g_cmds.size() > 1000) { ErrLog("command queue full, line dropped"); return; }
        g_cmds.push_back(std::move(c));
    }
    PostThreadMessageW(g_mainThread, WM_APP_CMD, 0, 0);
}

void StdinThread(HANDLE in) {
    const bool pipe = GetFileType(in) == FILE_TYPE_PIPE;
    std::string line;
    bool overflow = false;
    char buf[4096];
    for (;;) {
        DWORD n = 0;
        BOOL ok = ReadFile(in, buf, sizeof(buf), &n, nullptr);
        if (!ok) { RequestQuit(0, "stdin closed"); return; }
        if (n == 0) {
            if (pipe) continue;               // zero-byte write on a pipe; EOF on a pipe is an error above
            RequestQuit(0, "stdin EOF"); return;
        }
        for (DWORD i = 0; i < n; ++i) {
            char ch = buf[i];
            if (ch == '\n') {
                if (!overflow) HandleLine(line); else ErrLog("over-long line ignored");
                line.clear(); overflow = false;
            } else if (line.size() < 65536) line += ch;
            else overflow = true;
        }
    }
}

void TickerThread() {
    LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    const double freq = (double)f.QuadPart;
    double next = t.QuadPart / freq + 0.1;
    while (!g_quitting) {
        QueryPerformanceCounter(&t);
        double now = t.QuadPart / freq;
        if (now < next) { Sleep((DWORD)std::max(1.0, (next - now) * 1000.0)); continue; }
        if (!g_tickPending.exchange(true)) PostThreadMessageW(g_mainThread, WM_APP_TICK, 0, 0);
        next += 0.1;
        if (now - next > 1.0) next = now + 0.1;   // fell far behind (sleep/suspend): don't burst
    }
}

LRESULT CALLBACK HiddenWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CLOSE: RequestQuit(0, "window closed"); return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (w) RequestQuit(0, "session ending"); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

[[noreturn]] void Exit(int code) {
    g_out.Flush(500);
    g_err.Flush(200);
    // TerminateProcess, not ExitProcess: the device-list thread may be stuck inside EnumDevices,
    // and nothing here needs DLL shutdown (pipes flushed, ini files written, wheel released).
    TerminateProcess(GetCurrentProcess(), (UINT)code);
    ExitProcess((UINT)code);
}

} // namespace

void RunApex(HINSTANCE hi, const std::wstring& instanceTag) {
    g_mainThread = GetCurrentThreadId();
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);   // create this thread's message queue now

    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    g_err.Start(err, false);
    if (!out || out == INVALID_HANDLE_VALUE) Exit(2);    // nobody to talk to
    g_out.Start(out, true);

    // Same mutex as the standalone window: only one MyFFB drives the wheel. (--instance-tag is for
    // the test harness only; DirectInput's exclusive mode still keeps a second one off a real wheel.)
    std::wstring mutexName = L"MyFFB_SingleInstance";
    if (!instanceTag.empty()) mutexName += L"_" + instanceTag;
    HANDLE single = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        JsonWriter w;
        w.Begin().Str("type", "hello").Bool("ok", false).Int("protocol", 1).Str("version", MYFFB_VERSION).Str("error", "already-running").End();
        Emit(w);
        ErrLog("another MyFFB is already running");
        Exit(3);
    }

    bool migrated = false;
    const bool newUser = !LoadSettings(g_set, &migrated);
    if (newUser) { ApplyNewUserDefaults(g_set); SaveSettings(g_set); }

    WNDCLASSW wc{};
    wc.lpfnWndProc = HiddenWndProc; wc.hInstance = hi; wc.lpszClassName = L"MyFFBApex";
    RegisterClassW(&wc);
    // Hidden top-level window (never shown): DirectInput's SetCooperativeLevel needs one.
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"MyFFBApex", L"MyFFB (Apex)", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hi, nullptr);

    g_tel.SetIrTorqueSign(g_set.irTorqueSign);
    g_tel.Start();
    g_eng.SetSettings(g_set);
    g_eng.Start(g_hwnd, &g_tel);

    {
        JsonWriter w;
        w.Begin().Str("type", "hello").Bool("ok", true).Int("protocol", 1).Str("version", MYFFB_VERSION).Bool("newUser", newUser).End();
        Emit(w);
    }
    EmitSettings();
    ErrLog("settings: " + WideToUtf8(SettingsPath()));
    if (migrated) Log("info", "settings migrated to the new force-direction model (invert is now an extra flip)");
    if (!g_hwnd) Log("error", "could not create the hidden window; the wheel can't be opened");

    if (!in || in == INVALID_HANDLE_VALUE) RequestQuit(0, "no stdin");
    else std::thread(StdinThread, in).detach();
    std::thread(TickerThread).detach();

    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == nullptr) {
            if (msg.message == WM_APP_QUIT) break;
            if (msg.message == WM_APP_CMD) { DrainCommands(); continue; }
            if (msg.message == WM_APP_TICK) { g_tickPending = false; if (!g_quitting) Tick(); continue; }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Zero the force, stop the effects and release the wheel first; then the rest.
    g_eng.Stop();
    if (g_dirty) SaveSettings(g_set);
    g_tel.Stop();
    if (single) { ReleaseMutex(single); CloseHandle(single); }
    Exit(g_exitCode);
}
