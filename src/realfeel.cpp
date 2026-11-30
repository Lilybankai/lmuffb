#include "realfeel.h"
#include <cmath>
#include <algorithm>

static const double PI = 3.14159265358979323846;
static const double RAD2DEG = 180.0 / PI;
template <class T> static T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

void RealFeel::Reset() { *this = RealFeel(); }

double RealFeel::Noise() {
    rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
    return (rng_ / 4294967295.0) * 2.0 - 1.0;
}

void RealFeel::OnFrame(const TelemSnap& t, double steerDeg) {
    speed_ = t.speedMs;

    // ---- slip angles (deg) from contact-patch ground velocity ----
    auto sa = [&](int w) {
        double lon = std::max(fabs(t.lonGroundVel[w]), 3.0);
        return atan2(fabs(t.latGroundVel[w]), lon) * RAD2DEG;
    };
    frontSA_ = 0.5 * (sa(0) + sa(1));
    rearSA_ = 0.5 * (sa(2) + sa(3));
    rearLat_ = 0.5 * (t.latGroundVel[2] + t.latGroundVel[3]);

    // ---- learn which sign of rear lateral velocity means "outward of the turn" ----
    // In a steady corner (no oversteer) the rear always drifts slightly outward, so
    // sign(rearLat) vs sign(steer) tells us the telemetry convention. No guessing.
    if (speed_ > 15.0 && fabs(steerDeg) > 4.0 && fabs(rearLat_) > 0.15 && rearSA_ < frontSA_ + 0.3 && slipDir_ == 0) {
        learnAcc_ += (rearLat_ > 0) == (steerDeg > 0) ? 1.0 : -1.0;
        ++learnN_;
        if (learnN_ >= 300) { // ~3 s of cornering
            double c = learnAcc_ / learnN_;
            if (fabs(c) > 0.6) slipDir_ = c > 0 ? 1 : -1;
            else { learnAcc_ = 0; learnN_ = 0; } // inconsistent, start over
        }
    }

    // ---- lock-ups / wheelspin from wheel speed vs ground speed ----
    auto slipRatio = [&](int w) {
        if (t.radiusM[w] < 0.1) return 0.0;
        double ground = fabs(t.lonGroundVel[w]);
        double wheel = fabs(t.wheelRot[w]) * t.radiusM[w];
        return (wheel - ground) / std::max(ground, 3.0);
    };
    double srF = std::min(slipRatio(0), slipRatio(1));
    double srR = std::min(slipRatio(2), slipRatio(3));
    double srRmax = std::max(slipRatio(2), slipRatio(3));
    lockAmt_ = 0;
    if (speed_ > 5.0 && t.brake > 0.05 && !t.absActive) {
        lockAmt_ = Clamp((-srF - 0.12) / 0.4, 0.0, 1.0) + 0.5 * Clamp((-srR - 0.12) / 0.4, 0.0, 1.0);
        lockAmt_ = std::min(lockAmt_, 1.0);
    }
    spinAmt_ = (t.throttle > 0.1 && speed_ > 1.0) ? Clamp((srRmax - 0.10) / 0.5, 0.0, 1.0) : 0.0;

    // ---- surfaces (fronts count fully, rears 40%) ----
    grass_ = dirt_ = gravel_ = 0;
    const double wgt[4] = { 0.5, 0.5, 0.2, 0.2 };
    for (int w = 0; w < 4; ++w) {
        switch (t.surface[w]) {
        case 2: grass_ += wgt[w]; break;
        case 3: dirt_ += wgt[w]; break;
        case 4: gravel_ += wgt[w]; break;
        }
    }
    surfName_ = gravel_ > 0.3 ? L"gravel" : dirt_ > 0.3 ? L"dirt" : grass_ > 0.3 ? L"grass"
              : (t.surface[0] == 5 || t.surface[1] == 5) ? L"kerb" : (t.surface[0] == 1 ? L"wet" : L"asphalt");

    // ---- impacts ----
    if (firstFrame_) { lastImpactET_ = t.lastImpactET; firstFrame_ = false; }
    if (t.lastImpactET > lastImpactET_ + 1e-6) {
        lastImpactET_ = t.lastImpactET;
        if (t.elapsed - t.lastImpactET < 0.5) {
            impactAmp_ = Clamp(log10(1.0 + t.lastImpactMag) / 5.0, 0.15, 1.0);
            impactEnv_ = 1.0; phImp_ = 0;
        }
    }
}

RealFeelOut RealFeel::Tick(const Settings& s, double dt, double usOnsetDeg, double osDeadbandDeg) {
    RealFeelOut o;
    o.frontSlipDeg = frontSA_; o.rearSlipDeg = rearSA_;
    o.slipDirLearned = slipDir_;
    o.learnProgress = slipDir_ ? 1.f : std::min(1.f, learnN_ / 300.f);
    o.surfaceName = surfName_;

    // ---- Oversteer cue: rear slip angle exceeding front -> pull toward counter-steer ----
    double over = speed_ > 8.0 ? Clamp((rearSA_ - frontSA_ - osDeadbandDeg) / 6.0, 0.0, 1.0) : 0.0;
    double cueTarget = 0;
    if (slipDir_ != 0 && over > 0) {
        // slipDir is learned so that rearLat*slipDir > 0 in a RIGHT-hand corner (tail drifts left).
        // Tail sliding out of a right-hander -> counter-steer is LEFT (negative "right" force).
        double counterSteerRight = (rearLat_ * slipDir_ > 0) ? -1.0 : 1.0;
        cueTarget = counterSteerRight * over * 0.35 * s.oversteerCue;
    }
    cueS_ += Clamp(dt / 0.03, 0.0, 1.0) * (cueTarget - cueS_); // 30 ms smoothing
    o.cueRight = cueS_; o.oversteer = over;

    // ---- Understeer drop-off: fronts past peak-grip slip angle -> lighter wheel ----
    double under = speed_ > 8.0 ? Clamp((frontSA_ - usOnsetDeg) / 5.0, 0.0, 1.0) : 0.0;
    underS_ += Clamp(dt / 0.05, 0.0, 1.0) * (under - underS_);
    o.understeer = underS_;
    double scale = 1.0 - 0.5 * s.understeer * underS_;

    // ---- Surfaces: loose surfaces feel lighter and rumble ----
    double loose = Clamp(grass_ + dirt_ + gravel_, 0.0, 1.0);
    scale *= 1.0 - 0.25 * s.surfaceFx * loose;
    double spd = Clamp(speed_ / 30.0, 0.2, 1.0);
    double w = Noise();
    // two-stage low-pass -> rumble band. Gravel is coarser/stronger than grass.
    double fc = gravel_ > dirt_ && gravel_ > grass_ ? 28.0 : dirt_ > grass_ ? 18.0 : 12.0;
    double a = Clamp(2 * PI * fc * dt, 0.0, 1.0);
    n1_ += a * (w - n1_); n2_ += a * (n1_ - n2_);
    double mix = std::min(1.0, 0.25 * grass_ + 0.35 * dirt_ + 0.5 * gravel_);
    double surf = n2_ * 3.0 * spd * s.surfaceFx * mix;
    o.surface = surf;

    // ---- Lock-ups (22 Hz judder) and wheelspin (32 Hz buzz) ----
    phLock_ = fmod(phLock_ + 2 * PI * 22.0 * dt, 2 * PI);
    phSpin_ = fmod(phSpin_ + 2 * PI * 32.0 * dt, 2 * PI);
    double lock = s.lockups * 0.10 * lockAmt_ * (sin(phLock_) >= 0 ? 1.0 : -1.0) * 0.7;
    double spin = s.wheelspin * 0.05 * spinAmt_ * sin(phSpin_);
    o.lock = lockAmt_; o.spin = spinAmt_;

    // ---- Impacts: short 15 Hz burst, ~120 ms ----
    double imp = 0;
    if (impactEnv_ > 0) {
        phImp_ += 2 * PI * 15.0 * dt;
        imp = s.impacts * 0.5 * impactAmp_ * impactEnv_ * sin(phImp_);
        impactEnv_ = std::max(0.0, impactEnv_ - dt / 0.12);
    }
    o.impact = imp;

    o.baseScale = scale;
    o.vib = surf + lock + spin + imp;
    return o;
}
