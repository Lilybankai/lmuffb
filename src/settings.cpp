#include "settings.h"
#include "direction.h"
#include <windows.h>
#include <cmath>
#include <cwchar>

static const wchar_t* SEC = L"MyFFB";
static std::wstring g_dir;

static std::wstring WithSlash(std::wstring d) {
    if (!d.empty() && d.back() != L'\\' && d.back() != L'/') d += L'\\';
    return d;
}
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void MakeDirs(const std::wstring& dir) {
    // CreateDirectory one level at a time ("C:\a\b\c\").
    std::wstring d = WithSlash(dir);
    for (size_t i = 0; i < d.size(); ++i) {
        if ((d[i] == L'\\' || d[i] == L'/') && i > 0 && d[i - 1] != L':' && !(i == 1 && d[0] == L'\\')) {
            std::wstring part = d.substr(0, i);
            if (!Exists(part)) CreateDirectoryW(part.c_str(), nullptr);
        }
    }
}

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    return p.substr(0, p.find_last_of(L"\\/") + 1);
}

std::wstring DefaultSettingsDir() {
    wchar_t b[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", b, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ExeDir();   // no profile: fall back to the old place
    return WithSlash(b) + L"MyFFB\\";
}

void SetSettingsDir(const std::wstring& dir) {
    g_dir = WithSlash(dir);
    MakeDirs(g_dir);
}
const std::wstring& SettingsDir() {
    if (g_dir.empty()) g_dir = ExeDir();
    return g_dir;
}

bool CopyLegacySettings(const std::wstring& dir) {
    std::wstring src = ExeDir(), dst = WithSlash(dir);
    if (_wcsicmp(src.c_str(), dst.c_str()) == 0) return false;
    if (Exists(dst + L"myffb.ini")) return false;   // already moved over (or a user of the new location)
    MakeDirs(dst);
    bool copied = Exists(src + L"myffb.ini") && CopyFileW((src + L"myffb.ini").c_str(), (dst + L"myffb.ini").c_str(), TRUE);
    if (Exists(src + L"autotune.ini")) CopyFileW((src + L"autotune.ini").c_str(), (dst + L"autotune.ini").c_str(), TRUE);
    if (Exists(src + L"logs")) {
        CreateDirectoryW((dst + L"logs").c_str(), nullptr);
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((src + L"logs\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                CopyFileW((src + L"logs\\" + fd.cFileName).c_str(), (dst + L"logs\\" + fd.cFileName).c_str(), TRUE);
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
    }
    return copied;
}

std::wstring SettingsPath() { return SettingsDir() + L"myffb.ini"; }

static float RdF(const std::wstring& f, const wchar_t* k, float def) {
    wchar_t b[64];
    GetPrivateProfileStringW(SEC, k, L"", b, 64, f.c_str());
    if (!b[0]) return def;
    return (float)_wtof(b);
}
static int RdSign(const std::wstring& f, const wchar_t* k, int def) {
    int v = (int)lroundf(RdF(f, k, (float)def));
    return v > 0 ? 1 : (v < 0 ? -1 : 0);
}
static void WrF(const std::wstring& f, const wchar_t* k, float v) {
    wchar_t b[64];
    swprintf(b, 64, L"%.4f", v);
    WritePrivateProfileStringW(SEC, k, b, f.c_str());
}
// A new ini starts with a UTF-16 BOM so the Profile API stores device names in Unicode.
static void CreateUnicodeIni(const std::wstring& f) {
    if (Exists(f)) return;
    MakeDirs(f.substr(0, f.find_last_of(L"\\/") + 1));
    HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const unsigned char bom[2] = { 0xFF, 0xFE };
    DWORD w = 0; WriteFile(h, bom, 2, &w, nullptr);
    CloseHandle(h);
}

void ApplyNewUserDefaults(Settings& s) {
    s.masterLimit = 0.30f;
    s.dirSign = 0;
    s.deviceMatch.clear();
    s.deviceGuid.clear();
    s.invert = false;
    s.baseRotation = 900.f;
}

bool LoadSettings(Settings& s, bool* migrated) {
    if (migrated) *migrated = false;
    auto f = SettingsPath();
    if (!Exists(f)) return false;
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
    s.irTorqueSign   = RdSign(f, L"irTorqueSign", s.irTorqueSign);
    s.irLead         = RdF(f, L"irLead", s.irLead);
    s.irDetail       = RdF(f, L"irDetail", s.irDetail);
    s.lmuSpikeLimiter= RdF(f, L"lmuSpikeLimiter", s.lmuSpikeLimiter);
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
    s.vjoyId         = (int)lroundf(RdF(f, L"vjoyId", (float)s.vjoyId));
    s.autoRotation   = RdF(f, L"autoRotation", s.autoRotation ? 1.f : 0.f) > 0.5f;
    s.baseRotation   = RdF(f, L"baseRotation", s.baseRotation);
    s.rotGT          = RdF(f, L"rotGT", s.rotGT);
    s.rotProto       = RdF(f, L"rotProto", s.rotProto);
    s.softLock       = RdF(f, L"softLock", s.softLock);
    s.dirSign        = RdSign(f, L"dirSign", s.dirSign);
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
    wchar_t b[256];
    GetPrivateProfileStringW(SEC, L"deviceMatch", s.deviceMatch.c_str(), b, 256, f.c_str());
    s.deviceMatch = b;
    GetPrivateProfileStringW(SEC, L"deviceGuid", s.deviceGuid.c_str(), b, 256, f.c_str());
    s.deviceGuid = b;
    // Legacy direction model (no dirModel key): LMU used `invert` alone, iRacing `dirSign` alone.
    // Now both use dirSign with invert as an extra flip; this keeps LMU's force identical.
    if ((int)lroundf(RdF(f, L"dirModel", 0.f)) < 2) {
        s.invert = MigrateInvert(s.invert, s.dirSign);
        WrF(f, L"invert", s.invert ? 1.f : 0.f);
        WrF(f, L"dirModel", 2.f);
        if (migrated) *migrated = true;
    }
    return true;
}

void SaveIrTorqueSign(int sign) {
    auto f = SettingsPath();
    CreateUnicodeIni(f);
    WrF(f, L"irTorqueSign", (float)sign);
    WrF(f, L"dirModel", 2.f);
}

void SaveSettings(const Settings& s) {
    auto f = SettingsPath();
    CreateUnicodeIni(f);
    WrF(f, L"dirModel", 2.f);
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
    WrF(f, L"irLead", s.irLead);
    WrF(f, L"irDetail", s.irDetail);
    WrF(f, L"lmuSpikeLimiter", s.lmuSpikeLimiter);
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
    WritePrivateProfileStringW(SEC, L"deviceGuid", s.deviceGuid.c_str(), f.c_str());
}
