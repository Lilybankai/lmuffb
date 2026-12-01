#pragma once
#include <string>

// All values the user can tune. Percent sliders are stored as 0..1 (or 0..2 where noted).
// Defaults = tuned baseline v2 (2026-11-30), derived from the AC EVO in-game FFB page (v0.9.1), read from
// Saved Games\ACE\input_settings.inputsettings and confirmed against screenshots.
struct Settings {
    // ---- AC EVO "Controls" FFB page ----
    float ffbGain        = 0.42f;  // tuned (AC EVO: 40%)
    float dynamicDamping = 0.19f;  // tuned (AC EVO: 99%)
    float minimumDamper  = 0.17f;  // tuned (AC EVO: 16%)
    float damperGain     = 0.03f;  // tuned (AC EVO: 17%)
    float steeringLock   = 1080.f; // Steering Lock 1080 deg (informational for vJoy mapping)

    // ---- AC EVO "FFB Enhancements" page ----
    float curbs  = 1.00f;  // Curbs Effects 100%
    float road   = 1.30f;  // tuned (AC EVO: 50%)
    float slips  = 1.58f;  // tuned (AC EVO: 97%)
    float abs    = 1.00f;  // ABS Effects 100%
    float audio  = 0.80f;  // tuned (AC EVO: 54%)

    // ---- LMU bridge (not AC EVO settings, these adapt LMU's signal) ----
    float refTorqueNm   = 40.f;  // LMU steering shaft torque that maps to 100% signal before gain
    float refTorqueIrNm = 20.f;  // same for iRacing (SteeringWheelTorque); a first guess, auto strength learns it per car
    float smoothingMs   = 0.f;   // extra low-pass on the base torque (0 = off)
    float centerBoost   = 0.06f; // lifts small forces near centre (fills the dead spot)
    float prediction    = 0.0f;  // 0 = interpolate (1 telemetry frame of lag), 1 = extrapolate (no lag)
                                 // keep at 0: LMU's shaft torque carries 50 Hz flicker that extrapolation doubles
    // Stability damper: computed by MyFFB from wheel velocity and sent in the constant force,
    // so Pit House's "game damping" % does not scale it.
    float lowSpeedDamping = 0.5f;  // strong when parked, fades out by ~30 km/h (kills parked wobble)
    float hsDamping     = 0.15f;   // fades in from ~55 to ~180 km/h
    float parkingForce  = 0.5f;    // scales LMU torque below ~20 km/h (LMU's parked tyres are very stiff)
    bool  useGameFfb    = false; // base signal: false = mSteeringShaftTorque, true = generic.FFBTorque
    bool  invert        = true;  // flip force direction (correct for MOZA R9 + LMU)
    float masterLimit   = 1.00f; // hard cap on output (safety)
    bool  vjoyPassthrough = true;

    // ---- Real-car feel (MyFFB additions, not in AC EVO) ----
    float oversteerCue = 0.5f;  // wheel pulls toward counter-steer as the rear slides
    float understeer   = 0.5f;  // wheel goes lighter as the fronts slide past peak grip
    float lockups      = 0.6f;  // judder when a tyre locks under braking
    float wheelspin    = 0.4f;  // buzz when the rears spin on power
    float surfaceFx    = 0.6f;  // grass / dirt / gravel texture and lightness
    float impacts      = 0.6f;  // jolt on contact / wall hits

    // ---- Live auto-tune (learned per car, saved in autotune.ini) ----
    bool  autoStrength   = true;  // torque reference from each car's real peak torque
    bool  wobbleGuard    = true;  // add damping when the wheel self-oscillates
    bool  autoUndersteer = true;  // understeer onset at the car's peak-grip slip angle
    bool  autoOversteer  = true;  // oversteer cue threshold from the car's normal rear slip

    // ---- Rotation per car class (software lock; R9 stays at baseRotation in Pit House) ----
    bool  autoRotation  = true;
    float baseRotation  = 720.f; // must equal Pit House max steering angle + game steering angle
    float rotGT         = 400.f; // GT3 / GTE
    float rotProto      = 360.f; // Hypercar / LMP2 / LMP3
    float softLock      = 1.0f;  // bump-stop strength
    int   dirSign       = -1;    // +1: positive DI force turns wheel right, -1: left, 0: not calibrated
    int   vjoyId        = 1;
    // iRacing: which way SteeringWheelTorque pushes, learned from cornering (0 = not learned yet).
    // +1 = positive torque pushes the wheel right.
    int   irTorqueSign  = 0;
    std::wstring deviceMatch = L"MOZA";
};

std::wstring SettingsPath();             // myffb.ini next to the exe
bool LoadSettings(Settings& s);          // false if no file yet (defaults kept)
void SaveSettings(const Settings& s);
void SaveIrTorqueSign(int sign);         // just that one key (doesn't save unsaved slider changes)
