#pragma once
// iRacing: stand-ins for the per-wheel channels LMU publishes and iRacing doesn't.
//
// iRacing's live telemetry has no tyre slip, tyre load or wheel speeds, so without these the
// understeer/oversteer, wheelspin and auto-tune effects read zero. What it does publish:
//   - the car's own velocity (VelocityX forward, VelocityY + = left) and yaw rate (+ = left/CCW)
//   - the steering wheel angle (+ = left) and engine RPM per gear
//   - a rumble-strip pitch per tyre (TireLF_RumblePitch...), > 0 while that tyre is on a kerb
//
// From those, per frame:
//   - axle velocities from the bicycle model -> each wheel's lateral/longitudinal ground velocity,
//     the same quantity LMU's mLateralGroundVel / mLongitudinalGroundVel carry. The front axle
//     needs the road-wheel angle = steering angle / steering ratio; the ratio is learned from
//     gentle cornering (yaw rate = speed * road-wheel angle / wheelbase at low lateral g).
//   - driven-wheel speed from RPM / (RPM per m/s in this gear), learned per gear while the
//     clutch is in and nothing is slipping. Rear wheel speed above road speed = wheelspin.
//   - kerbs from the rumble pitch (the track material alone misses most of them: at Oulton
//     ~90% of the rumble frames were on surfaces tagged asphalt or paint).
// Conventions verified on a live capture (CTS-V, Oulton Park, 2026-12-01): LatAccel ~ VelocityX *
// YawRate (r = 0.96), steering angle and yaw rate share a sign, rumble on one tyre at a time.
// Nothing here is published until it has been learned: until then the fields stay at zero, which
// leaves those effects off, exactly as before.
#include <vector>
#include "telemetry.h"

struct IrFrame {
    double vx = 0, vy = 0, yawRate = 0;   // m/s, m/s (+ left), rad/s (+ left)
    double steerRad = 0;                  // steering wheel angle, + = left
    double speed = 0, latAccel = 0;       // m/s, m/s^2
    double throttle = 0, brake = 0, clutch = 1; // clutch: 1 = engaged (iRacing's sense)
    double rpm = 0; int gear = 0;
    int material = 0;                     // PlayerTrackSurfaceMaterial
    double rumble[4] = {};                // TireLF/RF/LR/RR_RumblePitch, Hz
};

class IrDerive {
public:
    // Assumed wheelbase and a 50/50 axle split: iRacing doesn't publish either. Only the
    // front/rear slip-angle split depends on them; the learned ratio absorbs the wheelbase.
    static constexpr double kWheelbaseM = 2.7;

    void Reset() { *this = IrDerive(); }
    // One telemetry frame (dt = time since the previous one). Writes latGroundVel, lonGroundVel,
    // wheelRot, radiusM and surface in `s`; leaves everything else alone.
    void Frame(const IrFrame& f, double dt, TelemSnap& s);

    bool   RatioKnown() const { return ratioL_ > 0; }
    double RatioTimesWheelbase() const { return ratioL_; }   // steering ratio * wheelbase (m)
    double GearRpmPerMs(int g) const { return g >= 1 && g < kGears ? gear_[g] : 0; }

    static unsigned char SurfaceCode(int material);          // iRacing material -> LMU surface code

private:
    static const int kGears = 10;
    std::vector<float> ratioBuf_; size_t ratioPos_ = 0; int ratioNew_ = 0;
    double ratioL_ = 0;
    std::vector<float> gearBuf_[kGears]; size_t gearPos_[kGears] = {}; int gearNew_[kGears] = {};
    double gear_[kGears] = {};
    int lastGear_ = 0; double sinceShift_ = 1e9;
};
