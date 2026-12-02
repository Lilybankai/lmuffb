#include "lmuspike.h"
#include <algorithm>
#include <cmath>

double LmuSpike::Sigma() const { return std::max(kMinSigmaNm, sqrt(var_)); }

double LmuSpike::Push(double nm, double amount, double dt) {
    if (!std::isfinite(nm)) nm = have_ ? prev_ : 0.0;
    if (!have_) {
        have_ = true; prev_ = y_ = nm;
        var_ = kInitSigmaNm * kInitSigmaNm;
        limiting_ = false;
        return nm;
    }
    const double avg = 0.5 * (nm + prev_);
    const double lim = kSigma * Sigma();
    const double want = nm - y_;
    if (fabs(want) <= lim) { y_ = nm; limiting_ = false; }
    else if (limiting_ && fabs(nm - prev_) <= lim) { y_ = nm; limiting_ = false; }  // the new level held: a real step
    else { y_ += want > 0 ? lim : -lim; limiting_ = true; }
    // running variance of the raw steps; one huge step can raise it at most 9x the current value
    // (measured from the floor, so after a calm straight it can still grow quickly)
    const double d = nm - prev_;
    const double a = 1.0 - exp(-std::clamp(dt, 0.001, 0.1) / kTauS);
    var_ += a * (std::min(d * d, 9.0 * std::max(var_, kMinSigmaNm * kMinSigmaNm)) - var_);
    prev_ = nm;
    amount = std::clamp(amount, 0.0, 1.0);
    return (1.0 - amount) * avg + amount * y_;
}
