#include "engine.h"
#include "direction.h"
#include "lmuspike.h"
#include "realfeel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mmsystem.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

static const double PI = 3.14159265358979323846;
static int64_t Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static double QpcFreq() { static double f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return (double)x.QuadPart; }(); return f; }
template <class T> static T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

// True if the process is Le Mans Ultimate (its window took the foreground). Cached per pid.
static bool IsLmuProcess(DWORD pid) {
    static DWORD lastPid = 0; static bool lastRes = false;
    if (pid == lastPid) return lastRes;
    lastPid = pid; lastRes = false;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH]; DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, path, &n)) lastRes = wcsstr(path, L"Le Mans Ultimate") != nullptr;
        CloseHandle(h);
    }
    return lastRes;
}

void Engine::Start(HWND hwnd, Telemetry* tel) {
    hwnd_ = hwnd; tel_ = tel;
    run_ = true;
    th_ = std::thread(&Engine::Run, this);
}
void Engine::Stop() { run_ = false; if (th_.joinable()) th_.join(); }
void Engine::SetSettings(const Settings& s) { std::lock_guard<std::mutex> g(sm_); set_ = s; }
Settings Engine::GetSettings() { std::lock_guard<std::mutex> g(sm_); return set_; }
EngineStatus Engine::Status() { std::lock_guard<std::mutex> g(stm_); return st_; }

// ---------------------------------------------------------------------------
// AC EVO-style FFB model on top of LMU telemetry.
//
//  output = Gain * ( base + road + curbs + slips + abs + audio )      (constant force)
//  damper = DamperGain * max(MinimumDamper, DynamicDamping * lowSpeed(v)) (DI damper effect)
//
//  base  : LMU steering shaft torque (Nm) / reference torque, upsampled from the
//          telemetry rate to 1 kHz by interpolating between the last two frames.
//  road  : high-passed left/right difference in front tyre vertical deflection.
//  curbs : extra road gain + synthesized rumble while a front tyre is on a rumble strip.
//  slips : vibration that grows with front (and some rear) contact-patch slide speed.
//  abs   : 16 Hz pulse while ABS is active.
//  audio : engine-RPM vibration + a short kick on gear changes.
//
// The MOZA side (equalizer, speed damping, force curve, game FFB 40%) is applied by
// Pit House when the "EVO TEST 1 SCOT" preset is loaded, exactly as in AC EVO.
// ---------------------------------------------------------------------------
void Engine::Run() {
    timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    Wheel wheel; VJoy vjoy;
    RealFeel rf;
    AutoTune at;
    char lastCar[64] = "\x01"; // force SetCar on first frame
    double wobble = 0;
    // Wheel selection: enumeration runs on DeviceList's thread (it can block for seconds);
    // this thread only opens the GUID it picked from the latest list.
    DeviceList& devs = DeviceList::Get();
    std::wstring openedKey; uint64_t triedSeq = 0; int64_t lastWheelTry = 0;
    int openedVjoy = -1; int64_t lastOpenTry = 0;

    // Interpolation state
    uint64_t lastFrame = 0; int64_t lastRecv = 0;
    double prevBase = 0, curBase = 0, framePeriod = 0.01;
    LmuSpike lmuSpike;
    uint64_t lastPhys = 0; int64_t lastPhysRecv = 0; double physPeriod = 0.01;
    double smooth = 0, irBody = 0;
    // Effect state (updated per telemetry frame)
    double hpL = 0, hpR = 0, lastVL = 0, lastVR = 0; bool haveLastV = false;
    double roadTarget = 0, roadPrev = 0;
    int lastGear = 0; double gearKick = 0;
    // Oscillator phases
    double phCurb = 0, phSlip = 0, phAbs = 0, phEng = 0;
    double fade = 0, out = 0;
    int pulseTicks = 0, pulseSign = 0;
    // Steering / soft lock / calibration
    long lastX = 0; double lastDeg = 0, velF = 0;
    bool calibOn = false, calibHaveStart = false; int calibReads = 0; long calibStartX = 0; int64_t calibEnd = 0;
    int64_t lastTick = Qpc(), lastWatchdog = 0;
    int64_t reopenAt = 0, lastFgCheck = 0; DWORD fgPid = 0; bool lmuInCar = false;
    // Recorder (one CSV row per engine tick while recording)
    FILE* rec = nullptr; double recLeft = 0, recT = 0;
    int clipCount = 0, tickCount = 0; int64_t rateT0 = Qpc();
    float clipPct = 0, loopHz = 0;

    while (run_) {
        if (timer) {
            LARGE_INTEGER due; due.QuadPart = -10000; // 1 ms
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 5);
        } else Sleep(1);

        Settings s = GetSettings();
        tel_->SetIrLead(s.irLead);
        int64_t tickNow = Qpc();
        const double dt = Clamp((tickNow - lastTick) / QpcFreq(), 0.0005, 0.005);
        lastTick = tickNow;

        // ---- device management ----
        {
            bool force = reconnect_.exchange(false);
            bool retryDue = (Qpc() - lastOpenTry) / QpcFreq() > 2.0;
            int wantVjoy = s.vjoyPassthrough ? s.vjoyId : 0;
            std::wstring wantKey = s.deviceGuid + L"|" + s.deviceMatch;
            if (force) { wheel.Close(); devs.Request(); triedSeq = 0; }
            if (wheel.IsOpen() && wantKey != openedKey) { wheel.StopAll(); wheel.Close(); }   // another wheel chosen
            devs.SetWanted(!wheel.IsOpen());
            if (!wheel.IsOpen()) {
                uint64_t seq = devs.Seq();
                bool wheelRetry = (Qpc() - lastWheelTry) / QpcFreq() > 2.0;
                if (seq != 0 && (seq != triedSeq || wantKey != openedKey || wheelRetry)) {
                    std::vector<WheelInfo> list;
                    triedSeq = devs.List(list);
                    int i = PickWheel(list, s.deviceGuid, s.deviceMatch);
                    if (i >= 0) wheel.Open(hwnd_, list[i]);
                    openedKey = wantKey; lastWheelTry = Qpc();
                }
            }
            if (force || openedVjoy != wantVjoy || (wantVjoy && !vjoy.IsOpen() && retryDue)) {
                vjoy.Close();
                if (wantVjoy) vjoy.Open(wantVjoy);
                openedVjoy = wantVjoy; lastOpenTry = Qpc();
            }
        }

        // ---- telemetry ----
        TelemSnap t = tel_->Get();

        // LMU mutes / pauses / restarts force feedback on the wheel when the driver leaves or
        // rejoins the car and when its window regains focus (its trace logs "Muting Force Feedback
        // on MOZA R12 ..." even with its own FFB off for that wheel). Afterwards MyFFB's effects
        // could stay silent until MyFFB was restarted. So a second after each of those moments,
        // reopen the wheel: the same thing the restart did.
        if (t.sim == Sim::LMU) {
            bool inCar = t.onTrack && t.optionsLocation == 3;
            if (inCar && !lmuInCar) reopenAt = tickNow + (int64_t)(1.0 * QpcFreq());
            lmuInCar = inCar;
            if ((tickNow - lastFgCheck) / QpcFreq() > 0.25) {
                lastFgCheck = tickNow;
                DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
                if (pid != fgPid) {
                    fgPid = pid;
                    if (pid && IsLmuProcess(pid) && inCar) reopenAt = tickNow + (int64_t)(1.0 * QpcFreq());
                }
            }
        } else lmuInCar = false;
        if (reopenAt && tickNow >= reopenAt) {
            reopenAt = 0;
            if (wheel.IsOpen() && !wheel.Reopen()) lastWheelTry = tickNow;   // retried by the open loop
        }

        // ---- steering: physical wheel -> vJoy, scaled to the per-class rotation ----
        long x;
        bool haveX = wheel.IsOpen() && wheel.ReadSteering(x);
        if (haveX) lastX = x;
        double baseRot = std::max(90.0f, s.baseRotation);
        double deg = lastX / 32768.0 * (baseRot / 2);
        const bool ir = t.sim == Sim::IRacing;
        bool proto = t.vehClass == 0 || t.vehClass == 2 || t.vehClass == 3 || t.vehClass == 4;
        double rot = s.autoRotation ? (proto ? s.rotProto : s.rotGT) : baseRot;
        // iRacing: steering is passed through 1:1 over the full Pit House range (calibrate vJoy in
        // iRacing to that range) and iRacing applies each car's lock itself. The bump stop goes at
        // the car's lock as iRacing reports it.
        if (ir) rot = (s.autoRotation && t.carLockDeg > 90.f) ? t.carLockDeg : baseRot;
        rot = Clamp(rot, 90.0, baseRot);
        double halfRot = rot / 2;
        if (haveX && vjoy.IsOpen()) {
            double n = Clamp(deg / (ir ? baseRot / 2 : halfRot), -1.0, 1.0);
            vjoy.SetSteering((long)(n * 32767));
        }
        velF += 0.2 * ((deg - lastDeg) / dt - velF);
        lastDeg = deg;

        // Software bump stop at the per-class lock (needs calibrated force direction).
        double softF = 0;
        if (s.autoRotation && s.dirSign != 0 && enabled_ && rot < baseRot - 1) {
            double excess = fabs(deg) - halfRot;
            if (excess > 0) {
                double mag = Clamp(excess / 4.0, 0.0, 1.0) * s.softLock;      // full force 4 deg past lock
                softF = (deg > 0 ? -1.0 : 1.0) * s.dirSign * mag;              // push back to centre
                softF += -s.dirSign * Clamp(velF * 0.004, -0.5, 0.5) * s.softLock; // damp so it doesn't bounce
            }
        }
        int64_t now = Qpc();
        double age = t.valid ? (now - t.recvQpc) / QpcFreq() : 1e9;

        if (t.frame != lastFrame) {
            double per = lastRecv ? (t.recvQpc - lastRecv) / QpcFreq() : 0.01;
            framePeriod = Clamp(per, 0.002, 0.1);
            lastRecv = t.recvQpc; lastFrame = t.frame;
            // LMU's 100 Hz shaft torque is a point sample of 400 Hz physics: kerb and bump vibration
            // above 50 Hz folds into single-frame spikes. Spike limiter amount 0 = the original
            // 2-frame average (halves them, ~5 ms delay on everything); 1 = limit only the outlier
            // steps (lmuspike.h). iRacing's 360 Hz samples are used as they are.
            if (ir) lmuSpike.Reset();
            else if (per > 0.1 || !t.onTrack) lmuSpike.Reset();   // after a pause: no step from a stale frame
            prevBase = curBase;
            curBase = ir ? t.shaftTorqueNm : lmuSpike.Push(t.shaftTorqueNm, s.lmuSpikeLimiter, Clamp(per, 0.002, 0.1));
        }
        if (t.physFrame != lastPhys) {
            // Everything else runs once per full telemetry frame (LMU: every frame; iRacing: 60 Hz).
            double per = lastPhysRecv ? (t.physQpc - lastPhysRecv) / QpcFreq() : 0.01;
            physPeriod = Clamp(per, 0.002, 0.1);
            lastPhysRecv = t.physQpc; lastPhys = t.physFrame;

            // Road: high-pass (~5 Hz) of each front tyre's vertical deflection, use L-R difference.
            double vL = t.vertDefl[0], vR = t.vertDefl[1];
            if (haveLastV) {
                double rc = 1.0 / (2 * PI * 5.0), a = rc / (rc + physPeriod);
                hpL = a * (hpL + vL - lastVL);
                hpR = a * (hpR + vR - lastVR);
            }
            lastVL = vL; lastVR = vR; haveLastV = true;
            roadPrev = roadTarget;
            double diffMm = (hpL - hpR) * 1000.0;
            roadTarget = Clamp(diffMm * 0.12, -0.35, 0.35);

            if (t.gear != lastGear && lastGear != 0 && t.gear != 0) gearKick = 1.0;
            lastGear = t.gear;
            // Car changed -> load what we learned about this car last time.
            if (strncmp(lastCar, t.car, sizeof(lastCar)) != 0 || resetAt_.exchange(false)) {
                bool reset = strncmp(lastCar, t.car, sizeof(lastCar)) == 0;
                memcpy(lastCar, t.car, sizeof(lastCar));
                if (reset) at.ResetCar(); else at.SetCar(t.car);
                rf.Reset();
                rf.SetSlipDir(at.SlipDir());
            }
            rf.OnFrame(t, deg);
            at.OnFrame(t, deg, velF, rf.FrontSA(), rf.RearSA());
            if (rf.SlipDir() != 0) at.SetSlipDir(rf.SlipDir());
        }
        double alpha = Clamp(age / framePeriod, 0.0, 1.0);

        // ---- base torque ----
        const double irLim = Clamp((double)s.masterLimit, 0.05, 1.0);
        const bool irPeakFit = ir && !s.useGameFfb && s.autoStrength && at.RefLearned();
        // iRacing auto strength maps the car's p98 torque to kIrPeakNorm x Output limit before gain,
        // so at ~80% gain the peak lands just under the limit (LMU: p98 -> 1.9, tuned on the GT3).
        static const double kIrPeakNorm = 1.25;
        const double fxScale = irPeakFit ? irLim * kIrPeakNorm / AutoTune::kPeakNorm : 1.0;
        double baseNm, baseNorm;
        if (s.useGameFfb) { baseNm = t.gameFfbTorque; baseNorm = t.gameFfbTorque; }
        else {
            // prediction 0: interpolate prev->cur (smooth, one frame late)
            // prediction 1: extrapolate cur + slope (no frame lag, slightly noisier)
            double p = Clamp((double)s.prediction, 0.0, 1.0);
            baseNm = prevBase + (curBase - prevBase) * (alpha + p);
            double manualRef = ir ? s.refTorqueIrNm : s.refTorqueNm;
            double refNm = s.autoStrength ? at.RefNm(manualRef) : manualRef;
            // iRacing + auto strength: the car's peak torque (p98) lands near the Output limit
            // instead of ~3x past it, so only the top of the range is squeezed and the weight keeps
            // building through a corner. LMU keeps the 1.9 it was tuned with.
            if (irPeakFit) refNm *= AutoTune::kPeakNorm / (irLim * kIrPeakNorm);
            // iRacing: split at 6 Hz into body (weight) and road/tyre detail, and scale the detail.
            if (ir) {
                irBody += (1.0 - exp(-2.0 * PI * 6.0 * dt)) * (baseNm - irBody);
                baseNm = irBody + s.irDetail * (baseNm - irBody);
            }
            baseNorm = baseNm / std::max(1.0, refNm);
            // Parked/very slow: LMU's tyres act like a very stiff spring -> scale down to avoid oscillation.
            double park = Clamp(t.speedMs / 5.5, 0.0, 1.0); // full force by ~20 km/h
            baseNorm *= s.parkingForce + (1.0 - s.parkingForce) * park;
        }
        // Extra smoothing and centre boost are LMU tools: in iRacing they only delay or blur the
        // (already lead-corrected) torque.
        if (!ir && s.smoothingMs > 0.5f) {
            double a = dt / (s.smoothingMs / 1000.0 + dt);
            smooth += a * (baseNorm - smooth);
            baseNorm = smooth;
        } else smooth = baseNorm;
        // Center boost: smooth "minimum force" so small torques near centre aren't lost.
        if (!ir && s.centerBoost > 0.f) {
            double b = Clamp((double)s.centerBoost, 0.0, 0.5);
            baseNorm = baseNorm * (1.0 - b) + b * tanh(baseNorm / 0.12); // wide knee: no notch at centre
        }
        // Real-car feel: understeer / loose-surface lightness scales the torque.
        RealFeelOut rfo = rf.Tick(s, dt,
            s.autoUndersteer ? at.UsOnsetDeg() : 6.0,
            s.autoOversteer ? at.OsDeadbandDeg() : 1.0);
        baseNorm *= rfo.baseScale;

        // ---- effects ----
        double speed = t.speedMs;
        double physAlpha = t.valid ? Clamp((now - t.physQpc) / QpcFreq() / physPeriod, 0.0, 1.0) : 1.0;
        // Road (shock-based) is LMU only: iRacing's own torque already carries the road, and the
        // 60 Hz shocks turned into a buzz twice the size of the real centre force (2026-12-01).
        double road = ir ? 0.0 : s.road * (roadPrev + (roadTarget - roadPrev) * physAlpha);

        bool onCurb = t.surface[0] == 5 || t.surface[1] == 5;
        double curb = 0;
        if (onCurb && speed > 1.0) {
            double f = Clamp(speed * 1.6, 8.0, 40.0);
            phCurb = fmod(phCurb + 2 * PI * f * dt, 2 * PI);
            double sq = sin(phCurb) >= 0 ? 1.0 : -1.0;
            curb = s.curbs * (0.06 * (0.6 * sq + 0.4 * sin(phCurb)) + 0.8 * road);
        }

        double slipF = 0, slipR = 0;
        for (int w = 0; w < 2; ++w) slipF += sqrt(t.latPatchVel[w] * t.latPatchVel[w] + t.lonPatchVel[w] * t.lonPatchVel[w]) * 0.5;
        for (int w = 2; w < 4; ++w) slipR += sqrt(t.latPatchVel[w] * t.latPatchVel[w] + t.lonPatchVel[w] * t.lonPatchVel[w]) * 0.5;
        double slipAmt = speed > 2.0 ? Clamp((slipF - 0.8) / 5.0, 0.0, 1.0) + 0.6 * Clamp((slipR - 1.0) / 6.0, 0.0, 1.0) : 0.0;
        phSlip = fmod(phSlip + 2 * PI * 45.0 * dt, 2 * PI);
        double slip = s.slips * 0.05 * slipAmt * sin(phSlip);

        double absFx = 0;
        if (t.absActive) { phAbs = fmod(phAbs + 2 * PI * 16.0 * dt, 2 * PI); absFx = s.abs * 0.08 * sin(phAbs); }

        double audio = 0;
        if (t.rpm > 500) {
            double f = Clamp(t.rpm / 60.0 * 2.0, 20.0, 120.0);
            phEng = fmod(phEng + 2 * PI * f * dt, 2 * PI);
            double load = t.maxRpm > 1000 ? Clamp(t.rpm / t.maxRpm, 0.0, 1.0) : 0.5;
            audio = s.audio * 0.012 * (0.5 + 0.5 * load) * sin(phEng);
        }
        if (gearKick > 0) { audio += s.audio * 0.15 * gearKick; gearKick = std::max(0.0, gearKick - dt / 0.04); }
        if (ir) audio = 0;   // engine buzz and gear kick: LMU only

        // With the iRacing peak fit the base sits lower (peak at the limit, not 1.9), so the effects
        // are scaled by the same factor to keep their balance against the car's torque.
        double total = s.ffbGain * (baseNorm + fxScale * (road + curb + slip + absFx + audio + rfo.vib));
        // Both games: the torque is in "+ pushes right" units (LMU natively, iRacing learned from
        // cornering), so DI force = total * dirSign; Invert is an extra flip. 0 until calibrated.
        total = GameForceToDI(total, s.dirSign, s.invert);
        // Oversteer cue is defined in "turns the wheel right" units -> DI via calibrated direction.
        double cueOut = s.dirSign != 0 ? rfo.cueRight * s.dirSign * s.ffbGain * fxScale : 0.0;

        // ---- gating / safety ----
        bool active = enabled_ && wheel.IsOpen() && s.dirSign != 0 && t.valid && t.onTrack && age < 0.15;
        const wchar_t* reason =
            !enabled_ ? L"'FFB enabled' is unticked" :
            !wheel.IsOpen() ? (devs.Seq() == 0 ? L"looking for wheels..." : L"wheel not opened") :
            s.dirSign == 0 ? L"not calibrated - run 'Calibrate direction' first (hands off the wheel)" :
            t.sim == Sim::None ? L"waiting for LMU or iRacing" :
            !t.valid ? L"no telemetry from the game yet" :
            !t.onTrack ? L"not in a car" :
            age >= 0.15 ? L"telemetry not updating (paused / menu?)" :
            (ir && !t.torqueSignKnown) ? L"effects only - learning iRacing's torque direction, drive some corners" : L"sending forces";
        fade = Clamp(fade + (active ? dt / 0.5 : -dt / 0.25), 0.0, 1.0);
        // Wobble guard: extra damping while the wheel is self-oscillating (decays when it stops).
        wobble = s.wobbleGuard ? at.TickWobble(velF, dt, active) : 0.0;
        // Stability damper (in the constant force, so Pit House game-damping % doesn't dilute it).
        // force-to-the-right = -k * wheel velocity; DI output = force-to-the-right * dirSign.
        double stabF = 0;
        if (s.dirSign != 0) {
            double lowW = 1.0 - Clamp(speed / 8.0, 0.0, 1.0);            // 1 parked -> 0 by ~30 km/h
            double hiW = Clamp((speed - 15.0) / 35.0, 0.0, 1.0);         // 0 below ~55 km/h -> 1 by ~180 km/h
            double k = 0.004 * (s.lowSpeedDamping * lowW + s.hsDamping * hiW + wobble); // output per deg/s
            stabF = Clamp(-k * velF * s.dirSign, -0.3, 0.3) * fade;
        }

        double target = (total + cueOut) * fade + softF + stabF;

        // Test pulse: pushes the wheel RIGHT physically (needs the calibrated direction; refused without).
        if (pulse_.exchange(false) && s.dirSign != 0) { pulseTicks = 300; pulseSign = s.dirSign; }
        if (pulseTicks > 0) { --pulseTicks; target = TestPulseDI(pulseSign); }

        // Direction calibration: push +0.12 for kCalibPushSec and see which way the wheel moves.
        // Timed by the wall clock, not by loop ticks: dt is clamped to 5 ms, so counting ticks let a
        // slow loop (DirectInput calls stalling while another app fights over the wheel) stretch
        // the push, and the wheel held at the stop, for as long as the stall lasted.
        if (calib_.exchange(false)) {
            if (wheel.IsOpen()) {
                calibOn = true; calibEnd = tickNow + (int64_t)(kCalibPushSec * QpcFreq());
                calibHaveStart = haveX; calibStartX = haveX ? x : 0; calibReads = haveX ? 1 : 0; pulseTicks = 0;
            } else calibResult_ = 98;   // no wheel: never leave it pending (it would push when one appears)
        }
        if (calibOn) {
            if (calibCancel_.exchange(false)) calibOn = false;           // Apex mode gave up waiting
            else if (!wheel.IsOpen()) { calibOn = false; calibResult_ = 98; }
            else {
                target = 0.12;
                if (haveX) {
                    if (!calibHaveStart) { calibHaveStart = true; calibStartX = x; }
                    ++calibReads;
                }
                if (tickNow >= calibEnd) {
                    calibOn = false;
                    calibResult_ = CalibVerdict(calibHaveStart, calibReads, lastX - calibStartX);
                }
            }
        }
        calibrating_ = calibOn;

        // Soft limiter: linear up to 70% of the limit, then compressed (tanh) so the force keeps
        // building instead of going flat. "Clipping" = demand beyond the limit itself.
        double lim = Clamp((double)s.masterLimit, 0.0, 1.0);
        bool clipped = fabs(target) >= lim;
        {
            double knee = 0.7 * lim, room = lim - knee, a = fabs(target);
            if (a > knee && room > 1e-6) target = (target < 0 ? -1 : 1) * (knee + room * tanh((a - knee) / room));
        }
        target = Clamp(target, -lim, lim);
        out += Clamp(target - out, -0.05, 0.05); // slew limit: full scale in 20 ms
        wheel.SetForce((float)out);
        if (wheel.IsOpen() && (tickNow - lastWatchdog) / QpcFreq() > 0.5) { wheel.Watchdog(); lastWatchdog = tickNow; }

        // Damper: AC EVO "Dynamic damping" (low speed weighted) with a minimum floor.
        double lowSpeed = 1.0 / (1.0 + speed / 10.0);
        double damp = s.damperGain * std::max((double)s.minimumDamper, s.dynamicDamping * lowSpeed);
        damp *= fade;
        wheel.SetDamper((float)damp);

        // ---- recorder ----
        double req = recordReq_.exchange(0);
        if (req > 0 && !rec) {
            std::wstring dir = SettingsDir() + L"logs";
            CreateDirectoryW(dir.c_str(), nullptr);
            SYSTEMTIME tm; GetLocalTime(&tm);
            wchar_t name[64];
            swprintf(name, 64, L"\\ffb_%04d%02d%02d_%02d%02d%02d.csv", tm.wYear, tm.wMonth, tm.wDay, tm.wHour, tm.wMinute, tm.wSecond);
            std::wstring file = dir + name;
            if (_wfopen_s(&rec, file.c_str(), L"w") == 0 && rec) {
                fprintf(rec, "t,frame,speed_kmh,steer_deg,steer_vel_dps,shaft_nm,base_norm,road,slip,output,damper,soft_lock,stab,"
                             "front_sa,rear_sa,rear_lat,slip_dir,over,under,cue,lock,spin,surface,impact,brake,throttle,grip_f,ride_f,"
                             "ref_nm,us_onset,os_deadband,wobble\n");
                recLeft = req; recT = 0;
                std::lock_guard<std::mutex> g(stm_); lastLog_ = file;
            } else rec = nullptr;
        }
        if (rec) {
            fprintf(rec, "%.4f,%llu,%.1f,%.2f,%.1f,%.3f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,"
                         "%.2f,%.2f,%.3f,%d,%.3f,%.3f,%.4f,%.3f,%.3f,%.4f,%.4f,%.2f,%.2f,%.3f,%.4f,"
                         "%.2f,%.2f,%.2f,%.3f\n",
                recT, (unsigned long long)t.frame, speed * 3.6, deg, velF, t.shaftTorqueNm, baseNorm, road, slip, out, damp, softF, stabF,
                rfo.frontSlipDeg, rfo.rearSlipDeg, 0.5 * (t.latGroundVel[2] + t.latGroundVel[3]), rfo.slipDirLearned,
                rfo.oversteer, rfo.understeer, cueOut, rfo.lock, rfo.spin, rfo.surface, rfo.impact,
                t.brake, t.throttle, 0.5 * (t.gripFract[0] + t.gripFract[1]), t.frontRideHeight,
                s.autoStrength ? at.RefNm(ir ? s.refTorqueIrNm : s.refTorqueNm) : (double)(ir ? s.refTorqueIrNm : s.refTorqueNm), at.UsOnsetDeg(), at.OsDeadbandDeg(), wobble);
            recT += dt; recLeft -= dt;
            if (recLeft <= 0) { fclose(rec); rec = nullptr; recLeft = 0; ++recSeq_; }
        }
        recordLeft_ = recLeft;

        // ---- stats ----
        ++tickCount; if (clipped && active) ++clipCount;
        double el = (now - rateT0) / QpcFreq();
        if (el >= 1.0) { loopHz = (float)(tickCount / el); clipPct = 100.f * clipCount / std::max(1, tickCount); tickCount = clipCount = 0; rateT0 = now; }

        {
            std::lock_guard<std::mutex> g(stm_);
            st_.wheelOpen = wheel.IsOpen(); st_.vjoyOpen = vjoy.IsOpen(); st_.active = active;
            st_.output = (float)out; st_.baseNorm = (float)baseNorm; st_.baseNm = (float)baseNm;
            st_.clipPct = clipPct; st_.damper = (float)damp; st_.loopHz = loopHz;
            st_.road = (float)road; st_.curb = (float)curb; st_.slip = (float)slip; st_.abs = (float)absFx; st_.audio = (float)audio;
            st_.wheelName = wheel.IsOpen() ? wheel.Name()
                : devs.Seq() == 0 ? std::wstring(L"(looking for wheels...)")
                : !s.deviceGuid.empty() ? L"(chosen wheel " + s.deviceGuid + L" not found)"
                : L"(no FFB wheel matching '" + s.deviceMatch + L"')";
            st_.wheelGuid = wheel.IsOpen() ? wheel.GuidStr() : std::wstring();
            st_.vjoyStatus = s.vjoyPassthrough ? vjoy.Status() : L"passthrough off";
            st_.reason = reason;
            st_.rf = rfo;
            st_.at = at.Status();
            st_.steerDeg = (float)deg; st_.rotation = (float)rot; st_.softLock = (float)softF; st_.vehClass = t.vehClass;
            st_.dataAgeMs = (float)std::min(age * 1000.0, 99999.0);
            st_.fxRestarts = wheel.Restarts();
        }
    }
    if (rec) { fclose(rec); ++recSeq_; }
    wheel.StopAll(); wheel.Close(); vjoy.Close();
    if (timer) CloseHandle(timer);
    timeEndPeriod(1);
}
