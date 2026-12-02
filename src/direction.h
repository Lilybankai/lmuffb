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

// Direction calibration: the engine pushes +0.12 (DirectInput units) for kCalibPushSec of wall
// clock and compares the wheel angle before and after. Result codes (Engine::TakeCalibResult):
//   +1 / -1  a positive DirectInput force turns the wheel right / left
//   99       the wheel didn't move (held by the game's own FFB, a vendor SDK, a hand, or limit 0)
//   98       no wheel open (or it closed during the push)
//   97       the wheel couldn't be read during the push (another app took it)
const double kCalibPushSec = 0.4;
const long kCalibMinMove = 150;   // DirectInput X units (of 65536) the wheel must move
inline int CalibVerdict(bool haveStart, int reads, long delta) {
    if (!haveStart || reads < 2) return 97;
    if ((delta < 0 ? -delta : delta) < kCalibMinMove) return 99;
    return delta > 0 ? 1 : -1;
}

// Legacy ini -> dirModel 2.
inline bool MigrateInvert(bool invertOld, int dirSign) { return invertOld != (dirSign == -1); }

// The legacy rule, kept only so the self-test can compare against it.
inline double LegacyGameForceToDI(double total, int dirSign, bool invert, bool iracing) {
    if (iracing) return total * dirSign;
    return invert ? -total : total;
}
