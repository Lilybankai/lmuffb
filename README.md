# MyFFB: AC EVO feel for Le Mans Ultimate (and iRacing)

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

A software **bump stop** holds the wheel at that point. Click **Calibrate direction** once, with your hands off the wheel and the car stationary, so MyFFB knows which way the R9 pushes. The result is saved. **No forces are sent in either game until this has been done.**

If you change the Pit House rotation, set **Pit House rotation** in MyFFB to the same value, or the angles will be wrong.
   - LMU's FFB now goes to vJoy, which ignores it. You can also set LMU's FFB strength to 0% to be safe.
5. **Direction check:** sit in the car with your hands *lightly* on the wheel, click **Test pulse**. The wheel should turn **right** (the pulse uses the calibrated direction, and is refused until there is one). If it turns left, run **Calibrate direction** again. **Invert (extra flip)** reverses the game force on top of the calibrated direction; it is normally off.

## Tuning to match AC EVO

Use the same car in both games if you can (the BMW M4 GT3 exists in both).

- **LMU torque reference** is the only real "translation" value. It's the LMU steering torque (Nm) that counts as 100% before your 40% gain. Lower it for a heavier wheel, raise it for a lighter one. Drive a fast corner and watch *Base (pre-gain)*: in steady high-load corners it should peak around 0.8–1.0. If *Clipping* stays above about 5%, raise it.
- The AC EVO sliders behave like their namesakes. The effect strengths are first guesses, so adjust them by feel.
- **Telemetry rate** is shown in the status panel. LMU's shaft torque updates slower than 1 kHz, so MyFFB interpolates between frames. If it feels grainy, add 2–5 ms of *Extra smoothing*.
- **Save** writes `%APPDATA%\MyFFB\myffb.ini` (see *Settings location* below). **Reset to my AC EVO** restores the values above.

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

What's learned is saved for each car in `autotune.ini` (next to `myffb.ini`), so the next session in the same car starts already tuned. **Forget this car** clears it.

| Tuner | What it learns | Needs |
|---|---|---|
| Auto strength | Torque reference = the car's 98th-percentile steering torque ÷ 1.9, calibrated so the McLaren GT3 gives the hand-tuned 40 Nm. Every car ends up equally strong, with gain still under your control. It changes at most about 3% per second. | About 20 s of driving above 72 km/h |
| Wobble guard | Detects the wheel swinging regularly at 3–10 Hz without dying out, adds stability damping in steps, and lets it decay again (halving in about 10 s) | Nothing; always watching |
| Understeer onset | The front slip angle where steering torque per unit of front load peaks. It only uses the result once the curve is seen to fall at least 10% after the peak. | Corners pushed to the limit |
| Oversteer threshold | The 90th percentile of rear-minus-front slip in clean corners, plus 0.5° | About 6 s of steady cornering |

## iRacing

MyFFB also works with iRacing. It picks whichever game is running, so there's nothing to switch. The status panel's **Game** line shows which game it found and which iRacing channels it's getting.

### Setup in iRacing

1. Start MyFFB before iRacing, as with LMU.
2. In iRacing's controls, bind and calibrate **Steering** on the **vJoy Device X axis**. In iRacing, MyFFB passes your wheel through 1:1 over the full **Pit House rotation** (720°), so calibrate it as a 720° wheel. iRacing then applies each car's own steering lock. To check the calibration, compare *Wheel angle* with *iRacing wheel* in the status panel: they should match.
3. iRacing's own force feedback goes to vJoy and is ignored. Turn it down if you like, but MyFFB doesn't need it.
4. **Calibrate direction** must have been done once (the same button as for LMU). MyFFB won't send forces in either game until it has been.

### First drive: torque direction

iRacing doesn't say which way its steering torque pushes. So for the first **5 seconds or so of cornering**, MyFFB sends only the effects (kerbs, ABS) and holds the steering force at zero. The status panel shows *Torque direction: NN% learned*. Once it's learned, the steering force fades in and the result is saved (`irTorqueSign` in `myffb.ini`). MyFFB keeps checking while you drive, and if the direction ever looks wrong it mutes the steering force and learns it again.

### What's the same and what's different

| | iRacing |
|---|---|
| Steering force | `SteeringWheelTorque_ST`: 6 samples per 60 Hz frame, played out at 360 Hz. Played as they arrive they're one frame (16.7 ms) behind the sim; **iRacing latency compensation** predicts across that frame and removes about 8–12 ms of it (see [docs/iracing-lead.md](docs/iracing-lead.md)). 0% = the old playout. |
| Road and tyre detail | **iRacing road & tyre detail** scales everything above 6 Hz in iRacing's own torque (100% = as iRacing sends it); the weight below 6 Hz is untouched |
| Strength | **iRacing torque reference** slider (20 Nm to start). With auto strength, each car's peak torque (p98) lands just under the **Output limit** at about 80% FFB gain, so only the very top is squeezed (LMU's auto strength puts the peak well past it). Saved as "iRacing <car>". |
| Bump stop | At the car's steering lock as iRacing reports it (*car lock* in the status panel). `SteeringWheelAngleMax` is the full lock-to-lock. |
| Kerbs | iRacing's rumble-strip pitch for each tyre. The track surface alone misses most kerbs, which are often tagged asphalt or paint. |
| Grass, gravel, dirt | iRacing gives one surface for the whole car, not one per tyre |
| Oversteer cue, understeer drop-off | From the car's sideways speed and yaw rate, at each axle. The front needs the steering ratio, which is learned in roughly the first minute of gentle cornering. Until then, both are off. |
| Wheelspin | Rear wheel speed from RPM and the RPM per km/h learned in each gear, with the clutch in and off the brakes |
| Understeer and oversteer auto-tuners | Learn as in LMU. Understeer uses torque alone, because iRacing has no tyre load. |
| Impacts | A sudden jump in the car's sideways or fore-aft g, since iRacing has no impact event |
| ABS | Same as LMU |
| **Off on iRacing** | Tyre slips and lock-ups (they need contact-patch slide and front wheel speed, which iRacing doesn't publish). Road effects, engine and gear kicks, Extra smoothing and Center boost (iRacing's own torque already carries the road, and the others only blur or delay it). |

## Safety

- Forces only run while you're on track with fresh telemetry. They fade in over 0.5 s and out over 0.25 s, including when paused or in menus.
- Output is slew-limited and capped by **Output limit**. Unticking **FFB enabled** zeroes the force immediately.
- Closing the app zeroes the force and releases the wheel.

## Settings location

`myffb.ini`, `autotune.ini` and the recorder's `logs\` now live in `%APPDATA%\MyFFB`, not next to the exe. The first time the new MyFFB starts, it **copies** (never moves) `myffb.ini`, `autotune.ini` and `logs\` from next to `MyFFB.exe` into that folder. Your tuning carries over and the old files stay where they were. `MyFFB.exe --settings-dir <folder>` uses a different folder. The status panel's last line shows which folder is in use.

**Force direction change:** both games now send *game force × calibrated direction*, and **Invert** is an extra flip on top (normally off). An old `myffb.ini` is converted on first load so LMU feels exactly the same (`invert=1, dirSign=-1` becomes `invert=0`), and `dirModel=2` is written to mark it.

## Apex mode

Apex AIO runs MyFFB as a hidden child process for its **Wheel** tab:

```
MyFFB.exe --apex --settings-dir "<folder>"
```

There's no window. Apex sends commands as JSON lines on stdin. MyFFB answers with JSON lines on stdout: hello, settings, a status object 10 times a second, wheels, calibration, recorded and log. The protocol is in `docs/wheel-contract.md`. If Apex goes away (stdin closes or stdout breaks), MyFFB zeroes the force, releases the wheel and exits. Only one MyFFB runs at a time: a second one exits with code 3.

Wheels are now listed on a background thread, so a USB device that doesn't answer can't stall the 1 kHz FFB loop. The wheel is chosen by `deviceGuid` (Apex sets it). When that's empty, the *Wheel name contains* text is used instead.

## Tests

```
build\MyFFB.exe --selftest      direction model, ini migration, JSON
node tests\apex-test.js         Apex mode end to end (set IRTEST_EXE for the fake-iRacing part)
```

Both use throwaway folders under %TEMP% and never touch your settings. `apex-test.js` refuses to run while a MOZA is plugged in.

## Build

Requires Visual Studio 2022 Build Tools (C++) and LMU installed. LMU's SDK header is used from the game folder (it isn't redistributable, so it isn't copied here).

```
build.bat
```
