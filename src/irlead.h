#pragma once
// iRacing: take the one-frame delay out of the 360 Hz steering torque.
//
// iRacing hands over six 360 Hz torque samples per 60 Hz frame, all at once, and the newest of them
// is "now". Playing them back in order (oldest first, as MyFFB did) puts every sample one frame
// (16.7 ms) behind the car, which with your hands on the wheel reads as a rubbery, springy centre.
//
// Instead, at each of the frame's six playout ticks we play an estimate of the torque one frame
// later than the sample that would have played: tick k plays "newest + (k + 1) ticks". That needs a
// short extrapolation past the newest sample. It comes from a small bank of adaptive linear
// predictors (one per extrapolation depth, 1..6 ticks), each trained every frame by normalised LMS
// on what just happened: the torque history plus a few telemetry channels that lead the torque
// (steering angle and speed, the car's sideways velocity, the rate of change of longitudinal g).
// Each predictor starts as "no change" and learns the car within seconds.
//
// Amount blends between the old playout (0) and the full lead (1). At 1 the predicted change is
// re-expanded 1.5x (a least-squares predictor errs on the cautious side) and smoothed above ~30 Hz,
// so the lead moves the weight earlier without adding buzz to the road and tyre detail. The
// correction is clamped so a bad prediction can never add more than a few Nm.
//
// Tuned and checked offline on recorded drives before use: see docs/iracing-lead.md.

class IrLead {
public:
    static constexpr int kSub = 6;      // 360 Hz samples per 60 Hz frame
    static constexpr int kAux = 4;      // steer angle, steer rate, sideways velocity, longitudinal g rate

    IrLead() { Reset(); }
    void Reset();
    // Once per telemetry frame: the frame's six samples (oldest..newest, Nm, already signed) and the
    // aux channels in physical units: steer (rad), steer rate (rad/s), VelocityY (m/s), d(LongAccel)/dt (m/s^3).
    void Frame(const double* samples, int n, const double aux[kAux]);
    // Torque to play at sub-tick k (0..5) of the current frame. Call once per playout tick (360 Hz).
    double Play(int k, double amount, double limitNm);
    bool Ready() const { return valid_; }

private:
    static constexpr int kTaps = 24, kAuxTaps = 6, kFeat = kTaps + kAux * kAuxTaps + 1, kHist = 64;
    static constexpr double kMu = 0.25;        // LMS step size
    static constexpr double kExpand = 1.5;     // re-expansion of the predicted change at amount 1
    static constexpr double kSmoothHz = 30.0;  // the correction is low-passed at this frequency
    void Features(long long anchor, double* f) const;

    double hist_[kHist] = {};
    double aux_[kAux][kHist] = {};
    long long count_ = 0;
    double w_[kSub][kFeat] = {};
    double pred_[kSub] = {};
    double cur_[kSub] = {};
    double smoothDelta_ = 0;
    bool valid_ = false;
};
