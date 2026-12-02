#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

enum class Sim : int { None = 0, LMU = 1, IRacing = 2 };

// Compact copy of the game data the FFB engine needs, for the player's car only.
// Filled from LMU (telemetry.cpp) or iRacing (iracing.cpp). Fields a game doesn't
// publish stay at zero, which switches the effects that need them off.
struct TelemSnap {
    Sim      sim = Sim::None;
    bool     valid = false;      // have we ever received a player frame
    bool     onTrack = false;    // player has a vehicle
    int      optionsLocation = -1; // LMU: 0=main UI, 1=loading, 2=monitor, 3=on track (diagnostic)
    // Two frame counters. "frame" ticks for every new steering-torque sample (LMU: each telemetry
    // frame; iRacing: each of the 6 sub-samples per 60 Hz frame, played out at 360 Hz).
    // "physFrame" ticks for every new full telemetry frame (LMU: same as frame; iRacing: 60 Hz).
    uint64_t frame = 0;
    int64_t  recvQpc = 0;        // QueryPerformanceCounter when this torque sample arrived
    uint64_t physFrame = 0;
    int64_t  physQpc = 0;
    double   elapsed = 0;        // game time (s)
    double   shaftTorqueNm = 0;  // steering shaft torque. iRacing: converted so + pushes the wheel right
    float    gameFfbTorque = 0;  // the game's own FFB output (LMU generic.FFBTorque, iRacing PctTorqueSign)
    uint64_t ffbFrame = 0;       // increments when FFBTorque changes
    double   speedMs = 0;
    double   rpm = 0, maxRpm = 0;
    int      gear = 0;
    bool     absActive = false;
    float    physSteerRangeDeg = 0;
    // wheels: FL, FR, RL, RR
    unsigned char surface[4] = {}; // LMU codes: 0 dry, 1 wet, 2 grass, 3 dirt, 4 gravel, 5 kerb
    double   vertDefl[4] = {};   // m
    double   suspDefl[4] = {};   // m
    double   suspForce[4] = {};  // N, pushrod load (LMU publishes this; its mTireLoad reads 0)
    double   latPatchVel[4] = {}, lonPatchVel[4] = {};
    double   load[4] = {};
    double   latGroundVel[4] = {}, lonGroundVel[4] = {};
    double   wheelRot[4] = {};   // rad/s
    double   radiusM[4] = {};    // static undeflected radius
    double   gripFract[4] = {};
    double   throttle = 0, brake = 0;
    double   frontRideHeight = 0, rearRideHeight = 0;
    double   lastImpactET = 0, lastImpactMag = 0;
    char     car[64] = {};
    uint8_t  vehClass = 0xFF;    // LMU IP_VehicleClass: 0 Hypercar, 2 LMP2 ELMS, 3 LMP2, 4 LMP3, 5 GTE, 6 GT3, 8 pace car
    // ---- iRacing only ----
    char     carClass[32] = {};  // CarClassShortName
    float    carLockDeg = 0;     // car's lock-to-lock steering wheel rotation (0 = unknown)
    float    gameSteerDeg = 0;   // the game's steering wheel angle, + = right
    bool     torqueSignKnown = true; // false while the iRacing torque direction is still being learned
    float    signLearn = 0;      // 0..1 progress of that learning
    bool     hasTorqueST = false, hasShocks = false, hasSurface = false; // which channels this iRacing build publishes
};

class Telemetry {
public:
    void Start();
    void Stop();
    TelemSnap Get();                 // thread-safe copy
    bool Connected() const { return connected_; }
    Sim  Game() const { return (Sim)sim_.load(); }
    double TelemHz() const { return telemHz_; }
    double FfbHz() const { return ffbHz_; }
    // iRacing torque direction: +1/-1 learned, 0 unknown. Seeded from settings at start; main saves changes.
    void SetIrTorqueSign(int s) { irSign_ = s; }
    int  IrTorqueSign() const { return irSign_; }
    // iRacing latency compensation amount (Settings::irLead), read by the playout (irlead.h).
    void SetIrLead(double a) { irLead_ = a; }
private:
    void Run();
    bool RunLmu();       // returns when LMU goes away (false = LMU not running)
    bool RunIRacing();   // returns when iRacing goes away (false = iRacing not running)
    static bool IRacingLive();
    void Publish(const TelemSnap& s) { std::lock_guard<std::mutex> g(m_); snap_ = s; }
    std::thread th_;
    std::atomic<bool> run_{false};
    std::atomic<bool> connected_{false};
    std::atomic<int> sim_{0};
    std::atomic<int> irSign_{0};
    std::atomic<double> irLead_{1.0};
    std::atomic<double> telemHz_{0}, ffbHz_{0};
    std::mutex m_;
    TelemSnap snap_;
};
