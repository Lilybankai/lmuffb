#include "settings.h"
#include <windows.h>
#include <cwchar>

static const wchar_t* SEC = L"MyFFB";

std::wstring SettingsPath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    p = p.substr(0, p.find_last_of(L"\\/") + 1);
    return p + L"myffb.ini";
}

static float RdF(const std::wstring& f, const wchar_t* k, float def) {
    wchar_t b[64];
    GetPrivateProfileStringW(SEC, k, L"", b, 64, f.c_str());
    if (!b[0]) return def;
    return (float)_wtof(b);
}
static void WrF(const std::wstring& f, const wchar_t* k, float v) {
    wchar_t b[64];
    swprintf(b, 64, L"%.4f", v);
    WritePrivateProfileStringW(SEC, k, b, f.c_str());
}

bool LoadSettings(Settings& s) {
    auto f = SettingsPath();
    if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    s.ffbGain        = RdF(f, L"ffbGain", s.ffbGain);
    s.dynamicDamping = RdF(f, L"dynamicDamping", s.dynamicDamping);
    s.minimumDamper  = RdF(f, L"minimumDamper", s.minimumDamper);
    s.damperGain     = RdF(f, L"damperGain", s.damperGain);
    s.steeringLock   = RdF(f, L"steeringLock", s.steeringLock);
    s.curbs          = RdF(f, L"curbs", s.curbs);
    s.road           = RdF(f, L"road", s.road);
    s.slips          = RdF(f, L"slips", s.slips);
    s.abs            = RdF(f, L"abs", s.abs);
    s.audio          = RdF(f, L"audio", s.audio);
    s.refTorqueNm    = RdF(f, L"refTorqueNm", s.refTorqueNm);
    s.refTorqueIrNm  = RdF(f, L"refTorqueIrNm", s.refTorqueIrNm);
    s.irTorqueSign   = (int)RdF(f, L"irTorqueSign", (float)s.irTorqueSign);
    s.smoothingMs    = RdF(f, L"smoothingMs", s.smoothingMs);
    s.centerBoost    = RdF(f, L"centerBoost", s.centerBoost);
    s.prediction     = RdF(f, L"prediction", s.prediction);
    s.hsDamping      = RdF(f, L"hsDamping", s.hsDamping);
    s.lowSpeedDamping= RdF(f, L"lowSpeedDamping", s.lowSpeedDamping);
    s.parkingForce   = RdF(f, L"parkingForce", s.parkingForce);
    s.useGameFfb     = RdF(f, L"useGameFfb", s.useGameFfb ? 1.f : 0.f) > 0.5f;
    s.invert         = RdF(f, L"invert", s.invert ? 1.f : 0.f) > 0.5f;
    s.masterLimit    = RdF(f, L"masterLimit", s.masterLimit);
    s.vjoyPassthrough= RdF(f, L"vjoyPassthrough", s.vjoyPassthrough ? 1.f : 0.f) > 0.5f;
    s.vjoyId         = (int)RdF(f, L"vjoyId", (float)s.vjoyId);
    s.autoRotation   = RdF(f, L"autoRotation", s.autoRotation ? 1.f : 0.f) > 0.5f;
    s.baseRotation   = RdF(f, L"baseRotation", s.baseRotation);
    s.rotGT          = RdF(f, L"rotGT", s.rotGT);
    s.rotProto       = RdF(f, L"rotProto", s.rotProto);
    s.softLock       = RdF(f, L"softLock", s.softLock);
    s.dirSign        = (int)RdF(f, L"dirSign", (float)s.dirSign);
    s.oversteerCue   = RdF(f, L"oversteerCue", s.oversteerCue);
    s.understeer     = RdF(f, L"understeer", s.understeer);
    s.lockups        = RdF(f, L"lockups", s.lockups);
    s.wheelspin      = RdF(f, L"wheelspin", s.wheelspin);
    s.surfaceFx      = RdF(f, L"surfaceFx", s.surfaceFx);
    s.impacts        = RdF(f, L"impacts", s.impacts);
    s.autoStrength   = RdF(f, L"autoStrength", s.autoStrength ? 1.f : 0.f) > 0.5f;
    s.wobbleGuard    = RdF(f, L"wobbleGuard", s.wobbleGuard ? 1.f : 0.f) > 0.5f;
    s.autoUndersteer = RdF(f, L"autoUndersteer", s.autoUndersteer ? 1.f : 0.f) > 0.5f;
    s.autoOversteer  = RdF(f, L"autoOversteer", s.autoOversteer ? 1.f : 0.f) > 0.5f;
    wchar_t b[128];
    GetPrivateProfileStringW(SEC, L"deviceMatch", s.deviceMatch.c_str(), b, 128, f.c_str());
    s.deviceMatch = b;
    return true;
}

void SaveIrTorqueSign(int sign) { WrF(SettingsPath(), L"irTorqueSign", (float)sign); }

void SaveSettings(const Settings& s) {
    auto f = SettingsPath();
    WrF(f, L"ffbGain", s.ffbGain);
    WrF(f, L"dynamicDamping", s.dynamicDamping);
    WrF(f, L"minimumDamper", s.minimumDamper);
    WrF(f, L"damperGain", s.damperGain);
    WrF(f, L"steeringLock", s.steeringLock);
    WrF(f, L"curbs", s.curbs);
    WrF(f, L"road", s.road);
    WrF(f, L"slips", s.slips);
    WrF(f, L"abs", s.abs);
    WrF(f, L"audio", s.audio);
    WrF(f, L"refTorqueNm", s.refTorqueNm);
    WrF(f, L"refTorqueIrNm", s.refTorqueIrNm);
    WrF(f, L"irTorqueSign", (float)s.irTorqueSign);
    WrF(f, L"smoothingMs", s.smoothingMs);
    WrF(f, L"centerBoost", s.centerBoost);
    WrF(f, L"prediction", s.prediction);
    WrF(f, L"hsDamping", s.hsDamping);
    WrF(f, L"lowSpeedDamping", s.lowSpeedDamping);
    WrF(f, L"parkingForce", s.parkingForce);
    WrF(f, L"useGameFfb", s.useGameFfb ? 1.f : 0.f);
    WrF(f, L"invert", s.invert ? 1.f : 0.f);
    WrF(f, L"masterLimit", s.masterLimit);
    WrF(f, L"vjoyPassthrough", s.vjoyPassthrough ? 1.f : 0.f);
    WrF(f, L"vjoyId", (float)s.vjoyId);
    WrF(f, L"autoRotation", s.autoRotation ? 1.f : 0.f);
    WrF(f, L"baseRotation", s.baseRotation);
    WrF(f, L"rotGT", s.rotGT);
    WrF(f, L"rotProto", s.rotProto);
    WrF(f, L"softLock", s.softLock);
    WrF(f, L"dirSign", (float)s.dirSign);
    WrF(f, L"oversteerCue", s.oversteerCue);
    WrF(f, L"understeer", s.understeer);
    WrF(f, L"lockups", s.lockups);
    WrF(f, L"wheelspin", s.wheelspin);
    WrF(f, L"surfaceFx", s.surfaceFx);
    WrF(f, L"impacts", s.impacts);
    WrF(f, L"autoStrength", s.autoStrength ? 1.f : 0.f);
    WrF(f, L"wobbleGuard", s.wobbleGuard ? 1.f : 0.f);
    WrF(f, L"autoUndersteer", s.autoUndersteer ? 1.f : 0.f);
    WrF(f, L"autoOversteer", s.autoOversteer ? 1.f : 0.f);
    WritePrivateProfileStringW(SEC, L"deviceMatch", s.deviceMatch.c_str(), f.c_str());
}
