#pragma once
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// A force-feedback game controller as DirectInput enumerates it.
struct WheelInfo {
    std::wstring name;
    std::wstring guidStr;   // "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}" (instance GUID)
    std::wstring productStr; // product GUID, same format; first 8 hex digits are PID then VID (LMU stores this one)
    GUID guid{};
};

// Which device to drive: the one whose GUID is deviceGuid; otherwise (deviceGuid empty, or not
// attached and deviceMatch set) the first whose name contains deviceMatch (case-insensitive,
// empty matches any). A chosen GUID that isn't attached never falls back to "any wheel".
// Returns an index into list or -1.
int PickWheel(const std::vector<WheelInfo>& list, const std::wstring& deviceGuid, const std::wstring& deviceMatch);

// DirectInput device enumeration on its own thread. EnumDevices can block for ~10 s when a
// USB HID device doesn't answer (seen with a TONOR mic), so it must never run on the 1 kHz
// engine thread or a UI thread. Process-wide; never destroyed (its thread may still be stuck
// inside EnumDevices when the process exits).
class DeviceList {
public:
    static DeviceList& Get();
    void Request();                 // enumerate again as soon as possible
    void SetWanted(bool w);         // while true, re-enumerate every 2 s (no wheel open yet)
    uint64_t Seq() const { return seq_; }   // +1 after every finished enumeration (0 = none yet)
    uint64_t List(std::vector<WheelInfo>& out);
    bool Busy() const { return busy_; }
private:
    DeviceList();
    void Run();
    HANDLE wake_ = nullptr;
    std::mutex m_;
    std::vector<WheelInfo> list_;
    std::atomic<uint64_t> seq_{0};
    std::atomic<bool> req_{true}, wanted_{false}, busy_{false};
};

// DirectInput wrapper for the physical wheelbase (MOZA R9).
// Owns: constant-force effect (main FFB signal) + damper condition effect.
class Wheel {
public:
    bool Open(HWND hwnd, const WheelInfo& dev);   // exclusive, background; no enumeration
    void Close();
    bool IsOpen() const { return dev_ != nullptr; }
    const std::wstring& Name() const { return name_; }
    const std::wstring& GuidStr() const { return guidStr_; }

    void SetForce(float f);        // -1..1 (DI nominal)
    void SetDamper(float coef);    // 0..1
    bool ReadSteering(long& x);    // -32768..32767
    void StopAll();
    // Restarts an effect that is no longer playing (another app reset the device, the driver dropped
    // it). Call a couple of times a second. Returns how many effects it had to restart.
    int  Watchdog();
    int  Restarts() const { return restarts_; }
    // Close and open the same wheel again: fresh acquisition and newly created effects, which is
    // what restarting MyFFB did. LMU mutes, pauses and "restarts" force feedback on the wheel when
    // the driver leaves or rejoins the car and when its window regains focus, even with its own FFB
    // switched off for that wheel, and afterwards MyFFB's effects can stay silent while every call
    // still succeeds (2026-12-02, MOZA R12). Returns false (wheel left closed, to be reopened by
    // the normal retry) if the wheel can't be taken back yet.
    bool Reopen();
private:
    // SETACTUATORSON + CONTINUE, then download and start both effects again.
    void Kick();
    // Re-acquire after DIERR_INPUTLOST / NOTACQUIRED and restart both effects: losing the
    // acquisition stops every effect, and a later SetParameters(DIEP_NORESTART) succeeds on a
    // stopped effect without playing it. Before this, ReadSteering re-acquired WITHOUT restarting,
    // so the wheel went quiet until MyFFB was restarted (the "flick the switch off and on" bug).
    void Reacquire();
    IDirectInput8W* di_ = nullptr;
    IDirectInputDevice8W* dev_ = nullptr;
    IDirectInputEffect* cf_ = nullptr;
    IDirectInputEffect* damper_ = nullptr;
    std::wstring name_, guidStr_;
    long lastMag_ = 0x7fffffff, lastDamp_ = -1;
    int restarts_ = 0;
    WheelInfo info_{};
    HWND hwnd_ = nullptr;
    bool needKick_ = false;        // an effect call failed in a way re-acquiring doesn't cover
    bool kickedForState_ = false;  // last Watchdog kicked because the device said paused/actuators off
    bool ignoreState_ = false;     // ...and the flag was still set afterwards: this driver misreports it
};
