#pragma once
// Force direction model.
//
// dirSign (from "Calibrate direction"): +1 = a positive DirectInput force turns the wheel right,
// -1 = left, 0 = not calibrated. The game force is built in "+ pushes the wheel right" units, so
// the DirectInput force is total * dirSign. `invert` is an extra flip on top (normally off).
//
// dirModel 2 (this file): the same rule for LMU and iRacing, and no game force while dirSign == 0.
// Legacy (no dirModel key in myffb.ini): LMU used only `invert`, iRacing only `dirSign`.
// A legacy ini is migrated with invert_new = invert_old XOR (dirSign == -1), which gives LMU the
// identical DirectInput force for every legacy combination (unit-tested in selftest.cpp).

// Game force (pre-limit, "+ pushes right" units) -> DirectInput force. 0 while not calibrated.
inline double GameForceToDI(double total, int dirSign, bool invert) {
    if (dirSign == 0) return 0.0;
    double v = total * dirSign;
    return invert ? -v : v;
}

// The test pulse must push the wheel RIGHT physically. 0 (refused) while not calibrated.
inline double TestPulseDI(int dirSign) { return 0.15 * dirSign; }

// Legacy ini -> dirModel 2.
inline bool MigrateInvert(bool invertOld, int dirSign) { return invertOld != (dirSign == -1); }

// The legacy rule, kept only so the self-test can compare against it.
inline double LegacyGameForceToDI(double total, int dirSign, bool invert, bool iracing) {
    if (iracing) return total * dirSign;
    return invert ? -total : total;
}
