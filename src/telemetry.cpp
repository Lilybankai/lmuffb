#include <windows.h>
#include <utility>
#include <optional>
#include <cstring>
// Official LMU SDK header, included from the LMU install (see build.bat). Not redistributed.
#include "SharedMemoryInterface.hpp"
#include "telemetry.h"

static int64_t Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static double QpcFreq() { static double f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return (double)x.QuadPart; }(); return f; }

void Telemetry::Start() {
    if (run_) return;
    run_ = true;
    th_ = std::thread(&Telemetry::Run, this);
}

void Telemetry::Stop() {
    run_ = false;
    if (th_.joinable()) th_.join();
}

TelemSnap Telemetry::Get() {
    std::lock_guard<std::mutex> g(m_);
    return snap_;
}

void Telemetry::Run() {
    while (run_) {
        // iRacing says outright whether it is running (header status bit); LMU's mapping can
        // outlive the game while another app (Apex) holds it open. So check iRacing first.
        if (IRacingLive() && RunIRacing()) continue;
        if (RunLmu()) continue;
        connected_ = false; sim_ = (int)Sim::None;
        Sleep(500);
    }
}

bool Telemetry::RunLmu() {
    // Local scratch copy of the player's telemetry (TelemInfoV01 is ~2KB).
    static TelemInfoV01 ti;

    {
        HANDLE map = OpenFileMappingA(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, LMU_SHARED_MEMORY_FILE);
        if (!map) return false;
        auto* buf = (SharedMemoryLayout*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedMemoryLayout));
        auto lock = SharedMemoryLock::MakeSharedMemoryLock();
        auto waiter = SharedMemoryUpdateWaiter::MakeSharedMemoryUpdateWaiter();
        if (!buf || !lock) {
            if (buf) UnmapViewOfFile(buf);
            CloseHandle(map);
            return false;
        }
        connected_ = true; sim_ = (int)Sim::LMU;
        {
            std::lock_guard<std::mutex> g(m_);
            snap_ = TelemSnap(); snap_.sim = Sim::LMU;
        }

        double lastElapsed = -1; float lastFfb = 1e30f;
        uint64_t frame = 0, ffbFrame = 0;
        int telemCount = 0, ffbCount = 0;
        int64_t rateT0 = Qpc(), lastNew = Qpc(), lastProbe = 0, lastData = Qpc();

        while (run_) {
            if (waiter) { waiter->WaitForNextFrame(50); }
            else { Sleep(1); }

            float ffb; unsigned char loc; bool hasVeh; uint8_t idx, active;
            if (!lock->Lock(20)) continue;
            ffb = buf->data.generic.FFBTorque;
            loc = buf->data.generic.appInfo.mOptionsLocation;
            hasVeh = buf->data.telemetry.playerHasVehicle;
            idx = buf->data.telemetry.playerVehicleIdx;
            active = buf->data.telemetry.activeVehicles;
            bool haveTi = hasVeh && idx < 104 && idx < active;
            if (haveTi) memcpy(&ti, &buf->data.telemetry.telemInfo[idx], sizeof(TelemInfoV01));
            lock->Unlock();

            int64_t now = Qpc();
            bool newTelem = haveTi && ti.mElapsedTime != lastElapsed;
            bool newFfb = ffb != lastFfb;
            if (newFfb) { lastFfb = ffb; ++ffbFrame; ++ffbCount; }

            {
                std::lock_guard<std::mutex> g(m_);
                // Don't rely on mOptionsLocation alone; fresh telemetry (checked by the engine) is the real gate.
                snap_.onTrack = hasVeh;
                snap_.optionsLocation = loc;
                snap_.gameFfbTorque = ffb;
                snap_.ffbFrame = ffbFrame;
                if (newTelem) {
                    lastElapsed = ti.mElapsedTime; ++frame; ++telemCount; lastNew = now; lastData = now;
                    snap_.valid = true;
                    snap_.frame = frame;
                    snap_.recvQpc = now;
                    snap_.physFrame = frame;
                    snap_.physQpc = now;
                    snap_.elapsed = ti.mElapsedTime;
                    snap_.shaftTorqueNm = ti.mSteeringShaftTorque;
                    snap_.speedMs = sqrt(ti.mLocalVel.x * ti.mLocalVel.x + ti.mLocalVel.y * ti.mLocalVel.y + ti.mLocalVel.z * ti.mLocalVel.z);
                    snap_.rpm = ti.mEngineRPM;
                    snap_.maxRpm = ti.mEngineMaxRPM;
                    snap_.gear = ti.mGear;
                    snap_.absActive = ti.mABSActive;
                    snap_.physSteerRangeDeg = ti.mPhysicalSteeringWheelRange;
                    for (int w = 0; w < 4; ++w) {
                        const auto& wh = ti.mWheel[w];
                        snap_.surface[w] = wh.mSurfaceType;
                        snap_.vertDefl[w] = wh.mVerticalTireDeflection;
                        snap_.suspDefl[w] = wh.mSuspensionDeflection;
                        snap_.latPatchVel[w] = wh.mLateralPatchVel;
                        snap_.lonPatchVel[w] = wh.mLongitudinalPatchVel;
                        snap_.load[w] = wh.mTireLoad;
                        snap_.suspForce[w] = wh.mSuspForce;
                        snap_.latGroundVel[w] = wh.mLateralGroundVel;
                        snap_.lonGroundVel[w] = wh.mLongitudinalGroundVel;
                        snap_.wheelRot[w] = wh.mRotation;
                        snap_.radiusM[w] = wh.mStaticUndeflectedRadius / 100.0;
                        snap_.gripFract[w] = wh.mGripFract;
                    }
                    snap_.throttle = ti.mUnfilteredThrottle;
                    snap_.brake = ti.mUnfilteredBrake;
                    snap_.frontRideHeight = ti.mFrontRideHeight;
                    snap_.rearRideHeight = ti.mRearRideHeight;
                    snap_.lastImpactET = ti.mLastImpactET;
                    snap_.lastImpactMag = ti.mLastImpactMagnitude;
                    memcpy(snap_.car, ti.mVehicleName, sizeof(snap_.car));
                    snap_.car[63] = 0;
                    snap_.vehClass = (uint8_t)ti.mVehicleClass;
                }
            }

            double dt = (now - rateT0) / QpcFreq();
            if (dt >= 1.0) {
                telemHz_ = telemCount / dt; ffbHz_ = ffbCount / dt;
                telemCount = ffbCount = 0; rateT0 = now;
            }
            // LMU silent for a while: if iRacing is running instead, hand over to it.
            if ((now - lastData) / QpcFreq() > 3.0 && (now - lastProbe) / QpcFreq() > 1.0) {
                lastProbe = now;
                if (IRacingLive()) break;
            }
            // If the waiter failed to open (LMU not fully up), retry it periodically.
            if (!waiter && (now - lastNew) / QpcFreq() > 2.0) {
                waiter = SharedMemoryUpdateWaiter::MakeSharedMemoryUpdateWaiter();
                lastNew = now;
            }
        }
        UnmapViewOfFile(buf);
        CloseHandle(map);
        connected_ = false;
    }
    return true;
}
