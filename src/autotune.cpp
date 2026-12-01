#include "autotune.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

template <class T> static T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Pre-gain level the car's p98 torque is mapped to. 1.9 reproduces the hand-tuned
// 40 Nm reference on the McLaren GT3 (measured p98 = 75.6 Nm in the 2026-11-29 log)
// that the driver approved, so every other car is scaled to feel equally strong.
static const double kPeakNorm = 1.9;
static const size_t kTorqueN = 6000;  // ~60 s of driving at 100 Hz
static const size_t kOsN = 3000;      // ~30 s of cornering

static std::wstring IniPath() { return SettingsDir() + L"autotune.ini"; }   // next to myffb.ini
static std::wstring Section(const std::string& car) {
    std::wstring s;
    for (char c : car) s += (c == '[' || c == ']' || c == '=') ? L'_' : (wchar_t)(unsigned char)c;
    return s.empty() ? L"unknown" : s;
}
static double RdD(const std::wstring& sec, const wchar_t* k, double def) {
    wchar_t b[64];
    GetPrivateProfileStringW(sec.c_str(), k, L"", b, 64, IniPath().c_str());
    return b[0] ? _wtof(b) : def;
}
static void WrD(const std::wstring& sec, const wchar_t* k, double v) {
    wchar_t b[64]; swprintf(b, 64, L"%.4f", v);
    WritePrivateProfileStringW(sec.c_str(), k, b, IniPath().c_str());
}

void AutoTune::SetCar(const char* carName) {
    std::string c(carName ? carName : "");
    if (c == car_) return;
    Save();
    *this = AutoTune();
    car_ = c;
    Load();
}

void AutoTune::Load() {
    if (car_.empty()) return;
    auto sec = Section(car_);
    double ref = RdD(sec, L"refNm", 0);
    if (ref > 1) { refLearned_ = true; refNm_ = refTarget_ = ref; p98_ = RdD(sec, L"p98Nm", 0); }
    double us = RdD(sec, L"usOnsetDeg", 0);
    if (us > 0.5) { usLearned_ = true; usOnset_ = us; }
    double os = RdD(sec, L"osDeadbandDeg", 0);
    if (os > 0.05) { osLearned_ = true; osDeadband_ = os; }
    slipDir_ = (int)RdD(sec, L"slipDir", 0);
}

void AutoTune::Save() {
    if (car_.empty() || !dirty_) return;
    auto sec = Section(car_);
    if (refLearned_) { WrD(sec, L"refNm", refTarget_); WrD(sec, L"p98Nm", p98_); }
    if (usLearned_) WrD(sec, L"usOnsetDeg", usOnset_);
    if (osLearned_) WrD(sec, L"osDeadbandDeg", osDeadband_);
    WrD(sec, L"slipDir", slipDir_);
    dirty_ = false;
}

void AutoTune::ResetCar() {
    if (!car_.empty()) WritePrivateProfileStringW(Section(car_).c_str(), nullptr, nullptr, IniPath().c_str());
    std::string c = car_;
    *this = AutoTune();
    car_ = c;
}

void AutoTune::OnFrame(const TelemSnap& t, double steerDeg, double steerVel, double frontSA, double rearSA) {
    if (!t.onTrack) return;
    ++frames_;
    double speed = t.speedMs;

    // 1. strength: torque samples while actually driving
    if (speed > 20.0) {
        if (torque_.size() < kTorqueN) torque_.push_back((float)fabs(t.shaftTorqueNm));
        else { torque_[torquePos_] = (float)fabs(t.shaftTorqueNm); torquePos_ = (torquePos_ + 1) % kTorqueN; }
    }

    bool steady = speed > 20.0 && fabs(steerVel) < 60.0 && t.brake < 0.1;

    // 3. understeer: torque per unit front load, binned by front slip angle.
    // iRacing publishes no tyre load: there the curve is torque alone (its peak is still the
    // onset), with the front slip angle derived from the car's velocity (irderive.h).
    const bool noLoad = t.sim == Sim::IRacing;
    double load = noLoad ? 1000.0 : t.load[0] + t.load[1];
    if (steady && (noLoad || load > 1000.0) && frontSA > 0.3) {
        int b = (int)(frontSA / 0.5);
        if (b >= 0 && b < kBins) { usSum_[b] += fabs(t.shaftTorqueNm) / load * 1000.0; ++usCnt_[b]; }
    }

    // 4. oversteer: rear-minus-front slip in clean cornering
    if (steady && fabs(steerDeg) > 4.0) {
        float d = (float)(rearSA - frontSA);
        if (osDiff_.size() < kOsN) osDiff_.push_back(d);
        else { osDiff_[osPos_] = d; osPos_ = (osPos_ + 1) % kOsN; }
    }

    if (frames_ % 200 == 0) { UpdateRef(); UpdateUndersteer(); UpdateOversteer(); } // every ~2 s
    if (frames_ - lastSaveFrames_ > 3000) { Save(); lastSaveFrames_ = frames_; }      // every ~30 s

    // strength moves slowly toward its target: max ~3%/s, never a sudden jump
    if (refLearned_) {
        double step = refNm_ * 0.0003; // per frame at 100 Hz
        refNm_ += Clamp(refTarget_ - refNm_, -step, step);
    }
}

void AutoTune::UpdateRef() {
    if (torque_.size() < 2000) return; // need ~20 s of driving first
    std::vector<float> v(torque_);
    size_t k = (size_t)(v.size() * 0.98);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    p98_ = v[k];
    double target = Clamp(p98_ / kPeakNorm, 5.0, 150.0);
    if (!refLearned_) { refNm_ = target; refLearned_ = true; }
    refTarget_ = target;
    dirty_ = true;
}

void AutoTune::UpdateUndersteer() {
    // Peak of the smoothed torque/load curve, with enough data on both sides of it.
    double sm[kBins] = {};
    for (int b = 1; b < kBins - 1; ++b) {
        if (usCnt_[b - 1] < 30 || usCnt_[b] < 30 || usCnt_[b + 1] < 30) continue;
        sm[b] = (usSum_[b - 1] / usCnt_[b - 1] + usSum_[b] / usCnt_[b] + usSum_[b + 1] / usCnt_[b + 1]) / 3.0;
    }
    int best = -1; double bestV = 0;
    for (int b = 1; b < kBins - 1; ++b) if (sm[b] > bestV) { bestV = sm[b]; best = b; }
    if (best < 0) return;
    // only trust it if we've seen the curve fall at least 10% after the peak
    bool fallsAfter = false;
    for (int b = best + 1; b < kBins - 1; ++b) if (sm[b] > 0 && sm[b] < bestV * 0.9) { fallsAfter = true; break; }
    if (!fallsAfter) return;
    double onset = Clamp((best + 0.5) * 0.5, 2.5, 12.0);
    usOnset_ = usLearned_ ? usOnset_ + 0.3 * (onset - usOnset_) : onset;
    usLearned_ = true; dirty_ = true;
}

void AutoTune::UpdateOversteer() {
    if (osDiff_.size() < 600) return; // ~6 s of clean cornering
    std::vector<float> v(osDiff_);
    size_t k = (size_t)(v.size() * 0.90);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    double db = Clamp((double)v[k] + 0.5, 0.3, 4.0);
    osDeadband_ = osLearned_ ? osDeadband_ + 0.3 * (db - osDeadband_) : db;
    osLearned_ = true; dirty_ = true;
}

// Wobble guard: the wheel swinging back and forth regularly at 3-10 Hz with steady or
// growing amplitude is self-oscillation (a driver's corrections aren't that regular).
double AutoTune::TickWobble(double vel, double dt, bool active) {
    if (!active) { velSign_ = 0; regularHalves_ = 0; }
    halfT_ += dt;
    peakVel_ = std::max(peakVel_, fabs(vel));
    int sgn = vel > 15.0 ? 1 : (vel < -15.0 ? -1 : 0);
    if (active && sgn != 0 && sgn != velSign_) {
        if (velSign_ != 0) {
            bool regular = halfT_ > 0.05 && halfT_ < 0.17;           // half-period for 3-10 Hz
            bool strong = peakVel_ > 40.0 && peakVel_ > prevPeak_ * 0.85; // not dying out
            regularHalves_ = (regular && strong) ? regularHalves_ + 1 : 0;
            if (regularHalves_ >= 6) {                               // 3 full cycles
                wobBoost_ = std::min(1.0, wobBoost_ + 0.15);
                ++wobEvents_; regularHalves_ = 0;
            }
        }
        prevPeak_ = peakVel_; peakVel_ = 0; halfT_ = 0; velSign_ = sgn;
    }
    if (halfT_ > 0.5) { regularHalves_ = 0; }
    wobBoost_ = std::max(0.0, wobBoost_ - dt * wobBoost_ * 0.07); // halves in ~10 s
    return wobBoost_;
}

AutoTuneStatus AutoTune::Status() const {
    AutoTuneStatus s;
    s.car = Section(car_);
    s.refLearned = refLearned_; s.refNm = (float)refNm_; s.p98Nm = (float)p98_; s.refSamples = (int)torque_.size();
    s.usLearned = usLearned_; s.usOnsetDeg = (float)usOnset_;
    s.osLearned = osLearned_; s.osDeadbandDeg = (float)osDeadband_;
    s.wobbleBoost = (float)wobBoost_; s.wobbleEvents = wobEvents_;
    return s;
}
