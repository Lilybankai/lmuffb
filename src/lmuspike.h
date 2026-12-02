#pragma once
// LMU: spike limiter for the 100 Hz steering shaft torque.
//
// LMU publishes the shaft torque at 100 Hz as point samples of its 400 Hz physics, so vibration
// above 50 Hz (kerbs, bumps) folds down into single-frame spikes: on a lap of wet Sebring in the
// 911 GT3 R, ~0.4 a second, 20-50 Nm tall on a signal whose p98 is ~25 Nm.
//
// The old handling averaged the last two frames. That halves every spike, but it also delays the
// whole torque by half a frame (5 ms) and dulls the road detail at 15-45 Hz.
//
// The limiter instead lets each frame move by at most kSigma x the running rms frame-to-frame step
// (robust, ~1 s memory). Ordinary steering, load and road changes pass untouched, so the torque
// keeps its timing; only the outlier steps are cut. If the next frame stays at the new level, it
// was a real step and is let through whole (one frame late), so a calm straight can't slow it down.
// Measured on Carl's 2026-12-02 recording (docs/lmu-signal.md): body delay 15.0 -> 11.8 ms, error vs
// the on-time torque 1.42 -> 1.24 Nm, 99.9th-percentile frame step 12.9 -> 12.5 Nm, same detail.
//
// amount (Settings::lmuSpikeLimiter) blends the two: 0 = the old 2-frame average, exactly.
class LmuSpike {
public:
    static constexpr double kSigma = 2.0;       // allowed step, in running-rms steps
    static constexpr double kTauS = 1.0;        // memory of the running rms (s)
    static constexpr double kMinSigmaNm = 0.5;  // floor, so a calm straight can't freeze the torque
    static constexpr double kInitSigmaNm = 2.0;

    void Reset() { have_ = false; }
    // One telemetry frame (dt seconds since the previous one). Returns the base torque to play.
    double Push(double nm, double amount, double dt = 0.01);
    bool Limiting() const { return limiting_; }  // the last frame was cut
    double Sigma() const;

private:
    bool have_ = false, limiting_ = false;
    double prev_ = 0, y_ = 0, var_ = 0;
};
