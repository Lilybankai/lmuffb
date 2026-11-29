#pragma once
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <string>

// DirectInput wrapper for the physical wheelbase (MOZA R9).
// Owns: constant-force effect (main FFB signal) + damper condition effect.
class Wheel {
public:
    bool Open(HWND hwnd, const std::wstring& match); // exclusive, background
    void Close();
    bool IsOpen() const { return dev_ != nullptr; }
    const std::wstring& Name() const { return name_; }

    void SetForce(float f);        // -1..1 (DI nominal)
    void SetDamper(float coef);    // 0..1
    bool ReadSteering(long& x);    // -32768..32767
    void StopAll();
private:
    static BOOL CALLBACK EnumCb(const DIDEVICEINSTANCEW* inst, void* ctx);
    IDirectInput8W* di_ = nullptr;
    IDirectInputDevice8W* dev_ = nullptr;
    IDirectInputEffect* cf_ = nullptr;
    IDirectInputEffect* damper_ = nullptr;
    std::wstring name_, match_;
    GUID found_{};
    bool haveFound_ = false;
    long lastMag_ = 0x7fffffff, lastDamp_ = -1;
};
