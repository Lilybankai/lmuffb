# LMU: what the steering torque looks like, and the spike limiter

Measured 2026-12-02 on Carl's drive: Porsche 911 GT3 R (LMU class 6), Sebring, practice, wet
(raining 0.46, path wetness 1.0), MOZA R12, MyFFB at gain 0.40, auto strength (ref ~12.2 Nm).
Three independent shared-memory readers ran alongside MyFFB for ~20 minutes.

## The signal

- Telemetry is exactly 100 Hz in game time while driving (99.999% of frames step `mElapsedTime`
  by 10 ms; none skipped or repeated in MyFFB's reader, longest gap 29 ms). Stationary in the pits
  it drops to 50 Hz. Arrival jitter at the reader: std 0.36 ms, p1-p99 9.4-10.6 ms.
- `generic.FFBTorque` changes in the same frames as the telemetry and is the shaft torque times a
  constant (0.01978 for this car). There is no faster torque channel.
- LMU's update events (`LMU_Data_HoldEvent`, `LMU_Data_DataEvent`) are manual-reset, so several
  readers (MyFFB, Apex, a recorder) do not steal wake-ups from each other.
- Channels that read 0 in LMU: `mTireLoad`, `mGripFract`, `mLateralForce`, `mLongitudinalForce`,
  `mFrontRideHeight`, `mPhysicalSteeringWheelRange` (and no impact was ever reported). `mSuspForce`,
  ground and patch velocities, wheel rotation and radius, tyre deflection are all live.

## The "50 Hz component" is aliasing, and it comes as spikes

The old comment said the shaft torque "carries a 50 Hz component that flips sign every frame". In
this drive the 45-50 Hz band holds under 1% of the torque's power, and the frame-to-frame change
flips sign 43% of the time (white noise: 50%, a real Nyquist tone: 100%). What is there instead
is single-frame spikes: the 100 Hz samples are point samples of the 400 Hz physics, so vibration
above 50 Hz (kerbs, bumps) folds down into one-frame steps of 20-50 Nm (raw step p99.9 25 Nm,
max 51 Nm, on a torque whose p98 is ~25 Nm). Sebring in the wet has a lot of them.

## Delay

With MyFFB interpolating between frames, the torque plays one frame (10 ms) after the newest
sample. The 2-frame average adds half a frame. Measured with the iRacing method (8 Hz body,
best-fit shift against the on-time torque, 1 kHz playout):

| Playout | Body delay | Error vs on-time | 2-15 Hz | 15-45 Hz | Wheel 10 ms step p99.9 |
|---|---|---|---|---|---|
| raw frames | 10.0 ms | 1.06 Nm | x1.00 | x1.00 | 15.2 Nm (at the slew limit) |
| 2-frame average (old) | 15.0 ms | 1.46 Nm | x0.97 | x0.86 | 11.5 Nm |
| spike limiter | 11.7 ms | 1.26 Nm | x0.98 | x0.90 | 11.4 Nm |

(821 s of driving; "wheel step" = the largest 10 ms change after MyFFB's own slew limit, in Nm of
shaft torque at gain 0.40 / ref 12.19.)

Rejected: median of 3 (20 ms), weighted 0.75/0.25 (12 ms but larger knocks), the existing
"Signal prediction" slider (prediction 1 cuts the delay to 2-7 ms but makes x6-x13 the buzz:
every frame ends in a jump), NLMS predictors on the torque with steering / yaw / lateral g
(a few ms at best, more buzz; steering only correlates 0.25 with the next torque change).

## The spike limiter (src/lmuspike.cpp, setting `lmuSpikeLimiter`)

Each frame may move by at most 2x the running rms frame step (~1 s memory, floor 0.5 Nm). If the
next frame stays at the new level the step was real and is let through whole. Limiting acts on
~5.5% of the frames here. 0 = the old 2-frame average exactly (default), 1 = the limiter.
LMU only; iRacing is untouched.
