#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include "settings.h"
#include "telemetry.h"
#include "wheel.h"
#include "vjoy.h"
#include "realfeel.h"
#include "autotune.h"

struct EngineStatus {
    bool   wheelOpen = false;
    bool   vjoyOpen = false;
    bool   active = false;      // forces currently being sent (on track, fresh data)
    float  output = 0;          // final -1..1 sent to wheel
    float  baseNorm = 0;        // base torque after /refTorque (before gain)
    float  baseNm = 0;          // raw source torque
    float  clipPct = 0;         // % of last second at the limit
    float  damper = 0;          // damper coefficient 0..1
    float  road = 0, curb = 0, slip = 0, abs = 0, audio = 0;
    float  loopHz = 0;
    float  dataAgeMs = 0;
    int    fxRestarts = 0;          // effects restarted after the wheel was lost or reset (diagnostic)
    float  steerDeg = 0;        // physical wheel angle (deg, + = right)
    float  rotation = 0;        // active lock-to-lock rotation
    float  softLock = 0;        // bump-stop force
    int    vehClass = 255;
    RealFeelOut rf;
    AutoTuneStatus at;
    std::wstring wheelName, wheelGuid, vjoyStatus, reason;
};

class Engine {
public:
    void Start(HWND hwnd, Telemetry* tel);
    void Stop();
    void SetSettings(const Settings& s);
    Settings GetSettings();
    EngineStatus Status();
    void SetEnabled(bool e) { enabled_ = e; }
    bool Enabled() const { return enabled_; }
    void TestPulse() { pulse_ = true; }       // refused by the engine while dirSign == 0
    void Reconnect() { reconnect_ = true; }
    void Calibrate() { calibCancel_ = false; calib_ = true; }
    // Abandon a running calibration without a result (the caller has already reported one).
    void CancelCalibration() { calibCancel_ = true; }
    bool Calibrating() const { return calibrating_; }
    void Record(double seconds) { recordReq_ = seconds; }
    void ResetAutoTune() { resetAt_ = true; }   // forget what was learned for the current car
    double RecordingLeft() const { return recordLeft_; }
    std::wstring LastLog() { std::lock_guard<std::mutex> g(stm_); return lastLog_; }
    // Result of the last calibration: +1 / -1 = success, 99 = failed (wheel didn't move), 98 = no wheel,
    // 97 = the wheel couldn't be read during the push, 0 = none pending. See CalibVerdict (direction.h).
    int TakeCalibResult() { return calibResult_.exchange(0); }
    // +1 every time a recording file is closed (its path is LastLog()).
    int RecordedSeq() const { return recSeq_; }
private:
    void Run();
    HWND hwnd_ = nullptr;
    Telemetry* tel_ = nullptr;
    std::thread th_;
    std::atomic<bool> run_{false}, enabled_{true}, pulse_{false}, reconnect_{true}, calib_{false};
    std::atomic<int> calibResult_{0}, recSeq_{0};
    std::atomic<bool> resetAt_{false}, calibCancel_{false}, calibrating_{false};
    std::atomic<double> recordReq_{0}, recordLeft_{0};
    std::wstring lastLog_;
    std::mutex sm_, stm_;
    Settings set_;
    EngineStatus st_;
};
