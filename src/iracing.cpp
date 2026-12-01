// iRacing reader: fills the same TelemSnap as the LMU reader, from iRacing's SDK shared memory.
//
// Layout (irsdk_defines.h, also verified by Apex AIO's reader against a live capture):
//   header (112 bytes of int32): ver, status (bit 0 = connected), tickRate, sessionInfoUpdate,
//     sessionInfoLen, sessionInfoOffset, numVars, varHeaderOffset, numBuf, bufLen, pad[2],
//     then varBuf[4] = { tickCount, bufOffset, pad[2] }.
//   var headers (144 bytes each): type, offset, count, countAsTime(+pad), name[32], desc[64], unit[32].
//   telemetry rows: numBuf rows of bufLen bytes, written round-robin at 60 Hz; newest = highest tickCount.
//   session info: YAML text at sessionInfoOffset, rewritten when sessionInfoUpdate changes.
//
// Traps carried over from Apex: var offsets are packed (unaligned), so values are memcpy'd;
// iRacing zeroes the header on exit/relaunch while our view is still open (treat as disconnected);
// the row we copy can be overwritten mid-copy (re-check its tickCount).
//
// Steering torque: SteeringWheelTorque_ST holds 6 samples per 60 Hz frame (360 Hz). They are
// played out one by one over the following frame, so the engine sees a 360 Hz torque signal.
// Played as they are, that is one frame (16.7 ms) behind the sim; IrLead (irlead.h) predicts
// across that frame so most of the delay is gone (Settings::irLead, 0 = the old playout).
// Without _ST, the 60 Hz SteeringWheelTorque is used, with no lead.
//
// Torque direction: iRacing doesn't document which way + pushes. Getting it wrong would push the
// wheel away from centre, so the base torque is held at zero until the direction is learned from
// cornering: the self-aligning torque always pushes the steering back toward centre. The result is
// saved (Settings::irTorqueSign) and keeps being checked while driving.
#include <windows.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>
#include "irlead.h"
#include "irderive.h"
#include "telemetry.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

static int64_t Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static double QpcFreq() { static double f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return (double)x.QuadPart; }(); return f; }
template <class T> static T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

static const char* kMapName = "Local\\IRSDKMemMapFileName";
static const double RAD2DEG = 57.29577951308232;

namespace {
struct IrHeader {
    int ver, status, tickRate;
    int sessionInfoUpdate, sessionInfoLen, sessionInfoOffset;
    int numVars, varHeaderOffset;
    int numBuf, bufLen, pad1[2];
    struct { int tickCount, bufOffset, pad[2]; } varBuf[4];
};
static_assert(sizeof(IrHeader) == 112, "irsdk header size");

struct IrVarHeader {
    int type, offset, count;
    char countAsTime, pad[3];
    char name[32], desc[64], unit[32];
};
static_assert(sizeof(IrVarHeader) == 144, "irsdk var header size");

enum { kChar = 0, kBool = 1, kInt = 2, kBitField = 3, kFloat = 4, kDouble = 5 };

struct Var { int type = -1, offset = 0, count = 0; bool ok() const { return type >= 0; } };

double ReadVar(const std::vector<char>& row, const Var& v, int idx = 0) {
    if (!v.ok() || idx >= v.count) return 0;
    size_t off = (size_t)v.offset;
    switch (v.type) {
    case kChar: case kBool: off += idx; if (off + 1 > row.size()) return 0; return (double)(unsigned char)row[off];
    case kInt: case kBitField: { off += 4 * idx; if (off + 4 > row.size()) return 0; int x; memcpy(&x, &row[off], 4); return x; }
    case kFloat: { off += 4 * idx; if (off + 4 > row.size()) return 0; float x; memcpy(&x, &row[off], 4); return x; }
    case kDouble: { off += 8 * idx; if (off + 8 > row.size()) return 0; double x; memcpy(&x, &row[off], 8); return x; }
    }
    return 0;
}

// Value of "key: value" on the first line at/after `from` that has that key (YAML, one level).
std::string YamlValue(const std::string& y, const char* key, size_t from = 0, size_t to = std::string::npos) {
    std::string k = std::string(key) + ":";
    size_t p = from;
    while ((p = y.find(k, p)) != std::string::npos && p < to) {
        bool lineStart = p == 0 || y[p - 1] == ' ' || y[p - 1] == '\n';
        if (lineStart) {
            size_t a = p + k.size(), e = y.find('\n', a);
            std::string v = y.substr(a, e == std::string::npos ? std::string::npos : e - a);
            while (!v.empty() && (v.front() == ' ' || v.front() == '"')) v.erase(v.begin());
            while (!v.empty() && (v.back() == ' ' || v.back() == '\r' || v.back() == '"')) v.pop_back();
            return v;
        }
        p += k.size();
    }
    return {};
}
} // namespace

bool Telemetry::IRacingLive() {
    HANDLE map = OpenFileMappingA(FILE_MAP_READ, FALSE, kMapName);
    if (!map) return false;
    bool live = false;
    if (auto* h = (const IrHeader*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(IrHeader))) {
        live = (h->status & 1) && h->numVars > 0 && h->bufLen > 0;
        UnmapViewOfFile(h);
    }
    CloseHandle(map);
    return live;
}

bool Telemetry::RunIRacing() {
    HANDLE map = OpenFileMappingA(FILE_MAP_READ, FALSE, kMapName);
    if (!map) return false;
    const char* base = (const char*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
    if (!base) { CloseHandle(map); return false; }
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(base, &mbi, sizeof(mbi));
    const size_t mapSize = mbi.RegionSize;
    auto inMap = [&](long long off, long long len) { return off >= 0 && len >= 0 && (size_t)(off + len) <= mapSize; };

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    connected_ = true; sim_ = (int)Sim::IRacing;
    TelemSnap s; s.sim = Sim::IRacing;
    s.torqueSignKnown = irSign_ != 0;
    Publish(s);

    // var layout
    std::string layoutKey;
    Var vTime, vOnTrack, vReplay, vSpeed, vRpm, vGear, vThr, vBrk, vAbs, vTq, vTqST, vPct, vAng, vAngMax,
        vSurf, vLat, vLon, vShock[4], vVx, vVy, vYaw, vClutch, vRumble[4];
    IrDerive derive;
    IrLead lead; bool leadFed = false, leadPrev = false; double leadSteer = 0, leadLon = 0;
    std::vector<char> row;
    int lastTick = -1;
    // session info
    int lastInfoUpdate = -1; int64_t lastInfoQpc = 0;
    double redline = 0;
    // torque playback
    double samples[6] = {}; int nSamples = 0, played = 0; int64_t frameQpc = 0; double period = 1.0 / 60;
    uint64_t frame = 0, physFrame = 0;
    // impacts (from a sudden jump in horizontal acceleration)
    double lastLat = 0, lastLon = 0; bool haveAcc = false;
    // torque direction learning
    int vote = 0, votes = 0;
    // rates
    int telemCount = 0, torqueCount = 0; int64_t rateT0 = Qpc(), disconnectedSince = 0;

    while (run_) {
        if (timer) {
            LARGE_INTEGER due; due.QuadPart = -10000; // 1 ms
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 5);
        } else Sleep(1);
        int64_t now = Qpc();

        IrHeader h; memcpy(&h, base, sizeof(h));
        bool up = h.ver == 2 && (h.status & 1) && h.numVars > 0 && h.numBuf > 0 && h.bufLen > 0 && h.bufLen < (1 << 20);
        if (!up) {
            // iRacing quit, or is relaunching with our view still open: drop the layout, and close
            // the view after a couple of seconds so a fresh mapping is picked up (or LMU is tried).
            if (!disconnectedSince) disconnectedSince = now;
            layoutKey.clear(); lastTick = -1;
            if (s.onTrack) { s.onTrack = false; Publish(s); }
            if ((now - disconnectedSince) / QpcFreq() > 2.0) break;
            continue;
        }
        disconnectedSince = 0;

        // ---- var table (changes with the car / session) ----
        std::string key = std::to_string(h.numVars) + "|" + std::to_string(h.varHeaderOffset) + "|" + std::to_string(h.bufLen);
        if (key != layoutKey) {
            if (!inMap(h.varHeaderOffset, (long long)h.numVars * sizeof(IrVarHeader))) continue;
            Var* all[] = { &vTime, &vOnTrack, &vReplay, &vSpeed, &vRpm, &vGear, &vThr, &vBrk, &vAbs, &vTq, &vTqST, &vPct,
                           &vAng, &vAngMax, &vSurf, &vLat, &vLon, &vShock[0], &vShock[1], &vShock[2], &vShock[3],
                           &vVx, &vVy, &vYaw, &vClutch,
                           &vRumble[0], &vRumble[1], &vRumble[2], &vRumble[3] };
            for (Var* v : all) *v = Var();
            struct { const char* name; Var* v; } want[] = {
                { "SessionTime", &vTime }, { "IsOnTrack", &vOnTrack }, { "IsReplayPlaying", &vReplay },
                { "Speed", &vSpeed }, { "RPM", &vRpm }, { "Gear", &vGear }, { "Throttle", &vThr }, { "Brake", &vBrk },
                { "BrakeABSactive", &vAbs }, { "SteeringWheelTorque", &vTq }, { "SteeringWheelTorque_ST", &vTqST },
                { "SteeringWheelPctTorqueSign", &vPct }, { "SteeringWheelAngle", &vAng }, { "SteeringWheelAngleMax", &vAngMax },
                { "PlayerTrackSurfaceMaterial", &vSurf }, { "LatAccel", &vLat }, { "LongAccel", &vLon },
                { "LFshockDefl", &vShock[0] }, { "RFshockDefl", &vShock[1] }, { "LRshockDefl", &vShock[2] }, { "RRshockDefl", &vShock[3] },
                { "VelocityX", &vVx }, { "VelocityY", &vVy }, { "YawRate", &vYaw }, { "Clutch", &vClutch },
                { "TireLF_RumblePitch", &vRumble[0] }, { "TireRF_RumblePitch", &vRumble[1] },
                { "TireLR_RumblePitch", &vRumble[2] }, { "TireRR_RumblePitch", &vRumble[3] },
            };
            const auto* vh = (const IrVarHeader*)(base + h.varHeaderOffset);
            for (int i = 0; i < h.numVars; ++i) {
                IrVarHeader v; memcpy(&v, &vh[i], sizeof(v));
                v.name[31] = 0;
                for (auto& w : want) if (strcmp(v.name, w.name) == 0) { w.v->type = v.type; w.v->offset = v.offset; w.v->count = v.count; }
            }
            row.assign(h.bufLen, 0);
            layoutKey = key; lastTick = -1;
            s.hasTorqueST = vTqST.ok() && vTqST.count > 1;
            s.hasShocks = vShock[0].ok() && vShock[1].ok();
            s.hasSurface = vSurf.ok();
        }

        // ---- session info: car name, class, redline (rarely changes; at most every 2 s) ----
        if (h.sessionInfoUpdate != lastInfoUpdate && (!s.car[0] || (now - lastInfoQpc) / QpcFreq() > 2.0)
            && inMap(h.sessionInfoOffset, h.sessionInfoLen) && h.sessionInfoLen > 0) {
            lastInfoQpc = now;
            int upd = h.sessionInfoUpdate;
            const char* y0 = base + h.sessionInfoOffset;
            std::string y(y0, strnlen(y0, (size_t)h.sessionInfoLen));
            int updAfter; memcpy(&updAfter, base + offsetof(IrHeader, sessionInfoUpdate), 4);
            if (updAfter == upd) {
                lastInfoUpdate = upd;
                std::string idx = YamlValue(y, "DriverCarIdx");
                redline = atof(YamlValue(y, "DriverCarRedLine").c_str());
                std::string carName, carClass;
                if (!idx.empty()) {
                    std::string tag = "CarIdx: " + idx + "\n";
                    size_t p = 0, at = std::string::npos;
                    while ((p = y.find(tag, p)) != std::string::npos) {
                        if (p >= 2 && y[p - 2] == '-') { at = p; break; } // "- CarIdx: N" list entry
                        p += tag.size();
                    }
                    if (at != std::string::npos) {
                        size_t end = y.find("CarIdx: ", at + tag.size());
                        carName = YamlValue(y, "CarScreenName", at, end);
                        carClass = YamlValue(y, "CarClassShortName", at, end);
                    }
                }
                if (!carName.empty()) {
                    // Prefixed so auto-tune's per-car memory never mixes an iRacing car with an LMU one.
                    std::string c = "iRacing " + carName;
                    if (strncmp(s.car, c.c_str(), sizeof(s.car)) != 0) { derive.Reset(); lead.Reset(); }   // learned per car
                    strncpy_s(s.car, c.c_str(), _TRUNCATE);
                }
                strncpy_s(s.carClass, carClass.c_str(), _TRUNCATE);
            }
        }

        // ---- newest telemetry row ----
        int best = -1, bestTick = INT_MIN;
        for (int i = 0; i < h.numBuf && i < 4; ++i) if (h.varBuf[i].tickCount > bestTick) { bestTick = h.varBuf[i].tickCount; best = i; }
        bool newRow = false;
        if (best >= 0 && bestTick != lastTick && inMap(h.varBuf[best].bufOffset, h.bufLen)) {
            memcpy(row.data(), base + h.varBuf[best].bufOffset, h.bufLen);
            int tickAfter; memcpy(&tickAfter, base + offsetof(IrHeader, varBuf) + best * 16, 4);
            if (tickAfter == bestTick) { lastTick = bestTick; newRow = true; }  // else torn: try again next ms
        }

        if (newRow) {
            ++telemCount;
            if (frameQpc) period = Clamp(0.8 * period + 0.2 * ((now - frameQpc) / QpcFreq()), 1.0 / 120, 1.0 / 30);
            frameQpc = now;

            double speed = ReadVar(row, vSpeed);
            double angRight = -ReadVar(row, vAng) * RAD2DEG;  // iRacing: + = left
            // torque samples (raw sign)
            if (vTqST.ok() && vTqST.count > 1) {
                nSamples = std::min(vTqST.count, 6);
                for (int i = 0; i < nSamples; ++i) samples[i] = ReadVar(row, vTqST, i);
            } else { nSamples = 1; samples[0] = ReadVar(row, vTq); }
            played = 0;

            // ---- learn / check the torque direction from cornering ----
            // Self-aligning torque pushes the wheel back toward centre, so in a corner, torque in
            // "+ pushes right" units has the opposite sign to the steering angle.
            double raw = samples[nSamples - 1];
            bool onTrack = ReadVar(row, vOnTrack) > 0.5 && ReadVar(row, vReplay) < 0.5;
            if (onTrack && speed > 15.0 && fabs(angRight) > 4.0 && fabs(raw) > 1.0) {
                // vote +1: raw torque already opposes the angle (so + pushes right)
                vote += ((raw > 0) != (angRight > 0)) ? 1 : -1; ++votes;
                int sign = irSign_;
                if (sign == 0 && votes >= 300) {            // ~5 s of cornering
                    double c = (double)vote / votes;
                    if (fabs(c) > 0.6) irSign_ = c > 0 ? 1 : -1;
                    vote = votes = 0;
                } else if (sign != 0 && votes >= 600) {      // keep checking: ~10 s windows
                    double c = (double)vote / votes * sign;
                    if (c < -0.6) irSign_ = 0;               // clearly wrong: mute and learn again
                    vote = votes = 0;
                }
            }
            int sign = irSign_;
            s.torqueSignKnown = sign != 0;
            s.signLearn = sign != 0 ? 1.f : std::min(1.f, votes / 300.f);
            for (int i = 0; i < nSamples; ++i) samples[i] *= sign;  // 0 while unknown -> no base torque

            // ---- lead: learn this frame, predict across the next one (irlead.h) ----
            {
                double steer = -ReadVar(row, vAng);     // rad, + = right (same frame as the signed torque)
                double lon = ReadVar(row, vLon);
                leadFed = onTrack && sign != 0 && nSamples == IrLead::kSub;
                if (!leadFed) { lead.Reset(); leadPrev = false; }
                else {
                    double aux[IrLead::kAux] = {
                        steer, leadPrev ? (steer - leadSteer) / period : 0.0,
                        vVy.ok() ? ReadVar(row, vVy) : 0.0, leadPrev ? (lon - leadLon) / period : 0.0 };
                    lead.Frame(samples, nSamples, aux);
                    leadPrev = true;
                }
                leadSteer = steer; leadLon = lon;
            }

            ++physFrame;
            s.valid = true;
            s.onTrack = onTrack;
            s.physFrame = physFrame; s.physQpc = now;
            s.elapsed = ReadVar(row, vTime);
            s.speedMs = speed;
            s.rpm = ReadVar(row, vRpm);
            s.maxRpm = redline;
            s.gear = (int)ReadVar(row, vGear);
            s.throttle = ReadVar(row, vThr);
            s.brake = ReadVar(row, vBrk);
            s.absActive = ReadVar(row, vAbs) > 0.5;
            s.gameFfbTorque = (float)(ReadVar(row, vPct) * sign);
            s.gameSteerDeg = (float)angRight;
            // SteeringWheelAngleMax is the car's FULL lock-to-lock. Measured 2026-12-01 (CTS-V, 17.66 rad):
            // at full lock the steering angle stopped at exactly +-8.83 rad, half of it. Reading it as
            // the half-lock (as before) doubled the lock to ~2000 deg, so the bump stop never engaged.
            double maxRad = ReadVar(row, vAngMax);
            s.carLockDeg = maxRad > 0.5 ? (float)(maxRad * RAD2DEG) : 0.f;
            s.physSteerRangeDeg = s.carLockDeg;
            // Road feel: suspension movement stands in for LMU's tyre deflection (the engine high-passes
            // it and uses the left-right difference). Scaled down: the shocks travel further than a tyre squashes.
            for (int w = 0; w < 4; ++w) s.vertDefl[w] = vShock[w].ok() ? 0.5 * ReadVar(row, vShock[w]) : 0.0;
            // Slip angles, driven-wheel speed and kerbs: derived (irderive.h), since iRacing doesn't publish them.
            IrFrame f;
            f.vx = ReadVar(row, vVx); f.vy = ReadVar(row, vVy); f.yawRate = ReadVar(row, vYaw);
            f.steerRad = ReadVar(row, vAng); f.speed = speed; f.latAccel = ReadVar(row, vLat);
            f.throttle = s.throttle; f.brake = s.brake; f.clutch = vClutch.ok() ? ReadVar(row, vClutch) : 1.0;
            f.rpm = s.rpm; f.gear = s.gear;
            f.material = vSurf.ok() ? (int)ReadVar(row, vSurf) : 0;
            for (int w = 0; w < 4; ++w) f.rumble[w] = ReadVar(row, vRumble[w]);
            if (!vVx.ok() || !vVy.ok() || !vYaw.ok()) f.vx = f.vy = f.yawRate = 0;   // nothing to derive slip from
            derive.Frame(f, period, s);
            // Impacts: no impact event in iRacing; a sudden jump in horizontal g within one frame is a hit.
            double lat = ReadVar(row, vLat), lon = ReadVar(row, vLon);
            if (haveAcc && onTrack) {
                double jumpG = sqrt((lat - lastLat) * (lat - lastLat) + (lon - lastLon) * (lon - lastLon)) / 9.81;
                if (jumpG > 1.5) {
                    double amp = Clamp(0.15 + (jumpG - 1.5) / 6.0, 0.15, 1.0);
                    s.lastImpactET = s.elapsed;
                    s.lastImpactMag = pow(10.0, 5.0 * amp) - 1.0; // RealFeel maps log10(1+mag)/5 back to amp
                }
            }
            lastLat = lat; lastLon = lon; haveAcc = vLat.ok();
        }

        // ---- play out the torque samples across the frame ----
        if (nSamples > 0 && played < nSamples) {
            int due = 1 + (int)((now - frameQpc) / QpcFreq() / (period / nSamples));
            due = Clamp(due, 1, nSamples);
            if (due > played || newRow) {
                ++played;   // one at a time, in order: a late wake-up doesn't drop a sample
                s.shaftTorqueNm = leadFed ? lead.Play(played - 1, irLead_, 5.0) : samples[played - 1];
                ++frame; ++torqueCount; s.frame = frame; s.recvQpc = now;
                Publish(s);
            }
        } else if (newRow) Publish(s);

        double dt = (now - rateT0) / QpcFreq();
        if (dt >= 1.0) { telemHz_ = telemCount / dt; ffbHz_ = torqueCount / dt; telemCount = torqueCount = 0; rateT0 = now; }
    }

    if (timer) CloseHandle(timer);
    UnmapViewOfFile(base);
    CloseHandle(map);
    connected_ = false;
    s.onTrack = false; s.valid = false; Publish(s);
    return true;
}
