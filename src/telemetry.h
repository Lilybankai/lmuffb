#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

// Compact copy of the LMU data the FFB engine needs, for the player's car only.
struct TelemSnap {
    bool     valid = false;      // have we ever received a player frame
    bool     onTrack = false;    // player has a vehicle
    int      optionsLocation = -1; // 0=main UI, 1=loading, 2=monitor, 3=on track (diagnostic)
    uint64_t frame = 0;          // increments on every new telemetry frame
    int64_t  recvQpc = 0;        // QueryPerformanceCounter when this frame arrived
    double   elapsed = 0;        // game mElapsedTime
    double   shaftTorqueNm = 0;  // mSteeringShaftTorque
    float    gameFfbTorque = 0;  // generic.FFBTorque
    uint64_t ffbFrame = 0;       // increments when FFBTorque changes
    double   speedMs = 0;
    double   rpm = 0, maxRpm = 0;
    int      gear = 0;
    bool     absActive = false;
    float    physSteerRangeDeg = 0;
    // wheels: FL, FR, RL, RR
    unsigned char surface[4] = {};
    double   vertDefl[4] = {};   // m
    double   suspDefl[4] = {};   // m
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
    uint8_t  vehClass = 0xFF;    // IP_VehicleClass: 0 Hypercar, 2 LMP2 ELMS, 3 LMP2, 4 LMP3, 5 GTE, 6 GT3, 8 pace car
};

class Telemetry {
public:
    void Start();
    void Stop();
    TelemSnap Get();                 // thread-safe copy
    bool Connected() const { return connected_; }
    double TelemHz() const { return telemHz_; }
    double FfbHz() const { return ffbHz_; }
private:
    void Run();
    std::thread th_;
    std::atomic<bool> run_{false};
    std::atomic<bool> connected_{false};
    std::atomic<double> telemHz_{0}, ffbHz_{0};
    std::mutex m_;
    TelemSnap snap_;
};
