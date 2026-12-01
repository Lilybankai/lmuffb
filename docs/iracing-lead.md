# iRacing: latency compensation and road & tyre detail

## The delay

iRacing publishes `SteeringWheelTorque_ST`: six 360 Hz torque samples per 60 Hz telemetry frame,
all arriving together. The newest is "now". Played back in order across the following frame, every
sample reaches the wheel one frame (16.7 ms) after the car produced it. iRacing's own force
feedback has the same delay. With hands on the wheel, a self-centring force that lags the steering
feels like a rubbery spring rather than a loaded tyre.

## The lead (src/irlead.cpp)

At playout tick k (0..5) MyFFB plays an estimate of the torque k+1 ticks past the newest sample,
the value one frame after the sample that would otherwise play. Six adaptive linear predictors
(one per depth, 1..6 ticks) are trained every frame by normalised LMS on what just arrived. Their
inputs are the last 24 torque samples, plus six frame-spaced taps each of steering angle, steering
rate, sideways velocity (`VelocityY`) and the rate of change of `LongAccel`, plus a bias. Each starts
as "no change" and learns the car within seconds. It resets when the car changes or the player
leaves the track.

At 100% the predicted change is re-expanded 1.5x (least-squares predictors are cautious) and
low-passed at 30 Hz. The re-expansion buys delay; the low-pass keeps it out of the road and tyre
detail. The correction is clamped to ±5 Nm.

The idea follows MAIRA's published description of its prediction module (anchor at the newest
sample, per-depth NLMS with telemetry inputs). This is a separate implementation; no MAIRA code
is used.

## Checked on recorded drives (2026-12-01, Carl's laps)

Body = 8 Hz low-pass of both signals (the weight you feel). Delay removed = the shift that best
lines the played body up with the true body. Buzz = 2nd-difference rms of what's above the body.

| Drive | Lead | Body delay removed (of 16.7 ms) | Body error vs on-time | Detail buzz |
|---|---|---|---|---|
| GR86, Ledenon, 560 s | 0% | 0 | 0.56 Nm | x1.00 |
| | 50% | 6.7 ms | 0.39 Nm | x1.10 |
| | 100% | 11.8 ms | 0.42 Nm | x1.45 |
| GR86, Ledenon, 141 s | 100% | 12.4 ms | 0.40 Nm | x1.59 |
| CTS-V, Oulton Park, 467 s | 100% | 7.9 ms | 0.71 Nm (0.83 at 0%) | x1.10 |

Rejected along the way: no smoothing (12 ms but x3.7 buzz), leading only an 8 Hz body
(less delay removed and more buzz), plain slope extrapolation (worse error).

## Road & tyre detail (engine.cpp)

The iRacing torque is split with a 6 Hz one-pole low-pass: the body is kept as it is and the rest
(road, kerbs, tyre texture) is scaled by `irDetail`. 100% = iRacing's torque unchanged.
