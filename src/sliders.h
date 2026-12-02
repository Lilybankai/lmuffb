#pragma once
#include "settings.h"

// The tunable sliders: label, Settings field, range, step, display format. Shared by the
// standalone window (main.cpp) and Apex mode (apex.cpp clamps `set` values to these ranges).
struct SliderDef { const wchar_t* label; float Settings::* field; float lo, hi, step; const wchar_t* fmt; float disp; };
static const SliderDef kSliders[] = {
    // --- AC EVO: Controls ---
    { L"FFB Gain",              &Settings::ffbGain,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Dynamic Damping",       &Settings::dynamicDamping, 0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Minimum Damper",        &Settings::minimumDamper,  0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Damper Gain",           &Settings::damperGain,     0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- AC EVO: FFB Enhancements ---
    { L"Curbs Effects",         &Settings::curbs,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Road Effects",          &Settings::road,           0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Tyre Slips Effects",    &Settings::slips,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"ABS Effects",           &Settings::abs,            0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Audio-based FFB",       &Settings::audio,          0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    // --- Game bridge ---
    { L"LMU torque reference",  &Settings::refTorqueNm,    3.f, 60.f, 0.5f,  L"%.1f Nm", 1.f },
    { L"iRacing torque reference", &Settings::refTorqueIrNm, 3.f, 60.f, 0.5f, L"%.1f Nm", 1.f },
    { L"Extra smoothing",       &Settings::smoothingMs,    0.f, 30.f, 0.5f,  L"%.1f ms", 1.f },
    { L"Center boost",          &Settings::centerBoost,    0.f, 0.3f, 0.01f, L"%.0f%%", 100.f },
    { L"Signal prediction",     &Settings::prediction,     0.f, 1.f,  0.05f, L"%.0f%%", 100.f },
    { L"High-speed stability",  &Settings::hsDamping,      0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Low-speed damping",     &Settings::lowSpeedDamping,0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Parking force",         &Settings::parkingForce,   0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Output limit (safety)", &Settings::masterLimit,    0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- Rotation per car class ---
    { L"Pit House rotation",    &Settings::baseRotation, 180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"GT3 / GTE rotation",    &Settings::rotGT,        180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"Hypercar / LMP rotation", &Settings::rotProto,   180.f, 1080.f, 10.f, L"%.0f deg", 1.f },
    { L"Bump stop strength",    &Settings::softLock,       0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    // --- Real-car feel (right column) ---
    { L"Oversteer cue",         &Settings::oversteerCue,   0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Understeer drop-off",   &Settings::understeer,     0.f, 1.f,  0.01f, L"%.0f%%", 100.f },
    { L"Lock-ups",              &Settings::lockups,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Wheelspin",             &Settings::wheelspin,      0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Surface texture",       &Settings::surfaceFx,      0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    { L"Impacts",               &Settings::impacts,        0.f, 2.f,  0.01f, L"%.0f%%", 100.f },
    // --- iRacing only ---
    { L"iRacing latency compensation", &Settings::irLead,  0.f, 1.f,  0.05f, L"%.0f%%", 100.f },
    { L"iRacing road & tyre detail",   &Settings::irDetail, 0.f, 2.f, 0.05f, L"%.0f%%", 100.f },
    // --- LMU only ---
    { L"LMU spike limiter",     &Settings::lmuSpikeLimiter, 0.f, 1.f, 0.05f, L"%.0f%%", 100.f },
};
static const int kNum = sizeof(kSliders) / sizeof(kSliders[0]);
