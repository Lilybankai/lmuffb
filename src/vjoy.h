#pragma once
#include <windows.h>
#include <string>

// Minimal vJoy feeder. Loads vJoyInterface.dll at runtime so no SDK is needed to build.
class VJoy {
public:
    bool Open(int id);          // load DLL + acquire device
    void Close();
    bool IsOpen() const { return owned_; }
    void SetSteering(long x);   // x in -32768..32767
    std::wstring Status() const { return status_; }
    static bool DllPresent();   // vJoyInterface.dll found (file check only, nothing loaded)
private:
    HMODULE dll_ = nullptr;
    int id_ = 1;
    bool owned_ = false;
    std::wstring status_ = L"not started";
    using FnEnabled = BOOL(__cdecl*)();
    using FnStatus  = int(__cdecl*)(UINT);
    using FnAcquire = BOOL(__cdecl*)(UINT);
    using FnRelease = VOID(__cdecl*)(UINT);
    using FnSetAxis = BOOL(__cdecl*)(LONG, UINT, UINT);
    FnEnabled enabled_ = nullptr; FnStatus status_fn_ = nullptr;
    FnAcquire acquire_ = nullptr; FnRelease release_ = nullptr; FnSetAxis setAxis_ = nullptr;
};
