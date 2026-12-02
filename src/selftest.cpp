// MyFFB.exe --selftest : unit tests for the force-direction model (and its ini migration) and the
// Apex JSON helpers. Prints one line per check to stdout; exit code 0 = all passed.
// Uses a throwaway folder under %TEMP%; never touches the real settings.
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "apex.h"
#include "autotune.h"
#include "direction.h"
#include "irderive.h"
#include "irlead.h"
#include "lmuspike.h"
#include "realfeel.h"
#include "json.h"
#include "settings.h"

namespace {
HANDLE g_so = nullptr;
int g_fail = 0, g_pass = 0;

void Out(const std::string& s) {
    std::string l = s + "\n";
    DWORD n;
    if (g_so && g_so != INVALID_HANDLE_VALUE) WriteFile(g_so, l.data(), (DWORD)l.size(), &n, nullptr);
    OutputDebugStringA(l.c_str());
}
void Check(bool ok, const std::string& what) {
    (ok ? g_pass : g_fail)++;
    Out(std::string(ok ? "PASS  " : "FAIL  ") + what);
}
std::string F(const char* fmt, ...) {
    char b[512];
    va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
    return b;
}
bool Near(double a, double b) { return fabs(a - b) < 1e-9; }

// Physical push to the right for a DirectInput force: dirSign +1 means +DI turns the wheel right.
double PhysicalRight(double di, int dirSign) { return di * dirSign; }

float IniF(const std::wstring& file, const wchar_t* key) {
    wchar_t b[64];
    GetPrivateProfileStringW(L"MyFFB", key, L"", b, 64, file.c_str());
    return b[0] ? (float)_wtof(b) : -999.f;
}

void TestDirection() {
    Out("--- direction model: legacy combos, before vs after migration ---");
    const double bases[] = { 0.37, -0.81, 1.25 };
    for (int inv = 0; inv <= 1; ++inv)
        for (int ds : { +1, -1 }) {
            bool invNew = MigrateInvert(inv != 0, ds);
            for (double base : bases) {
                double before = LegacyGameForceToDI(base, ds, inv != 0, false);
                double after = GameForceToDI(base, ds, invNew);
                Check(Near(before, after), F("LMU     invert=%d dirSign=%+d -> invert=%d   base %+.2f: DI before %+.3f  after %+.3f",
                                             inv, ds, invNew ? 1 : 0, base, before, after));
            }
            // iRacing ignored `invert` before. Where legacy LMU and iRacing agreed on the direction
            // (invert_old == (dirSign == -1), e.g. Carl's invert=1 dirSign=-1) it is unchanged; in the
            // other two combos the user's LMU flip now applies to iRacing too (contract: invert is an
            // extra flip in both games).
            double irBefore = LegacyGameForceToDI(0.5, ds, inv != 0, true);
            double irAfter = GameForceToDI(0.5, ds, invNew);
            if (!invNew) Check(Near(irBefore, irAfter), F("iRacing invert=%d dirSign=%+d -> invert=0   base +0.50: DI before %+.3f  after %+.3f", inv, ds, irBefore, irAfter));
            else Out(F("INFO  iRacing invert=%d dirSign=%+d -> invert=1   base +0.50: DI before %+.3f  after %+.3f (flip now applies to iRacing too)", inv, ds, irBefore, irAfter));
        }
    Check(MigrateInvert(true, -1) == false, "Carl's ini (invert=1, dirSign=-1) migrates to invert=0");

    Out("--- physical direction ---");
    for (int ds : { +1, -1 }) {
        Check(Near(PhysicalRight(GameForceToDI(0.4, ds, false), ds), 0.4), F("dirSign=%+d invert=0: a +0.40 'push right' game force pushes right", ds));
        Check(Near(PhysicalRight(GameForceToDI(0.4, ds, true), ds), -0.4), F("dirSign=%+d invert=1: the extra flip pushes left", ds));
        Check(Near(PhysicalRight(TestPulseDI(ds), ds), 0.15), F("dirSign=%+d: test pulse = DI %+.2f, pushes RIGHT", ds, TestPulseDI(ds)));
    }
    Out("--- not calibrated (dirSign 0) ---");
    for (int inv = 0; inv <= 1; ++inv)
        Check(GameForceToDI(0.8, 0, inv != 0) == 0.0, F("dirSign=0 invert=%d: game force blocked", inv));
    Check(TestPulseDI(0) == 0.0, "dirSign=0: test pulse refused (0)");

    Out("--- calibration verdict (every outcome is a result code, never 'still pending') ---");
    Check(CalibVerdict(true, 400, 2400) == 1, "moved +2400: +1 (positive DI turns right)");
    Check(CalibVerdict(true, 400, -900) == -1, "moved -900: -1");
    Check(CalibVerdict(true, 400, 149) == 99 && CalibVerdict(true, 400, -149) == 99, "moved under 150 either way: 99 didn't move");
    Check(CalibVerdict(true, 400, 150) == 1, "exactly 150 counts as moved");
    Check(CalibVerdict(false, 0, 0) == 97, "no steering read at all: 97 no reading");
    Check(CalibVerdict(true, 1, 3000) == 97, "only the starting read (wheel lost straight after): 97");
    Check(kCalibPushSec > 0.2 && kCalibPushSec < 1.0, "the push lasts well under a second of wall clock");
}

void TestIniMigration(const std::wstring& root) {
    Out("--- myffb.ini migration (end to end through LoadSettings) ---");
    int n = 0;
    for (int inv = 0; inv <= 1; ++inv)
        for (int ds : { +1, -1 }) {
            std::wstring dir = root + L"legacy" + std::to_wstring(n++) + L"\\";
            SetSettingsDir(dir);
            std::wstring f = SettingsPath();
            // A legacy file as the old MyFFB wrote it: no dirModel key.
            WritePrivateProfileStringW(L"MyFFB", L"ffbGain", L"0.6000", f.c_str());
            WritePrivateProfileStringW(L"MyFFB", L"invert", inv ? L"1.0000" : L"0.0000", f.c_str());
            WritePrivateProfileStringW(L"MyFFB", L"dirSign", ds > 0 ? L"1.0000" : L"-1.0000", f.c_str());
            WritePrivateProfileStringW(L"MyFFB", L"deviceMatch", L"MOZA", f.c_str());
            Settings s; bool mig = false;
            bool loaded = LoadSettings(s, &mig);
            bool want = MigrateInvert(inv != 0, ds);
            Check(loaded && mig && s.invert == want && s.dirSign == ds,
                  F("legacy invert=%d dirSign=%+d: loaded invert=%d dirSign=%+d (migrated=%d)", inv, ds, s.invert, s.dirSign, mig));
            Check(IniF(f, L"dirModel") == 2.f && IniF(f, L"invert") == (want ? 1.f : 0.f), F("  written back: dirModel=%.0f invert=%.0f", IniF(f, L"dirModel"), IniF(f, L"invert")));
            Settings s2; bool mig2 = true;
            LoadSettings(s2, &mig2);
            Check(!mig2 && s2.invert == want, "  second load: not migrated again, invert unchanged");
            double before = LegacyGameForceToDI(0.3, ds, inv != 0, false);
            double after = GameForceToDI(0.3, s2.dirSign, s2.invert);
            Check(Near(before, after), F("  LMU DI force for base +0.30: before %+.3f after %+.3f", before, after));
            DeleteFileW(f.c_str());
            RemoveDirectoryW(dir.c_str());
        }

    Out("--- new user (no myffb.ini) ---");
    std::wstring dir = root + L"newuser\\";
    SetSettingsDir(dir);
    Settings s;
    Check(!LoadSettings(s), "no myffb.ini -> LoadSettings reports a new user");
    ApplyNewUserDefaults(s);
    Check(Near(s.masterLimit, 0.30f) && s.dirSign == 0 && s.deviceMatch.empty() && s.deviceGuid.empty() && !s.invert && s.baseRotation == 900.f,
          "new-user defaults: masterLimit 0.30, dirSign 0, deviceMatch \"\", deviceGuid \"\", invert false, baseRotation 900");
    s.deviceGuid = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
    SaveSettings(s);
    Settings r; bool mig = true;
    Check(LoadSettings(r, &mig) && !mig && IniF(SettingsPath(), L"dirModel") == 2.f, "saved file has dirModel=2 and is not migrated on load");
    Check(r.dirSign == 0 && !r.invert && r.deviceMatch.empty() && r.deviceGuid == s.deviceGuid && Near(r.masterLimit, 0.30f), "values round-trip through myffb.ini (incl. deviceGuid)");
    DeleteFileW(SettingsPath().c_str());
    RemoveDirectoryW(dir.c_str());

    Out("--- settings move: copy from next to the exe (source only read) ---");
    std::wstring src = ExeDir() + L"myffb.ini";
    if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) { Out("INFO  no myffb.ini next to the exe: copy test skipped"); return; }
    auto slurp = [](const std::wstring& p) {
        std::string d; FILE* f = nullptr;
        if (_wfopen_s(&f, p.c_str(), L"rb") == 0 && f) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) d.append(b, n); fclose(f); }
        return d;
    };
    std::string before = slurp(src);
    float srcInv = 0, srcDs = 0;
    {
        wchar_t b[64];
        GetPrivateProfileStringW(L"MyFFB", L"invert", L"0", b, 64, src.c_str()); srcInv = (float)_wtof(b);
        GetPrivateProfileStringW(L"MyFFB", L"dirSign", L"0", b, 64, src.c_str()); srcDs = (float)_wtof(b);
    }
    dir = root + L"copied\\";
    bool copied = CopyLegacySettings(dir);
    Check(copied && GetFileAttributesW((dir + L"myffb.ini").c_str()) != INVALID_FILE_ATTRIBUTES, "first run: myffb.ini copied from next to the exe");
    Check(!CopyLegacySettings(dir), "second run: nothing copied again");
    SetSettingsDir(dir);
    Settings s3; bool mig3 = false;
    bool ok3 = LoadSettings(s3, &mig3);
    bool hadModel = slurp(src).find("dirModel") != std::string::npos;
    if (!hadModel) {
        bool want = MigrateInvert(srcInv > 0.5f, (int)lroundf(srcDs));
        Check(ok3 && mig3 && s3.invert == want, F("the copy is migrated: invert %.0f dirSign %.0f -> invert %d", srcInv, srcDs, s3.invert));
    } else Check(ok3 && !mig3, "the copy already uses dirModel 2: not migrated");
    Check(slurp(src) == before, "the original next to the exe is unchanged");
    for (const wchar_t* n : { L"myffb.ini", L"autotune.ini" }) DeleteFileW((dir + n).c_str());
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"logs\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"logs\\" + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW((dir + L"logs").c_str());
    RemoveDirectoryW(dir.c_str());
}

void TestJson() {
    Out("--- JSON ---");
    Check(JsonEscape("He said \"hi\" C:\\x\n\t") == "\"He said \\\"hi\\\" C:\\\\x\\n\\t\"", "escapes quote, backslash, newline, tab");
    Check(JsonEscape(std::string("a\x01" "b")) == "\"a\\u0001b\"", "escapes control characters");
    Check(JsonEscape("Citro\xC3\xABn") == "\"Citro\xC3\xABn\"", "valid UTF-8 passes through");
    Check(JsonEscape("Citro\xEBn") == "\"Citro\xC3\xABn\"", "Latin-1 byte becomes UTF-8");
    Check(JsonEscape("cut \xE2\x82") == "\"cut \xC3\xA2\xC2\x82\"", "truncated UTF-8 sequence stays valid");

    JsonObject o;
    Check(ParseFlatObject("{\"type\":\"set\",\"key\":\"ffbGain\",\"value\":0.55}", o) && o["type"].s == "set" && o["value"].type == JsonValue::Num && Near(o["value"].n, 0.55),
          "parses a set command");
    Check(ParseFlatObject("  {\"on\" : true , \"n\": -1.5e3, \"z\": null, \"f\":false}  \r", o) && o["on"].b && Near(o["n"].n, -1500) && o["z"].type == JsonValue::Null && !o["f"].b,
          "bools, exponent, null, whitespace");
    Check(ParseFlatObject("{\"s\":\"a\\\"b\\\\c\\u00e9\\ud83d\\ude00\\/\"}", o) && o["s"].s == "a\"b\\c\xC3\xA9\xF0\x9F\x98\x80/", "string escapes incl. surrogate pair");
    Check(ParseFlatObject("{}", o) && o.empty(), "empty object");
    const char* bad[] = { "", "garbage", "{", "{\"a\":}", "{\"a\":1,}", "{\"a\":{\"b\":1}}", "{\"a\":[1]}", "{\"a\":1} x",
                          "{\"a\":01}", "{\"a\":\"\\ud800\"}", "{\"a\":NaN}", "{a:1}", "{\"a\":\"x\ny\"}", "[1]", "{\"a\":1e999}" };
    for (const char* b : bad) Check(!ParseFlatObject(b, o), F("rejects %s", JsonEscape(b).c_str()));

    JsonWriter w;
    w.Begin().Str("car", "Mc\"La\\ren \xEB").Num("x", 0.55f).Num("nan", NAN).Bool("b", true).Int("i", -3).End();
    Check(ParseFlatObject(w.Text(), o) && o["car"].s == "Mc\"La\\ren \xC3\xAB" && Near(o["x"].n, 0.55) && o["nan"].n == 0 && o["b"].b && o["i"].n == -3,
          "writer output parses back: " + w.Text());
    JsonWriter n;
    n.Begin().Begin("a").Int("x", 1).End().BeginArr("l").Begin().Int("y", 2).End().Begin().End().EndArr().End();
    Check(n.Text() == "{\"a\":{\"x\":1},\"l\":[{\"y\":2},{}]}", "nested writer: " + n.Text());
}

// iRacing stand-ins (irderive.h): synthetic frames with a known steering ratio and gearing.
void TestIrDerive() {
    Out("--- iRacing derived channels ---");
    const double L = IrDerive::kWheelbaseM, ratio = 15.0, b = L / 2;
    Check(IrDerive::SurfaceCode(26) == 2 && IrDerive::SurfaceCode(27) == 2 && IrDerive::SurfaceCode(15) == 2, "grass, grasscrete, astroturf -> grass");
    Check(IrDerive::SurfaceCode(12) == 5 && IrDerive::SurfaceCode(24) == 4 && IrDerive::SurfaceCode(20) == 3, "rumble -> kerb, gravel, dirt");
    Check(IrDerive::SurfaceCode(1) == 0 && IrDerive::SurfaceCode(9) == 0 && IrDerive::SurfaceCode(-1) == 0, "asphalt, paint, not-in-world -> asphalt");

    IrDerive d; TelemSnap s; s.sim = Sim::IRacing;
    IrFrame f; f.material = 1; f.rumble[0] = 60;
    d.Frame(f, 1.0 / 60, s);
    Check(s.surface[0] == 5 && s.surface[1] == 0 && s.surface[2] == 0, "rumble pitch on the LF only: LF is on a kerb, RF is not (material says asphalt)");

    // A left turn built from each axle's sideways speed (body frame, + = left). frontGrip 1 = the front
    // axle goes exactly where the wheels point; < 1 = it runs wide. tailOut > 0 = the rear axle slides
    // right, out of the left-hander. Yaw and the centre's sideways speed follow from the two axles.
    auto turn = [&](double vx, double steer, double frontGrip, double tailOut) {
        IrFrame k; k.vx = vx; k.speed = vx; k.steerRad = steer; k.material = 1;
        double vyf = frontGrip * vx * tan(steer / ratio), vyr = -tailOut;
        k.yawRate = (vyf - vyr) / L;
        k.vy = vyr + k.yawRate * b;
        k.latAccel = k.vx * k.yawRate;
        return k;
    };
    Check(s.latGroundVel[0] == 0 && s.latGroundVel[2] == 0, "slip channels stay at zero before the steering ratio is learned");
    for (int i = 0; i < 299; ++i) d.Frame(turn(25, 0.15, 1.0, 0), 1.0 / 60, s);
    Check(!d.RatioKnown(), "299 gentle-corner frames: ratio not yet trusted");
    d.Frame(turn(25, 0.15, 1.0, 0), 1.0 / 60, s);
    Check(d.RatioKnown() && fabs(d.RatioTimesWheelbase() - ratio * L) < 0.5, F("ratio x wheelbase learned: %.2f (want %.2f)", d.RatioTimesWheelbase(), ratio * L));
    IrFrame hi = turn(25, 0.6, 1.0, 0); hi.latAccel = 15;   // high g: must not be learned from
    for (int i = 0; i < 400; ++i) d.Frame(hi, 1.0 / 60, s);
    Check(fabs(d.RatioTimesWheelbase() - ratio * L) < 0.5, "high-g frames don't move the learned ratio");

    RealFeel rf;
    d.Frame(turn(30, 0.8, 1.0, 0), 1.0 / 60, s); rf.OnFrame(s, -40);
    Check(fabs(s.latGroundVel[0]) < 0.05 && fabs(s.latGroundVel[2]) < 0.05, F("zero-slip turn: front %.3f rear %.3f m/s sideways", s.latGroundVel[0], s.latGroundVel[2]));
    d.Frame(turn(30, 0.8, 1.0, 3.0), 1.0 / 60, s); rf.OnFrame(s, -40);
    Check(rf.RearSA() > rf.FrontSA() + 4, F("tail sliding out: rear slip %.1f deg > front %.1f deg (oversteer)", rf.RearSA(), rf.FrontSA()));
    d.Frame(turn(30, 1.2, 0.5, 0), 1.0 / 60, s); rf.OnFrame(s, -60);
    Check(rf.FrontSA() > rf.RearSA() + 1 && rf.FrontSA() > 1.0, F("car turning half as much as steered: front slip %.1f deg > rear %.1f (understeer)", rf.FrontSA(), rf.RearSA()));

    // Gearing: 148 rpm per m/s in 3rd, learned with the clutch in.
    IrDerive g; TelemSnap gs; gs.sim = Sim::IRacing;
    auto drive = [&](double vx, double slip, double clutch, double brake) {
        IrFrame k; k.vx = vx; k.speed = vx; k.gear = 3; k.rpm = 148 * vx * (1 + slip); k.throttle = brake > 0 ? 0 : 0.6;
        k.clutch = clutch; k.brake = brake; k.material = 1; return k;
    };
    for (int i = 0; i < 160; ++i) g.Frame(drive(30, 0, 1, 0), 1.0 / 60, gs);
    Check(fabs(g.GearRpmPerMs(3) - 148) < 0.5, F("3rd gear learned: %.1f rpm per m/s", g.GearRpmPerMs(3)));
    g.Frame(drive(30, 0.30, 1, 0), 1.0 / 60, gs);
    gs.throttle = 0.6; gs.speedMs = 30;   // the reader sets these, not IrDerive
    RealFeel sp; sp.OnFrame(gs, 0);
    Settings st;
    RealFeelOut o = sp.Tick(st, 0.001);
    Check(o.spin > 0.3, F("rear wheels 30%% faster than the car: wheelspin %.2f", o.spin));
    g.Frame(drive(30, 0.30, 0.4, 0), 1.0 / 60, gs);
    Check(gs.radiusM[2] == 0, "clutch slipping: no wheel speed (not counted as wheelspin)");
    g.Frame(drive(30, -0.4, 1, 0.8), 1.0 / 60, gs);
    Check(gs.radiusM[2] == 0, "on the brakes: no wheel speed (front lock-ups aren't visible in iRacing)");
    IrFrame sh = drive(30, 0.3, 1, 0); sh.gear = 4;
    g.Frame(sh, 1.0 / 60, gs);
    Check(gs.radiusM[2] == 0, "just shifted: no wheel speed for the next 0.3 s");
}

void TestIrLead() {
    Out("-- iRacing torque lead");
    const double PI = 3.14159265358979;
    auto x = [&](long long tick) { return 5.0 * sin(2 * PI * 1.5 * tick / 360.0) + 2.0 * sin(2 * PI * 0.4 * tick / 360.0); };
    IrLead lead, off;
    double errLead = 0, errOld = 0, maxStep = 0; int n = 0; bool offExact = true;
    for (int f = 0; f < 1200; ++f) {   // 20 s of 60 Hz frames
        double smp[6]; for (int i = 0; i < 6; ++i) smp[i] = x(6LL * f + i);
        double aux[IrLead::kAux] = {};
        lead.Frame(smp, 6, aux); off.Frame(smp, 6, aux);
        for (int k = 0; k < 6; ++k) {
            double p = lead.Play(k, 1.0, 5.0), o = off.Play(k, 0.0, 5.0);
            if (o != smp[k]) offExact = false;
            if (f >= 1080) { double t = x(6LL * f + k + 6); errLead += (p - t) * (p - t); errOld += (o - t) * (o - t); ++n; }
        }
    }
    errLead = sqrt(errLead / n); errOld = sqrt(errOld / n);
    Check(offExact, "amount 0: plays the samples exactly as before");
    Check(errLead < 0.5 * errOld, F("amount 1: error vs the torque one frame later %.3f Nm, old playout %.3f Nm (less than half)", errLead, errOld));
    // a wild sample can't drag the output more than the 5 Nm clamp away from the real torque
    double spike[6] = { 0, 0, 0, 0, 0, 40 }, aux[IrLead::kAux] = {};
    lead.Frame(spike, 6, aux);
    for (int k = 0; k < 6; ++k) maxStep = std::max(maxStep, fabs(lead.Play(k, 1.0, 5.0) - spike[k]));
    Check(maxStep <= 5.0 + 1e-9, F("after a 40 Nm spike the correction stays within 5 Nm (%.2f)", maxStep));
    IrLead one; double s1[1] = { 3.0 };
    one.Frame(s1, 1, aux);
    Check(!one.Ready(), "no 360 Hz samples: no lead");
}
void TestLmuSpike() {
    Out("-- LMU spike limiter");
    const double PI = 3.14159265358979;
    // smooth torque: 5 Nm at 1.5 Hz + 2 Nm at 0.4 Hz, 100 Hz frames
    auto x = [&](int k) { return 5.0 * sin(2 * PI * 1.5 * k / 100.0) + 2.0 * sin(2 * PI * 0.4 * k / 100.0); };
    {
        LmuSpike off; unsigned rng = 12345; double prev = 0; bool exact = true;
        for (int k = 0; k < 500; ++k) {
            rng = rng * 1103515245u + 12345u;
            double v = x(k) + ((rng >> 8) % 2000) / 100.0 - 10.0;   // +-10 Nm of noise
            double o = off.Push(v, 0.0);
            if (k > 0 && o != 0.5 * (v + prev)) exact = false;
            prev = v;
        }
        Check(exact, "amount 0: exactly the old 2-frame average");
    }
    LmuSpike on, avg;
    double errOn = 0, errAvg = 0; int n = 0; bool untouched = true;
    for (int k = 0; k < 600; ++k) {
        double o = on.Push(x(k), 1.0), a = avg.Push(x(k), 0.0);
        if (k >= 200) { if (o != x(k)) untouched = false; errOn += (o - x(k)) * (o - x(k)); errAvg += (a - x(k)) * (a - x(k)); ++n; }
    }
    Check(untouched, "amount 1: a smooth torque passes untouched (no delay)");
    Check(errAvg > 0.01 && errOn == 0, F("amount 1: rms error vs the newest frame 0 Nm, average %.3f Nm", sqrt(errAvg / n)));
    // single-frame spike of 30 Nm
    double spikeOn = 0, spikeAvg = 0;
    for (int k = 600; k < 603; ++k) {
        double v = x(k) + (k == 601 ? 30.0 : 0.0);
        spikeOn = std::max(spikeOn, fabs(on.Push(v, 1.0) - x(k)));
        spikeAvg = std::max(spikeAvg, fabs(avg.Push(v, 0.0) - x(k)));
    }
    Check(spikeOn < 2.0 && spikeAvg > 14.0, F("30 Nm one-frame spike: %.1f Nm gets through (average: %.1f Nm)", spikeOn, spikeAvg));
    // a real 20 Nm step that stays
    int reach = -1;
    for (int k = 603; k < 640; ++k) {
        double o = on.Push(x(k) + 20.0, 1.0);
        avg.Push(x(k) + 20.0, 0.0);
        if (reach < 0 && fabs(o - (x(k) + 20.0)) < 0.5) reach = k - 603;
    }
    Check(reach >= 0 && reach <= 12, F("a real 20 Nm step after a calm stretch is followed within %d frames", reach));
    LmuSpike nanTest; nanTest.Push(3.0, 1.0);
    double nv = nanTest.Push(NAN, 1.0);
    Check(std::isfinite(nv), "NaN torque is ignored");
}

void TestUndersteerNoLoad() {
    Out("-- understeer onset learns without tyre load (LMU)");
    // torque rises to a peak at 4 deg front slip and falls after it; LMU's mTireLoad reads 0
    auto run = [&](double pushrodN, double* onset) {
        AutoTune at;   // no SetCar: nothing is read from or written to autotune.ini
        TelemSnap t; t.sim = Sim::LMU; t.onTrack = true; t.speedMs = 40; t.brake = 0;
        t.suspForce[0] = t.suspForce[1] = pushrodN;
        for (int rep = 0; rep < 3; ++rep)
            for (int b = 1; b < 20; ++b)
                for (int i = 0; i < 40; ++i) {
                    double sa = b * 0.5 + 0.25;
                    t.shaftTorqueNm = sa < 4.0 ? 5.0 * sa : 20.0 - 4.0 * (sa - 4.0);
                    at.OnFrame(t, 30.0, 0.0, sa, sa);
                }
        AutoTuneStatus s = at.Status();
        *onset = s.usOnsetDeg;
        return s.usLearned;
    };
    double o1 = 0, o2 = 0;
    bool l1 = run(3500.0, &o1), l2 = run(0.0, &o2);
    Check(l1 && o1 > 3.5 && o1 < 5.0, F("front pushrod forces stand in for the load: onset %.2f deg (peak at 4)", o1));
    Check(l2 && o2 > 3.5 && o2 < 5.0, F("no load at all: torque alone, onset %.2f deg", o2));
}
} // namespace

int RunSelfTest() {
    g_so = GetStdHandle(STD_OUTPUT_HANDLE);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring root = std::wstring(tmp) + L"MyFFB-selftest-" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    TestDirection();
    TestIniMigration(root);
    TestJson();
    TestIrDerive();
    TestIrLead();
    TestLmuSpike();
    TestUndersteerNoLoad();
    RemoveDirectoryW(root.c_str());
    Out(F("%d passed, %d failed", g_pass, g_fail));
    return g_fail ? 1 : 0;
}
