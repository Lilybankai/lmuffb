#include "wheel.h"
#include <algorithm>

BOOL CALLBACK Wheel::EnumCb(const DIDEVICEINSTANCEW* inst, void* ctx) {
    auto* self = (Wheel*)ctx;
    std::wstring n = inst->tszProductName;
    std::wstring nu = n, mu = self->match_;
    std::transform(nu.begin(), nu.end(), nu.begin(), ::towupper);
    std::transform(mu.begin(), mu.end(), mu.begin(), ::towupper);
    if (nu.find(L"VJOY") != std::wstring::npos) return DIENUM_CONTINUE; // never drive the virtual wheel
    if (mu.empty() || nu.find(mu) != std::wstring::npos) {
        self->found_ = inst->guidInstance;
        self->name_ = n;
        self->haveFound_ = true;
        return DIENUM_STOP;
    }
    return DIENUM_CONTINUE;
}

bool Wheel::Open(HWND hwnd, const std::wstring& match) {
    Close();
    match_ = match;
    if (FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&di_, nullptr)))
        return false;
    haveFound_ = false;
    di_->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumCb, this, DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK);
    if (!haveFound_) { Close(); return false; }

    if (FAILED(di_->CreateDevice(found_, &dev_, nullptr))) { Close(); return false; }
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
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED || hr == DIERR_NOTEXCLUSIVEACQUIRED) {
        dev_->Acquire(); cf_->Start(1, 0); lastMag_ = 0x7fffffff;
    }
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
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) { dev_->Acquire(); return false; }
    if (FAILED(hr)) return false;
    x = st.lX;
    return true;
}

void Wheel::StopAll() {
    if (cf_) { SetForce(0); cf_->Stop(); }
    if (damper_) damper_->Stop();
}

void Wheel::Close() {
    if (cf_) { cf_->Stop(); cf_->Release(); cf_ = nullptr; }
    if (damper_) { damper_->Stop(); damper_->Release(); damper_ = nullptr; }
    if (dev_) { dev_->Unacquire(); dev_->Release(); dev_ = nullptr; }
    if (di_) { di_->Release(); di_ = nullptr; }
}
