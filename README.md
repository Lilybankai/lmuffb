# MyFFB: AC EVO feel for Le Mans Ultimate

MyFFB reads Le Mans Ultimate's physics from its shared memory (`LMU_Data`). It then builds a new force-feedback signal using the same settings as your AC EVO setup and sends it straight to the MOZA R9. LMU's own FFB is muted by giving the game a virtual vJoy wheel to steer with.

```
MOZA R9 ──steering──> MyFFB ──vJoy axis──> LMU (steers with vJoy, so its FFB goes nowhere)
   ^                    │
   └──── AC EVO-style ──┘  <── LMU shaft torque, tyres, kerbs, ABS, RPM (shared memory)
         constant force + damper
```

## Default settings (copied from your AC EVO, v0.9.1)

| AC EVO setting | Value | | AC EVO setting | Value |
|---|---|---|---|---|
| FFB Gain | 40% | | Curbs Effects | 100% |
| Dynamic Damping | 99% | | Road Effects | 50% |
| Minimum Damper | 16% | | Tyre Slips Effects | 97% |
| Damper Gain | 17% | | ABS Effects | 100% |
| Steering Lock | 1080° | | Audio-based FFB | 54% |

The R9's own processing (equalizer, speed damping, force curve, 40% game FFB) is done by Pit House. **Load the same preset you use for AC EVO ("EVO TEST 1 SCOT")** and the wheelbase side is identical by design.

## One-time setup

1. **vJoy:** run *Configure vJoy*, enable device **1** with at least the **X axis**, and apply.
2. **Pit House:** set **EVO TEST 1 SCOT** as the preset for *Le Mans Ultimate*, so it auto-loads when LMU starts.
3. **Start MyFFB before LMU** (`build\MyFFB.exe`). The status panel should show `Wheel: MOZA R9 Base` and `vJoy 1 active`.
4. **In LMU → Controls:**
   - Bind **Steering** to the **vJoy Device X axis**. Turn your real wheel: MyFFB passes it through.
   - Keep pedals, paddles and buttons bound to the real MOZA devices as normal.
   - **Use Steering Wheel Range From Vehicle: On.**
   - **Use Steering Wheel Maximum Rotation from Driver: Off**, and set **Steering Wheel Maximum Rotation** to its highest value.

## Rotation per car class

The R9 stays at a fixed **720°** in Pit House: set both the max steering angle and the game steering angle to 720. MyFFB reads the car class from LMU and scales your steering so full lock lands at:

- **GT3 / GTE:** 400° (default)
- **Hypercar / LMP2 / LMP3:** 360° (default)

A software **bump stop** holds the wheel at that point. Click **Calibrate direction** once, with your hands off the wheel and the car stationary, so MyFFB knows which way the R9 pushes. The result is saved.

If you change the Pit House rotation, set **Pit House rotation** in MyFFB to the same value, or the angles will be wrong.
   - LMU's FFB now goes to vJoy, which ignores it. You can also set LMU's FFB strength to 0% to be safe.
5. **Direction check:** sit in the car with your hands *lightly* on the wheel, click **Test pulse**. The wheel should turn **right**. If it turns left, tick **Invert force**.

## Tuning to match AC EVO

Use the same car in both games if you can (the BMW M4 GT3 exists in both).

- **LMU torque reference** is the only real "translation" value. It's the LMU steering torque (Nm) that counts as 100% before your 40% gain. Lower it for a heavier wheel, raise it for a lighter one. Drive a fast corner and watch *Base (pre-gain)*: in steady high-load corners it should peak around 0.8–1.0. If *Clipping* stays above about 5%, raise it.
- The AC EVO sliders behave like their namesakes. The effect strengths are first guesses, so adjust them by feel.
- **Telemetry rate** is shown in the status panel. LMU's shaft torque updates slower than 1 kHz, so MyFFB interpolates between frames. If it feels grainy, add 2–5 ms of *Extra smoothing*.
- **Save** writes `build\myffb.ini`. **Reset to my AC EVO** restores the values above.

## Real-car feel (MyFFB additions)

| Slider | What you feel | Source in LMU telemetry |
|---|---|---|
| Oversteer cue | Wheel pulls toward counter-steer as the rear slides | Rear vs front slip angle. The slide direction is **learned** from your normal cornering, about 3 s of corners per session, and the cue stays off until then. |
| Understeer drop-off | Wheel goes lighter as the fronts pass about 6° of slip | Front slip angle |
| Lock-ups | 22 Hz judder when a tyre locks (not while ABS is working) | Wheel rotation vs ground speed |
| Wheelspin | 32 Hz buzz when the rears spin on power | Same, on the rear wheels |
| Surface texture | Grass, dirt and gravel rumble and feel lighter | Surface type for each tyre |
| Impacts | Short jolt on contact | Last impact time and magnitude |

The thresholds are first estimates. The recorder logs every one of these signals, so they can be checked against real driving.

## Live auto-tune (learned per car)

What's learned is saved for each car in `build\autotune.ini`, so the next session in the same car starts already tuned. **Forget this car** clears it.

| Tuner | What it learns | Needs |
|---|---|---|
| Auto strength | Torque reference = the car's 98th-percentile steering torque ÷ 1.9, calibrated so the McLaren GT3 gives the hand-tuned 40 Nm. Every car ends up equally strong, with gain still under your control. It changes at most about 3% per second. | About 20 s of driving above 72 km/h |
| Wobble guard | Detects the wheel swinging regularly at 3–10 Hz without dying out, adds stability damping in steps, and lets it decay again (halving in about 10 s) | Nothing; always watching |
| Understeer onset | The front slip angle where steering torque per unit of front load peaks. It only uses the result once the curve is seen to fall at least 10% after the peak. | Corners pushed to the limit |
| Oversteer threshold | The 90th percentile of rear-minus-front slip in clean corners, plus 0.5° | About 6 s of steady cornering |

## Safety

- Forces only run while you're on track with fresh telemetry. They fade in over 0.5 s and out over 0.25 s, including when paused or in menus.
- Output is slew-limited and capped by **Output limit**. Unticking **FFB enabled** zeroes the force immediately.
- Closing the app zeroes the force and releases the wheel.

## Build

Requires Visual Studio 2022 Build Tools (C++) and LMU installed. LMU's SDK header is used from the game folder (it isn't redistributable, so it isn't copied here).

```
build.bat
```
