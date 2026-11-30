#pragma once
#include <cstdint>
#include "settings.h"
#include "telemetry.h"

// Real-car feel effects on top of the AC EVO model:
//   oversteer cue, understeer drop-off, lock-ups, wheelspin, surface texture, impacts.
//
// Outputs (all pre-gain, like the other effects):
//   baseScale : multiply the steering torque by this (understeer + loose surfaces make it lighter)
//   vib       : sign-agnostic vibration, added to the torque
//   cueRight  : directional force toward counter-steer, in "turns the wheel RIGHT" units
struct RealFeelOut {
    double baseScale = 1.0, vib = 0.0, cueRight = 0.0;
    // diagnostics
    double frontSlipDeg = 0, rearSlipDeg = 0, oversteer = 0, understeer = 0;
    double lock = 0, spin = 0, surface = 0, impact = 0;
    int slipDirLearned = 0;   // 0 learning, +1/-1 learned
    float learnProgress = 0;  // 0..1
    const wchar_t* surfaceName = L"asphalt";
};

class RealFeel {
public:
    // Call once per new telemetry frame.
    void OnFrame(const TelemSnap& t, double steerDeg);
    // Call every engine tick. Thresholds come from AutoTune (per car) or defaults.
    RealFeelOut Tick(const Settings& s, double dt, double usOnsetDeg = 6.0, double osDeadbandDeg = 1.0);
    void Reset();
    int SlipDir() const { return slipDir_; }
    void SetSlipDir(int d) { slipDir_ = d; if (d) { learnAcc_ = 0; learnN_ = 0; } }
    double FrontSA() const { return frontSA_; }
    double RearSA() const { return rearSA_; }
private:
    double Noise();
    // per-frame targets
    double frontSA_ = 0, rearSA_ = 0, rearLat_ = 0, speed_ = 0;
    double lockAmt_ = 0, spinAmt_ = 0;
    double grass_ = 0, dirt_ = 0, gravel_ = 0;
    const wchar_t* surfName_ = L"asphalt";
    // slip direction learning (rear lateral velocity vs steering in steady corners)
    double learnAcc_ = 0; int learnN_ = 0; int slipDir_ = 0;
    // impacts
    double lastImpactET_ = -1, impactEnv_ = 0, impactAmp_ = 0, phImp_ = 0;
    bool firstFrame_ = true;
    // oscillators / noise
    double phLock_ = 0, phSpin_ = 0, n1_ = 0, n2_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
    // smoothed outputs
    double cueS_ = 0, underS_ = 0;
};
