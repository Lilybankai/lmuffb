#include "vjoy.h"

static const UINT HID_USAGE_X = 0x30;

static const wchar_t* kDllPaths[] = {
    L"vJoyInterface.dll",
    L"C:\\Program Files\\vJoy\\x64\\vJoyInterface.dll",
    L"C:\\Program Files\\vJoy\\vJoyInterface.dll",
};

bool VJoy::DllPresent() {
    wchar_t found[MAX_PATH];
    if (SearchPathW(nullptr, kDllPaths[0], nullptr, MAX_PATH, found, nullptr)) return true;
    for (int i = 1; i < 3; ++i) if (GetFileAttributesW(kDllPaths[i]) != INVALID_FILE_ATTRIBUTES) return true;
    return false;
}

bool VJoy::Open(int id) {
    Close();
    id_ = id;
    if (!dll_) {
        for (auto p : kDllPaths) if ((dll_ = LoadLibraryW(p))) break;
        if (!dll_) { status_ = L"vJoy not installed (vJoyInterface.dll missing)"; return false; }
        enabled_   = (FnEnabled)GetProcAddress(dll_, "vJoyEnabled");
        status_fn_ = (FnStatus)GetProcAddress(dll_, "GetVJDStatus");
        acquire_   = (FnAcquire)GetProcAddress(dll_, "AcquireVJD");
        release_   = (FnRelease)GetProcAddress(dll_, "RelinquishVJD");
        setAxis_   = (FnSetAxis)GetProcAddress(dll_, "SetAxis");
        if (!enabled_ || !status_fn_ || !acquire_ || !release_ || !setAxis_) {
            status_ = L"vJoyInterface.dll is missing functions"; FreeLibrary(dll_); dll_ = nullptr; return false;
        }
    }
    if (!enabled_()) { status_ = L"vJoy driver not enabled"; return false; }
    int st = status_fn_(id_); // 0 own, 1 free, 2 busy, 3 missing
    if (st == 3) { status_ = L"vJoy device " + std::to_wstring(id_) + L" not configured (use 'Configure vJoy')"; return false; }
    if (st == 2) { status_ = L"vJoy device busy (another feeder owns it)"; return false; }
    if (st != 0 && !acquire_(id_)) { status_ = L"could not acquire vJoy device"; return false; }
    owned_ = true;
    status_ = L"vJoy " + std::to_wstring(id_) + L" active";
    SetSteering(0);
    return true;
}

void VJoy::SetSteering(long x) {
    if (!owned_) return;
    long v = (x + 32768) / 2 + 1; // vJoy axis range 1..0x8000
    if (v < 1) v = 1; if (v > 0x8000) v = 0x8000;
    setAxis_(v, id_, HID_USAGE_X);
}

void VJoy::Close() {
    if (owned_ && release_) release_(id_);
    owned_ = false;
}
