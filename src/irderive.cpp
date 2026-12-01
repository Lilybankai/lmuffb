#include "irderive.h"
#include <algorithm>
#include <cmath>

namespace {
template <class T> T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Rolling buffer: add a sample; once `minN` are in, recompute the median every `every` samples.
// The median keeps a minority of odd samples (a slide while learning the ratio, a wheelspin
// while learning a gear) from moving the result.
void Learn(std::vector<float>& buf, size_t& pos, int& fresh, double& out, float v, size_t cap, size_t minN, int every) {
    if (buf.size() < cap) buf.push_back(v);
    else { buf[pos] = v; pos = (pos + 1) % cap; }
    if (buf.size() >= minN && (++fresh >= every || out <= 0)) {
        fresh = 0;
        std::vector<float> c(buf);
        std::nth_element(c.begin(), c.begin() + c.size() / 2, c.end());
        out = c[c.size() / 2];
    }
}
} // namespace

unsigned char IrDerive::SurfaceCode(int m) {
    if (m >= 11 && m <= 14) return 5;                                   // Rumble1-4
    if ((m >= 15 && m <= 18) || m == 26 || m == 27) return 2;           // Grass1-4, Grasscrete, Astroturf
    if (m == 7 || m == 8 || (m >= 19 && m <= 23)) return 3;             // RacingDirt, Dirt1-4, Sand
    if (m == 24 || m == 25) return 4;                                   // Gravel1-2
    return 0;
}

void IrDerive::Frame(const IrFrame& f, double dt, TelemSnap& s) {
    // ---- surfaces: the car's material, then any tyre iRacing says is on a rumble strip ----
    unsigned char code = SurfaceCode(f.material);
    for (int w = 0; w < 4; ++w) s.surface[w] = f.rumble[w] > 0.5 ? 5 : code;

    // ---- steering ratio (x wheelbase), from gentle cornering ----
    // Kinematic: yaw = vx * roadAngle / L, roadAngle = steer / ratio  ->  ratio * L = steer * vx / yaw.
    // Only at low lateral g, where the tyres barely slip, so the estimate isn't bent by understeer.
    if (f.speed > 20 && fabs(f.latAccel) < 3 && fabs(f.steerRad) > 0.08 && fabs(f.yawRate) > 0.03
        && f.steerRad * f.yawRate > 0) {
        double v = f.steerRad * f.vx / f.yawRate;
        if (v > 20 && v < 200)                       // ratio 7..74 on a 2.7 m car: anything else is noise
            Learn(ratioBuf_, ratioPos_, ratioNew_, ratioL_, (float)v, 600, 300, 60);
    }

    // ---- RPM per m/s for each gear, while the drive is locked to the road ----
    if (f.gear != lastGear_) { lastGear_ = f.gear; sinceShift_ = 0; }
    else sinceShift_ += dt;
    const bool g = f.gear >= 1 && f.gear < kGears;
    const bool connected = g && f.clutch > 0.95 && sinceShift_ > 0.5 && f.rpm > 1000;
    if (connected && f.speed > 8 && f.brake < 0.05 && fabs(f.latAccel) < 5 && f.throttle > 0.05)
        Learn(gearBuf_[f.gear], gearPos_[f.gear], gearNew_[f.gear], gear_[f.gear], (float)(f.rpm / f.vx), 240, 120, 30);

    // ---- axle velocities -> per-wheel ground velocity (wheel frame) ----
    for (int w = 0; w < 4; ++w) { s.latGroundVel[w] = 0; s.lonGroundVel[w] = 0; }
    if (ratioL_ > 0 && f.vx > 3) {
        const double a = 0.5 * kWheelbaseM, b = 0.5 * kWheelbaseM;
        const double delta = f.steerRad * kWheelbaseM / ratioL_;          // road-wheel angle, + = left
        const double vyf = f.vy + f.yawRate * a, vyr = f.vy - f.yawRate * b;
        const double cs = cos(delta), sn = sin(delta);
        for (int w = 0; w < 2; ++w) {
            s.latGroundVel[w] = vyf * cs - f.vx * sn;
            s.lonGroundVel[w] = f.vx * cs + vyf * sn;
        }
        for (int w = 2; w < 4; ++w) { s.latGroundVel[w] = vyr; s.lonGroundVel[w] = f.vx; }
    } else {
        for (int w = 0; w < 4; ++w) s.lonGroundVel[w] = f.vx;
    }

    // ---- driven-wheel speed (rears; radius 1 so wheelRot is the surface speed in m/s) ----
    // Front wheel speed isn't recoverable, so front lock-ups stay off in iRacing. Rears only when
    // the drive is connected and off the brakes: a downshift blip or a declutch isn't wheelspin.
    for (int w = 0; w < 4; ++w) { s.wheelRot[w] = 0; s.radiusM[w] = 0; }
    if (connected && sinceShift_ > 0.3 && f.brake < 0.05 && gear_[f.gear] > 0) {
        double wheelMs = f.rpm / gear_[f.gear];
        for (int w = 2; w < 4; ++w) { s.wheelRot[w] = wheelMs; s.radiusM[w] = 1.0; }
    }
}
