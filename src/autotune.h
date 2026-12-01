#pragma once
#include <string>
#include <vector>
#include "settings.h"
#include "telemetry.h"

// Live auto-tuning, learned and saved per car (autotune.ini in the settings folder):
//  1. Auto strength   : torque reference from the car's real peak torques (p98)
//  2. Wobble guard    : detects self-oscillation of the wheel and adds damping until it stops
//  3. Understeer onset: front slip angle where steering torque (per unit load) peaks
//  4. Oversteer thresh: normal rear-minus-front slip in clean corners (p90) + margin
struct AutoTuneStatus {
    std::wstring car;
    bool  refLearned = false;  float refNm = 0, p98Nm = 0;  int refSamples = 0;
    bool  usLearned = false;   float usOnsetDeg = 6.f;
    bool  osLearned = false;   float osDeadbandDeg = 1.f;
    float wobbleBoost = 0;     int wobbleEvents = 0;
};

class AutoTune {
public:
    ~AutoTune() { Save(); }
    void SetCar(const char* carName);                 // loads saved values for this car
    void OnFrame(const TelemSnap& t, double steerDeg, double steerVel, double frontSA, double rearSA);
    double TickWobble(double steerVelDps, double dt, bool active);   // returns extra damping (0..1)
    void ResetCar();
    void Save();

    // current values (fall back to defaults until learned)
    double RefNm(double manual) const { return refLearned_ ? refNm_ : manual; }
    bool RefLearned() const { return refLearned_; }
    // Pre-gain level the car's p98 torque is mapped to. 1.9 reproduces the hand-tuned
    // 40 Nm reference on the McLaren GT3 (measured p98 = 75.6 Nm in the 2026-11-29 log)
    // that the driver approved, so every other car is scaled to feel equally strong (LMU).
    static constexpr double kPeakNorm = 1.9;
    double UsOnsetDeg() const { return usOnset_; }
    double OsDeadbandDeg() const { return osDeadband_; }
    int SlipDir() const { return slipDir_; }
    void SetSlipDir(int d) { if (d != slipDir_) { slipDir_ = d; dirty_ = true; } }
    AutoTuneStatus Status() const;

private:
    void Load();
    void UpdateRef();
    void UpdateUndersteer();
    void UpdateOversteer();

    std::string car_;
    bool dirty_ = false;
    int frames_ = 0;
    double lastSaveFrames_ = 0;

    // 1. strength
    std::vector<float> torque_;  size_t torquePos_ = 0;
    bool refLearned_ = false; double refNm_ = 40, refTarget_ = 40, p98_ = 0;
    // 3. understeer: binned torque/load vs front slip angle (0.5 deg bins, 0..15 deg)
    static const int kBins = 30;
    double usSum_[kBins] = {}; int usCnt_[kBins] = {};
    bool usLearned_ = false; double usOnset_ = 6.0;
    // 4. oversteer
    std::vector<float> osDiff_; size_t osPos_ = 0;
    bool osLearned_ = false; double osDeadband_ = 1.0;
    // slide direction (owned by RealFeel, persisted here)
    int slipDir_ = 0;
    // 2. wobble
    double wobBoost_ = 0; int wobEvents_ = 0;
    int velSign_ = 0; double halfT_ = 0, peakVel_ = 0, prevPeak_ = 0; int regularHalves_ = 0;
};
