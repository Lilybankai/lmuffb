#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <cstdio>
#include "settings.h"
#include "telemetry.h"
#include "engine.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

enum { ID_TIMER = 1, ID_SAVE = 100, ID_RESET, ID_PULSE, ID_RECONNECT, ID_ENABLE, ID_INVERT, ID_GAMEFFB, ID_VJOY, ID_MATCH, ID_AUTOROT, ID_CALIB, ID_RECORD,
       ID_AT_STRENGTH, ID_AT_WOBBLE, ID_AT_US, ID_AT_OS, ID_AT_RESET, ID_SLIDER0 = 200 };

struct SliderDef { const wchar_t* label; float Settings::* field; float lo, hi, step; const wchar_t* fmt; float disp; };
static const SliderDef kSliders[] = {
    // --- AC EVO: Controls ---
    { L"FFB Gain",              &Settings::ffbGain,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Dynamic Damping",       &Settings::dynamicDamping, 0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Minimum Damper",        &Settings::minimumDamper,  0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Damper Gain",           &Settings::damperGain,     0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- AC EVO: FFB Enhancements ---
    { L"Curbs Effects",         &Settings::curbs,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Road Effects",          &Settings::road,           0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Tyre Slips Effects",    &Settings::slips,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"ABS Effects",           &Settings::abs,            0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Audio-based FFB",       &Settings::audio,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    // --- Game bridge ---
    { L"LMU torque reference",  &Settings::refTorqueNm,    3.f, 60.f, 0.5f,  L"%.1f Nm", 1.f },
    { L"iRacing torque reference", &Settings::refTorqueIrNm, 3.f, 60.f, 0.5f, L"%.1f Nm", 1.f },
    { L"Extra smoothing",       &Settings::smoothingMs,    0.f, 30.f, 0.5f,  L"%.1f ms", 1.f },
    { L"Center boost",          &Settings::centerBoost,    0.f, 0.3f, 0.01f, L"%.0f%%", 100.f },
    { L"Signal prediction",     &Settings::prediction,     0.f, 1.f,  0.05f, L"%.0f%%", 100.f },
    { L"High-speed stability",  &Settings::hsDamping,      0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Low-speed damping",     &Settings::lowSpeedDamping,0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Parking force",         &Settings::parkingForce,   0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Output limit (safety)", &Settings::masterLimit,    0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- Rotation per car class ---
    { L"Pit House rotation",    &Settings::baseRotation, 180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"GT3 / GTE rotation",    &Settings::rotGT,        180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"Hypercar / LMP rotation", &Settings::rotProto,   180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"Bump stop strength",    &Settings::softLock,       0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- Real-car feel (right column) ---
    { L"Oversteer cue",         &Settings::oversteerCue,   0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Understeer drop-off",   &Settings::understeer,     0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Lock-ups",              &Settings::lockups,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Wheelspin",             &Settings::wheelspin,      0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Surface texture",       &Settings::surfaceFx,      0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Impacts",               &Settings::impacts,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
};
static const int kNum = sizeof(kSliders) / sizeof(kSliders[0]);
static const int kRightCol = 22; // sliders from this index go in the right column

static Settings g_set;
static Telemetry g_tel;
static Engine g_eng;
static HWND g_tb[kNum], g_val[kNum], g_status, g_match, g_chk[5], g_at[4];
static HFONT g_font, g_mono, g_bold;
static std::wstring g_calibMsg;

static const wchar_t* ClassName(int c) {
    switch (c) {
    case 0: return L"Hypercar"; case 2: return L"LMP2 (ELMS)"; case 3: return L"LMP2"; case 4: return L"LMP3";
    case 5: return L"GTE"; case 6: return L"GT3"; case 8: return L"Pace car"; default: return L"unknown";
    }
}

static int ToPos(const SliderDef& d, float v) { return (int)((v - d.lo) / d.step + 0.5f); }
static float FromPos(const SliderDef& d, int p) { return d.lo + p * d.step; }

static void ShowValue(int i) {
    wchar_t b[32];
    swprintf(b, 32, kSliders[i].fmt, g_set.*(kSliders[i].field) * kSliders[i].disp);
    SetWindowTextW(g_val[i], b);
}

static void SyncControls() {
    for (int i = 0; i < kNum; ++i) {
        SendMessageW(g_tb[i], TBM_SETPOS, TRUE, ToPos(kSliders[i], g_set.*(kSliders[i].field)));
        ShowValue(i);
    }
    SendMessageW(g_chk[1], BM_SETCHECK, g_set.invert ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk[2], BM_SETCHECK, g_set.useGameFfb ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk[3], BM_SETCHECK, g_set.vjoyPassthrough ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chk[4], BM_SETCHECK, g_set.autoRotation ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_at[0], BM_SETCHECK, g_set.autoStrength ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_at[1], BM_SETCHECK, g_set.wobbleGuard ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_at[2], BM_SETCHECK, g_set.autoUndersteer ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_at[3], BM_SETCHECK, g_set.autoOversteer ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(g_match, g_set.deviceMatch.c_str());
}

static HWND Mk(HWND p, const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
    HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, p, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

static std::wstring Bar(float v) {
    const int half = 20;
    int n = (int)(fabsf(v) * half + 0.5f); if (n > half) n = half;
    std::wstring s(half * 2 + 1, L' ');
    s[half] = L'|';
    for (int i = 1; i <= n; ++i) s[v < 0 ? half - i : half + i] = L'#';
    return L"[" + s + L"]";
}

static void UpdateStatus() {
    TelemSnap t = g_tel.Get();
    EngineStatus e = g_eng.Status();
    wchar_t recBuf[400];
    double left = g_eng.RecordingLeft();
    std::wstring last = g_eng.LastLog();
    if (left > 0) swprintf(recBuf, 400, L"%.0f s left...", left);
    else if (!last.empty()) swprintf(recBuf, 400, L"saved %s", last.substr(last.find_last_of(L"\\") + 1).c_str());
    else swprintf(recBuf, 400, L"-");
    const bool ir = t.sim == Sim::IRacing;
    wchar_t learnBuf[96];
    if (ir) swprintf(learnBuf, 96, L"n/a on iRacing (no tyre slip data)");
    else if (e.rf.slipDirLearned) swprintf(learnBuf, 96, L"learned - oversteer cue active");
    else swprintf(learnBuf, 96, L"learning %.0f%% (drive some corners)", e.rf.learnProgress * 100.f);
    wchar_t atRef[96], atUs[32], atOs[32];
    if (!g_set.autoStrength) swprintf(atRef, 96, L"off (manual %.1f Nm)", g_set.refTorqueNm);
    else if (e.at.refLearned) swprintf(atRef, 96, L"%.1f Nm  (car peak %.0f Nm)", e.at.refNm, e.at.p98Nm);
    else swprintf(atRef, 96, L"learning %d%%  (using %.1f Nm)", std::min(100, e.at.refSamples * 100 / 2000), ir ? g_set.refTorqueIrNm : g_set.refTorqueNm);
    wchar_t gameBuf[160], classBuf[200];
    if (!g_tel.Connected()) swprintf(gameBuf, 160, L"waiting for LMU or iRacing...");
    else if (ir) swprintf(gameBuf, 160, L"iRacing   torque %s, %s, %s",
        t.hasTorqueST ? L"360 Hz" : L"60 Hz only", t.hasShocks ? L"road from shocks" : L"no road data", t.hasSurface ? L"surface" : L"no surface");
    else swprintf(gameBuf, 160, L"Le Mans Ultimate");
    std::wstring signTxt = t.torqueSignKnown ? L"learned" : std::to_wstring((int)(t.signLearn * 100)) + L"% learned - drive some corners";
    if (ir) swprintf(classBuf, 200, L"%S  ->  car lock %.0f deg  (iRacing wheel %+.0f deg)\r\nTorque direction  : %s",
        t.carClass[0] ? t.carClass : "-", t.carLockDeg, t.gameSteerDeg, signTxt.c_str());
    else swprintf(classBuf, 200, L"%s  ->  rotation %.0f deg", ClassName(e.vehClass), e.rotation);
    swprintf(atUs, 32, e.at.usLearned ? L"%.1fdeg" : L"%.1f?", e.at.usOnsetDeg);
    swprintf(atOs, 32, e.at.osLearned ? L"%.1fdeg" : L"%.1f?", e.at.osDeadbandDeg);
    wchar_t b[3072];
    swprintf(b, 3072,
        L"Game              : %s\r\n"
        L"Telemetry rate    : %.0f Hz   (%s %.0f Hz)\r\n"
        L"In car            : %s   (location %d, data age %.0f ms)\r\n"
        L"FFB STATE         : %s\r\n"
        L"Car               : %S\r\n"
        L"Speed             : %.0f km/h   Gear %d   RPM %.0f\r\n"
        L"\r\n"
        L"Car class         : %s\r\n"
        L"Wheel angle       : %+6.1f deg   bump stop %+.2f\r\n"
        L"Force direction   : %s\r\n"
        L"\r\n"
        L"Wheel             : %s\r\n"
        L"vJoy              : %s\r\n"
        L"FFB loop          : %.0f Hz   %s\r\n"
        L"\r\n"
        L"Shaft torque      : %+7.2f Nm  (game FFB %+.3f)\r\n"
        L"Base (pre-gain)   : %+6.3f %s\r\n"
        L"Road  %+.3f  Curb %+.3f  Slip %+.3f\r\n"
        L"ABS   %+.3f  Audio %+.3f\r\n"
        L"Damper coef       : %.3f\r\n"
        L"Surface %-8s  slip angle F %4.1f  R %4.1f deg\r\n"
        L"Over %.2f Under %.2f Lock %.2f Spin %.2f Hit %+.2f\r\n"
        L"Slide direction   : %s\r\n"
        L"Auto strength : %s\r\n"
        L"Auto US %s  OS %s  wobble +%.2f (%d)\r\n"
        L"\r\n"
        L"OUTPUT            : %+6.3f\r\n%s\r\n"
        L"Clipping          : %.1f%%  %s\r\n"
        L"\r\n"
        L"Recording         : %s",
        gameBuf,
        g_tel.TelemHz(), ir ? L"steering torque" : L"game FFB value", g_tel.FfbHz(),
        t.onTrack ? L"yes" : L"no", t.optionsLocation, e.dataAgeMs,
        e.reason.c_str(),
        t.car[0] ? t.car : "-",
        t.speedMs * 3.6, t.gear, t.rpm,
        classBuf,
        e.steerDeg, e.softLock,
        g_calibMsg.empty() ? (g_set.dirSign == 0 ? L"NOT CALIBRATED - click 'Calibrate direction'" : L"calibrated") : g_calibMsg.c_str(),
        e.wheelName.c_str(), e.vjoyStatus.c_str(),
        e.loopHz, !g_eng.Enabled() ? L"(DISABLED)" : (e.active ? L"(ACTIVE)" : L"(idle - forces off)"),
        t.shaftTorqueNm, t.gameFfbTorque,
        e.baseNorm, fabsf(e.baseNorm) > 1.f ? L"<- above reference, raise torque ref" : L"",
        e.road, e.curb, e.slip, e.abs, e.audio,
        e.damper,
        e.rf.surfaceName, e.rf.frontSlipDeg, e.rf.rearSlipDeg,
        e.rf.oversteer, e.rf.understeer, e.rf.lock, e.rf.spin, e.rf.impact,
        learnBuf,
        atRef, atUs, atOs, e.at.wobbleBoost, e.at.wobbleEvents,
        e.output, Bar(e.output).c_str(),
        e.clipPct, e.clipPct > 5.f ? L"<- too high: lower gain or raise torque ref" : L"",
        recBuf);
    SetWindowTextW(g_status, b);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_bold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_mono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        int y = 10;
        const wchar_t* headers[] = { L"AC EVO  -  Controls", L"AC EVO  -  FFB Enhancements", L"Game bridge", L"Rotation per car class" };
        int hdrAt[] = { 0, 4, 9, 18 };
        int hi = 0;
        int yLeft = 0, x0 = 0;
        for (int i = 0; i < kNum; ++i) {
            if (i == kRightCol) {
                yLeft = y; y = 600; x0 = 530;
                Mk(h, L"STATIC", L"Real-car feel", 0, x0 + 14, y + 4, 400, 20, -1, g_bold); y += 28;
            }
            if (hi < 4 && hdrAt[hi] == i) { Mk(h, L"STATIC", headers[hi], 0, 14, y + 4, 400, 20, -1, g_bold); y += 28; ++hi; }
            const auto& d = kSliders[i];
            Mk(h, L"STATIC", d.label, SS_RIGHT, x0 + 10, y + 4, 160, 20, -1, g_font);
            g_tb[i] = Mk(h, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, x0 + 175, y, 250, 28, ID_SLIDER0 + i, g_font);
            SendMessageW(g_tb[i], TBM_SETRANGE, TRUE, MAKELPARAM(0, ToPos(d, d.hi)));
            g_val[i] = Mk(h, L"STATIC", L"", 0, x0 + 430, y + 4, 80, 20, -1, g_font);
            y += 32;
        }
        // Auto-tune section, right column under Real-car feel
        {
            int ya = y + 6;
            Mk(h, L"STATIC", L"Auto-tune (learned per car)", 0, x0 + 14, ya + 4, 400, 20, -1, g_bold); ya += 28;
            g_at[0] = Mk(h, L"BUTTON", L"Auto strength", BS_AUTOCHECKBOX, x0 + 24, ya, 200, 22, ID_AT_STRENGTH, g_font);
            g_at[1] = Mk(h, L"BUTTON", L"Wobble guard", BS_AUTOCHECKBOX, x0 + 250, ya, 200, 22, ID_AT_WOBBLE, g_font); ya += 26;
            g_at[2] = Mk(h, L"BUTTON", L"Understeer onset", BS_AUTOCHECKBOX, x0 + 24, ya, 200, 22, ID_AT_US, g_font);
            g_at[3] = Mk(h, L"BUTTON", L"Oversteer threshold", BS_AUTOCHECKBOX, x0 + 250, ya, 200, 22, ID_AT_OS, g_font); ya += 30;
            Mk(h, L"BUTTON", L"Forget this car", BS_PUSHBUTTON, x0 + 24, ya, 160, 27, ID_AT_RESET, g_font);
        }
        if (yLeft) y = yLeft;
        y += 6;
        g_chk[0] = Mk(h, L"BUTTON", L"FFB enabled", BS_AUTOCHECKBOX, 20, y, 130, 22, ID_ENABLE, g_font);
        g_chk[1] = Mk(h, L"BUTTON", L"Invert force", BS_AUTOCHECKBOX, 160, y, 120, 22, ID_INVERT, g_font);
        g_chk[3] = Mk(h, L"BUTTON", L"vJoy steering passthrough", BS_AUTOCHECKBOX, 290, y, 220, 22, ID_VJOY, g_font);
        y += 26;
        g_chk[4] = Mk(h, L"BUTTON", L"Auto rotation per car class", BS_AUTOCHECKBOX, 20, y, 230, 22, ID_AUTOROT, g_font);
        Mk(h, L"BUTTON", L"Calibrate direction", BS_PUSHBUTTON, 290, y - 3, 180, 27, ID_CALIB, g_font);
        y += 30;
        g_chk[2] = Mk(h, L"BUTTON", L"Use the game's own FFB value as base (instead of shaft torque)", BS_AUTOCHECKBOX, 20, y, 480, 22, ID_GAMEFFB, g_font);
        y += 30;
        Mk(h, L"STATIC", L"Wheel name contains:", 0, 20, y + 3, 150, 20, -1, g_font);
        g_match = Mk(h, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 175, y, 140, 24, ID_MATCH, g_font);
        Mk(h, L"BUTTON", L"Reconnect devices", BS_PUSHBUTTON, 325, y - 1, 160, 27, ID_RECONNECT, g_font);
        y += 36;
        Mk(h, L"BUTTON", L"Save", BS_PUSHBUTTON, 20, y, 100, 30, ID_SAVE, g_font);
        Mk(h, L"BUTTON", L"Reset to my default", BS_PUSHBUTTON, 130, y, 170, 30, ID_RESET, g_font);
        Mk(h, L"BUTTON", L"Test pulse (should turn RIGHT)", BS_PUSHBUTTON, 310, y, 200, 30, ID_PULSE, g_font);
        y += 38;
        Mk(h, L"BUTTON", L"Record 30 s (for tuning)", BS_PUSHBUTTON, 20, y, 200, 30, ID_RECORD, g_font);

        g_status = Mk(h, L"STATIC", L"", SS_LEFT, 540, 14, 560, 580, -1, g_mono);
        SendMessageW(g_chk[0], BM_SETCHECK, BST_CHECKED, 0);
        SyncControls();
        g_tel.SetIrTorqueSign(g_set.irTorqueSign);
        g_tel.Start();
        g_eng.SetSettings(g_set);
        g_eng.Start(h, &g_tel);
        SetTimer(h, ID_TIMER, 50, nullptr);
        return 0;
    }
    case WM_HSCROLL: {
        int id = GetDlgCtrlID((HWND)l) - ID_SLIDER0;
        if (id >= 0 && id < kNum) {
            int p = (int)SendMessageW((HWND)l, TBM_GETPOS, 0, 0);
            g_set.*(kSliders[id].field) = FromPos(kSliders[id], p);
            ShowValue(id);
            g_eng.SetSettings(g_set);
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        auto checked = [&](int i) { return SendMessageW(g_chk[i], BM_GETCHECK, 0, 0) == BST_CHECKED; };
        switch (id) {
        case ID_ENABLE:  g_eng.SetEnabled(checked(0)); break;
        case ID_INVERT:  g_set.invert = checked(1); g_eng.SetSettings(g_set); break;
        case ID_GAMEFFB: g_set.useGameFfb = checked(2); g_eng.SetSettings(g_set); break;
        case ID_VJOY:    g_set.vjoyPassthrough = checked(3); g_eng.SetSettings(g_set); break;
        case ID_AUTOROT: g_set.autoRotation = checked(4); g_eng.SetSettings(g_set); break;
        case ID_RECORD:  g_eng.Record(30.0); break;
        case ID_AT_STRENGTH: g_set.autoStrength = SendMessageW(g_at[0], BM_GETCHECK, 0, 0) == BST_CHECKED; g_eng.SetSettings(g_set); break;
        case ID_AT_WOBBLE:   g_set.wobbleGuard = SendMessageW(g_at[1], BM_GETCHECK, 0, 0) == BST_CHECKED; g_eng.SetSettings(g_set); break;
        case ID_AT_US:       g_set.autoUndersteer = SendMessageW(g_at[2], BM_GETCHECK, 0, 0) == BST_CHECKED; g_eng.SetSettings(g_set); break;
        case ID_AT_OS:       g_set.autoOversteer = SendMessageW(g_at[3], BM_GETCHECK, 0, 0) == BST_CHECKED; g_eng.SetSettings(g_set); break;
        case ID_AT_RESET:    g_eng.ResetAutoTune(); break;
        case ID_CALIB:  g_calibMsg = L"calibrating... hands OFF the wheel"; g_eng.Calibrate(); break;
        case ID_MATCH:
            if (HIWORD(w) == EN_KILLFOCUS) {
                wchar_t b[128]; GetWindowTextW(g_match, b, 128);
                g_set.deviceMatch = b; g_eng.SetSettings(g_set);
            }
            break;
        case ID_RECONNECT: g_eng.Reconnect(); break;
        case ID_PULSE: g_eng.TestPulse(); break;
        case ID_SAVE: SaveSettings(g_set); MessageBeep(MB_OK); break;
        case ID_RESET: {
            Settings d; // tuned defaults, keep bridge/device choices
            d.refTorqueNm = g_set.refTorqueNm; d.refTorqueIrNm = g_set.refTorqueIrNm; d.irTorqueSign = g_set.irTorqueSign; d.smoothingMs = g_set.smoothingMs; d.invert = g_set.invert;
            d.useGameFfb = g_set.useGameFfb; d.masterLimit = g_set.masterLimit; d.vjoyPassthrough = g_set.vjoyPassthrough;
            d.vjoyId = g_set.vjoyId; d.deviceMatch = g_set.deviceMatch;
            d.centerBoost = g_set.centerBoost; d.prediction = g_set.prediction; d.hsDamping = g_set.hsDamping;
            d.lowSpeedDamping = g_set.lowSpeedDamping; d.parkingForce = g_set.parkingForce;
            d.autoRotation = g_set.autoRotation; d.baseRotation = g_set.baseRotation; d.rotGT = g_set.rotGT;
            d.rotProto = g_set.rotProto; d.softLock = g_set.softLock; d.dirSign = g_set.dirSign;
            g_set = d; SyncControls(); g_eng.SetSettings(g_set);
            break;
        }
        }
        return 0;
    }
    case WM_TIMER: {
        if (g_tel.IrTorqueSign() != g_set.irTorqueSign) {   // iRacing torque direction learned (or relearning)
            g_set.irTorqueSign = g_tel.IrTorqueSign();
            g_eng.SetSettings(g_set);
            SaveIrTorqueSign(g_set.irTorqueSign);
        }
        int r = g_eng.TakeCalibResult();
        if (r == 1 || r == -1) {
            g_set.dirSign = r; g_eng.SetSettings(g_set); SaveSettings(g_set);
            g_calibMsg = L"calibrated and saved";
        } else if (r == 99) {
            g_calibMsg = L"FAILED - wheel didn't move. Hands off and retry";
        }
        UpdateStatus();
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)w; SetBkMode(dc, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_DESTROY:
        KillTimer(h, ID_TIMER);
        g_eng.Stop();   // zeroes and releases the wheel
        g_tel.Stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"MyFFB_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"MyFFB is already running.", L"MyFFB", MB_ICONINFORMATION);
        return 0;
    }
    INITCOMMONCONTROLSEX ic{ sizeof(ic), ICC_BAR_CLASSES };
    InitCommonControlsEx(&ic);
    LoadSettings(g_set);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"MyFFB";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    HWND h = CreateWindowExW(0, L"MyFFB", L"MyFFB  -  AC EVO feel for Le Mans Ultimate and iRacing",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 1120, 1080, nullptr, nullptr, hi, nullptr);
    ShowWindow(h, show);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (single) CloseHandle(single);
    return 0;
}
