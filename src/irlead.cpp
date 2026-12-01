#include "irlead.h"
#include <algorithm>
#include <cmath>
#include <cstring>

// Aux channels are scaled into roughly the torque's range (Nm) so the shared LMS normalisation
// weighs them comparably with the torque taps.
static const double kAuxScale[IrLead::kAux] = { 10.0, 2.0, 2.0, 0.1 };

void IrLead::Reset() {
    memset(hist_, 0, sizeof(hist_));
    memset(aux_, 0, sizeof(aux_));
    memset(w_, 0, sizeof(w_));
    memset(pred_, 0, sizeof(pred_));
    memset(cur_, 0, sizeof(cur_));
    for (auto& w : w_) w[0] = 1.0;   // start as "no change from the newest sample"
    count_ = 0;
    smoothDelta_ = 0;
    valid_ = false;
}

void IrLead::Features(long long anchor, double* f) const {
    int j = 0;
    for (int t = 0; t < kTaps; ++t) f[j++] = hist_[(anchor - t) & (kHist - 1)];
    for (int a = 0; a < kAux; ++a)
        for (int t = 0; t < kAuxTaps; ++t) f[j++] = aux_[a][(anchor - t * kSub) & (kHist - 1)];
    f[j] = 10.0;   // bias: its weight learns a slowly varying offset
}

void IrLead::Frame(const double* samples, int n, const double aux[kAux]) {
    if (n != kSub) { valid_ = false; return; }   // no 360 Hz samples: nothing to lead
    for (int i = 0; i < kSub; ++i) {
        cur_[i] = samples[i];
        long long slot = count_ & (kHist - 1);
        hist_[slot] = samples[i];
        for (int a = 0; a < kAux; ++a) aux_[a][slot] = aux[a] * kAuxScale[a];
        ++count_;
    }
    // need the deepest feature (newest - depth - (kAuxTaps-1)*kSub, newest - depth - kTaps) in history
    if (count_ < kSub + kTaps + kAuxTaps * kSub) return;
    const long long newest = count_ - 1;
    const double truth = hist_[newest & (kHist - 1)];
    double f[kFeat];
    for (int d = 1; d <= kSub; ++d) {
        double* w = w_[d - 1];
        // learn: what would this depth have predicted for the sample that just arrived?
        Features(newest - d, f);
        double dot = 0, norm = 1e-3;
        for (int j = 0; j < kFeat; ++j) { dot += w[j] * f[j]; norm += f[j] * f[j]; }
        double step = kMu * (truth - dot) / norm;
        for (int j = 0; j < kFeat; ++j) w[j] += step * f[j];
        // predict d ticks past the newest sample
        Features(newest, f);
        double p = 0;
        for (int j = 0; j < kFeat; ++j) p += w[j] * f[j];
        pred_[d - 1] = std::isfinite(p) ? p : truth;
    }
    valid_ = true;
}

double IrLead::Play(int k, double amount, double limitNm) {
    k = std::clamp(k, 0, kSub - 1);
    double delta = 0;
    if (valid_ && amount > 0) delta = std::clamp(amount * kExpand * (pred_[k] - cur_[k]), -limitNm, limitNm);
    // one-pole low-pass at 360 Hz ticks: alpha = 1 - exp(-2*pi*fc/360)
    static const double a = 1.0 - exp(-2.0 * 3.14159265358979 * kSmoothHz / 360.0);
    smoothDelta_ += a * (delta - smoothDelta_);
    return cur_[k] + smoothDelta_;
}
