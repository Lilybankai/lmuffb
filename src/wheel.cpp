#include "wheel.h"
#include <algorithm>
#include <cwctype>
#include <thread>

static std::wstring Upper(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)towupper(c); });
    return s;
}

int PickWheel(const std::vector<WheelInfo>& list, const std::wstring& deviceGuid, const std::wstring& deviceMatch) {
    if (!deviceGuid.empty()) {
        std::wstring g = Upper(deviceGuid);
        for (size_t i = 0; i < list.size(); ++i) if (Upper(list[i].guidStr) == g) return (int)i;
        if (deviceMatch.empty()) return -1;   // the chosen wheel isn't attached: don't grab another one
    }
    std::wstring m = Upper(deviceMatch);
    for (size_t i = 0; i < list.size(); ++i)
        if (m.empty() || Upper(list[i].name).find(m) != std::wstring::npos) return (int)i;
    return -1;
}

// ---------------------------------------------------------------------------
// DeviceList
// ---------------------------------------------------------------------------
DeviceList& DeviceList::Get() {
    static DeviceList* inst = new DeviceList();   // deliberately leaked, see header
    return *inst;
}

DeviceList::DeviceList() {
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread(&DeviceList::Run, this).detach();
}

void DeviceList::Request() { req_ = true; SetEvent(wake_); }
void DeviceList::SetWanted(bool w) { if (w != wanted_.exchange(w) && w) SetEvent(wake_); }

uint64_t DeviceList::List(std::vector<WheelInfo>& out) {
    std::lock_guard<std::mutex> g(m_);
    out = list_;
    return seq_;
}

static BOOL CALLBACK EnumCb(const DIDEVICEINSTANCEW* inst, void* ctx) {
    auto* out = (std::vector<WheelInfo>*)ctx;
    WheelInfo w;
    w.name = inst->tszProductName;
    if (Upper(w.name).find(L"VJOY") != std::wstring::npos) return DIENUM_CONTINUE; // never drive the virtual wheel
    w.guid = inst->guidInstance;
    wchar_t g[64] = {};
    StringFromGUID2(w.guid, g, 64);
    w.guidStr = g;
    wchar_t p[64] = {};
    StringFromGUID2(inst->guidProduct, p, 64);
    w.productStr = p;
    out->push_back(w);
    return DIENUM_CONTINUE;
}

void DeviceList::Run() {
    IDirectInput8W* di = nullptr;
    ULONGLONG last = 0;
    for (;;) {
        WaitForSingleObject(wake_, 500);
        ULONGLONG now = GetTickCount64();
        bool due = req_.exchange(false) || (wanted_ && now - last >= 2000);
        if (!due) continue;
        if (!di && FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&di, nullptr))) {
            di = nullptr; last = now; continue;
        }
        busy_ = true;
        std::vector<WheelInfo> found;
        di->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumCb, &found, DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK);
        busy_ = false;
        {
            std::lock_guard<std::mutex> g(m_);
            list_.swap(found);
            ++seq_;
        }
        last = GetTickCount64();
    }
}

// ---------------------------------------------------------------------------
// Wheel
// ---------------------------------------------------------------------------
bool Wheel::Open(HWND hwnd, const WheelInfo& w) {
    WheelInfo keep = w;   // w may be info_ itself (Reopen)
    Close();
    info_ = keep; hwnd_ = hwnd; needKick_ = kickedForState_ = false;
    if (FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&di_, nullptr))) {
        di_ = nullptr; return false;
    }
    name_ = w.name; guidStr_ = w.guidStr;
    if (FAILED(di_->CreateDevice(info_.guid, &dev_, nullptr))) { Close(); return false; }
    dev_->SetDataFormat(&c_dfDIJoystick2);
    if (FAILED(dev_->SetCooperativeLevel(hwnd, DISCL_EXCLUSIVE | DISCL_BACKGROUND))) { Close(); return false; }

    DIPROPDWORD ac{};
    ac.diph.dwSize = sizeof(ac); ac.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    ac.diph.dwHow = DIPH_DEVICE; ac.dwData = DIPROPAUTOCENTER_OFF;
    dev_->SetProperty(DIPROP_AUTOCENTER, &ac.diph);

    DIPROPRANGE rg{};
    rg.diph.dwSize = sizeof(rg); rg.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    rg.diph.dwHow = DIPH_BYOFFSET; rg.diph.dwObj = DIJOFS_X;
    rg.lMin = -32768; rg.lMax = 32767;
    dev_->SetProperty(DIPROP_RANGE, &rg.diph);

    if (FAILED(dev_->Acquire())) { Close(); return false; }

    // Constant force on X axis. Same layout irFFB uses; works on Moza bases.
    DWORD axes[1] = { DIJOFS_X };
    LONG dir[1] = { 0 };
    DICONSTANTFORCE cf{ 0 };
    DIEFFECT e{};
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1; e.rgdwAxes = axes; e.rglDirection = dir;
    e.cbTypeSpecificParams = sizeof(cf); e.lpvTypeSpecificParams = &cf;
    if (FAILED(dev_->CreateEffect(GUID_ConstantForce, &e, &cf_, nullptr))) { Close(); return false; }
    cf_->Start(1, 0);

    DICONDITION cond{};
    cond.dwPositiveSaturation = cond.dwNegativeSaturation = DI_FFNOMINALMAX;
    DIEFFECT d = e;
    d.cbTypeSpecificParams = sizeof(cond); d.lpvTypeSpecificParams = &cond;
    if (SUCCEEDED(dev_->CreateEffect(GUID_Damper, &d, &damper_, nullptr))) damper_->Start(1, 0);

    lastMag_ = 0x7fffffff; lastDamp_ = -1;
    return true;
}

void Wheel::SetForce(float f) {
    if (!cf_) return;
    f = std::clamp(f, -1.f, 1.f);
    long mag = (long)(f * DI_FFNOMINALMAX);
    if (mag == lastMag_) return;
    lastMag_ = mag;
    DICONSTANTFORCE cf{ mag };
    DIEFFECT e{};
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.cbTypeSpecificParams = sizeof(cf); e.lpvTypeSpecificParams = &cf;
    HRESULT hr = cf_->SetParameters(&e, DIEP_TYPESPECIFICPARAMS | DIEP_NORESTART);
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED || hr == DIERR_NOTEXCLUSIVEACQUIRED) Reacquire();
    else if (FAILED(hr)) needKick_ = true;   // e.g. the device was reset under us: fixed by Watchdog
}

void Wheel::Kick() {
    dev_->SendForceFeedbackCommand(DISFFC_SETACTUATORSON);
    dev_->SendForceFeedbackCommand(DISFFC_CONTINUE);
    for (IDirectInputEffect* fx : { cf_, damper_ }) if (fx) { fx->Download(); fx->Start(1, 0); }
    lastMag_ = 0x7fffffff; lastDamp_ = -1;
    needKick_ = false;
    ++restarts_;
}

bool Wheel::Reopen() {
    if (!dev_) return false;
    WheelInfo w = info_; HWND h = hwnd_;
    int keep = restarts_;
    bool ok = Open(h, w);
    restarts_ = keep + 1;
    return ok;
}

void Wheel::Reacquire() {
    if (!dev_ || FAILED(dev_->Acquire())) return;   // still owned elsewhere: try again next tick
    if (cf_) cf_->Start(1, 0);
    if (damper_) damper_->Start(1, 0);
    lastMag_ = 0x7fffffff; lastDamp_ = -1;            // resend both values on the next tick
    ++restarts_;
}

int Wheel::Watchdog() {
    int n = 0;
    if (!dev_) return 0;
    DWORD st = 0;
    HRESULT hr = dev_->GetForceFeedbackState(&st);
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED || hr == DIERR_NOTEXCLUSIVEACQUIRED) { Reacquire(); return 0; }
    bool stateBad = SUCCEEDED(hr) && (st & (DIGFFS_PAUSED | DIGFFS_ACTUATORSOFF)) != 0;
    if (kickedForState_ && stateBad) ignoreState_ = true;   // kicking didn't clear it: don't loop
    kickedForState_ = false;
    if (needKick_ || (stateBad && !ignoreState_)) {
        kickedForState_ = stateBad;
        Kick();
        return 1;
    }
    for (IDirectInputEffect* fx : { cf_, damper_ }) {
        DWORD flags = 0;
        if (fx && SUCCEEDED(fx->GetEffectStatus(&flags)) && !(flags & DIEGES_PLAYING)) {
            if (SUCCEEDED(fx->Start(1, 0))) ++n;
        }
    }
    if (n) { lastMag_ = 0x7fffffff; lastDamp_ = -1; restarts_ += n; }
    return n;
}

void Wheel::SetDamper(float coef) {
    if (!damper_) return;
    long c = (long)(std::clamp(coef, 0.f, 1.f) * DI_FFNOMINALMAX);
    if (std::abs(c - lastDamp_) < 50) return; // avoid spamming the USB bus
    lastDamp_ = c;
    DICONDITION cond{};
    cond.lPositiveCoefficient = cond.lNegativeCoefficient = c;
    cond.dwPositiveSaturation = cond.dwNegativeSaturation = DI_FFNOMINALMAX;
    DIEFFECT e{};
    e.dwSize = sizeof(e);
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.cbTypeSpecificParams = sizeof(cond); e.lpvTypeSpecificParams = &cond;
    damper_->SetParameters(&e, DIEP_TYPESPECIFICPARAMS | DIEP_NORESTART);
}

bool Wheel::ReadSteering(long& x) {
    if (!dev_) return false;
    dev_->Poll();
    DIJOYSTATE2 st{};
    HRESULT hr = dev_->GetDeviceState(sizeof(st), &st);
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) { Reacquire(); return false; }
    if (FAILED(hr)) return false;
    x = st.lX;
    return true;
}

void Wheel::StopAll() {
    if (cf_) { SetForce(0); cf_->Stop(); }
    if (damper_) damper_->Stop();
}

void Wheel::Close() {
    // info_ / hwnd_ are kept so Reopen() can open the same wheel again.
    if (cf_) { cf_->Stop(); cf_->Release(); cf_ = nullptr; }
    if (damper_) { damper_->Stop(); damper_->Release(); damper_ = nullptr; }
    if (dev_) { dev_->Unacquire(); dev_->Release(); dev_ = nullptr; }
    if (di_) { di_->Release(); di_ = nullptr; }
}
