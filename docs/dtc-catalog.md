# DTC catalog

A UDS trouble code has three bytes: two for the SAE J2012 code and one **failure type byte** (FTB)
that says *how* the component failed. OBD-II services report only the first two bytes.

```
C0035-13  →  0x40 0x35 0x13
              │         └─ FTB 0x13: circuit open
              └─ bits 15..14: 00 = P (powertrain), 01 = C (chassis), 10 = B (body), 11 = U (network)
```

Detection times are deliberately short. *Trips* is the number of ignition cycles with the fault
until the DTC is confirmed and the lamp is requested; before that it is only *pending*.

## ECM — engine

| Code | Description | Detection | Trips | Reaction |
|---|---|---|---|---|
| P0116 | Coolant temperature sensor range/performance | jump > 10 °C in 100 ms, or no change 90 s after a cold start | 2 | substitute 80 °C |
| P0117 | Coolant temperature sensor circuit low | pin voltage < 0.2 V for 0.5 s | 1 | substitute 80 °C |
| P0118 | Coolant temperature sensor circuit high | pin voltage > 4.8 V for 0.5 s | 1 | substitute 80 °C |
| P0121 | Throttle position sensor range/performance | measured vs commanded angle differ > 20 % for 0.5 s | 2 | limp: throttle ≤ 25 % |
| P0122 | Throttle position sensor circuit low | pin voltage < 0.2 V for 0.2 s | 1 | limp: throttle ≤ 25 % |
| P0123 | Throttle position sensor circuit high | pin voltage > 4.8 V for 0.2 s | 1 | limp: throttle ≤ 25 % |
| P0217 | Engine over temperature | coolant > 118 °C for 3 s | 1 | TEMP lamp from 112 °C |
| P0335 | Crankshaft position sensor circuit | no speed signal while cranking or running | 1 | injection off: stall / no start |
| P0562 | System voltage low | < 11.0 V with engine running for 3 s | 1 | |
| P0700 | Transmission control system (MIL request) | TCM sets `TcmMilReq` | 1 | MIL |
| P0462 | Fuel level sensor circuit low | sender voltage < 0.2 V (short to ground, would read full) for 2 s | 1 | level invalid, gauge empty, FUEL lamp, MIL |
| P0463 | Fuel level sensor circuit high | sender voltage > 4.8 V (open circuit, reads empty) for 2 s | 1 | level invalid, gauge empty, FUEL lamp, MIL |
| P0522 | Engine oil pressure sensor circuit low | sensor voltage < 0.2 V (open circuit, short to ground) for 2 s | 1 | OIL lamp (fail-safe), no MIL |
| P0523 | Engine oil pressure sensor circuit high | sensor voltage > 4.8 V for 2 s | 1 | OIL lamp (fail-safe), no MIL |
| P0524 | Engine oil pressure too low | < 0.4 bar with the engine running for more than 3 s, for 2 s | 1 | OIL lamp, no MIL |
| P0914 | Gear shift position circuit (manual gearbox only) | gear position sensor voltage outside 0.2–4.8 V for 0.2 s | 1 | gear unknown: `CurrentGear` = 15 (invalid), never treated as neutral, MIL |
| P2176 | Throttle actuator control system, idle position not learned | new throttle body, adaptation (routine 0x0201) not run, 0.2 s | 1 | limp: throttle ≤ 25 %, MIL |
| U0101-87 | Lost communication with TCM | TCM_Status missing (automatic gearbox only) | 1 | no lamp |
| U0121-87 | Lost communication with ABS | ABS_Status missing | 1 | no lamp |
| U0140-87 | Lost communication with BCM | BCM_Status missing | 1 | no lamp |
| U0415-82 | Invalid data from ABS: alive counter | counter of 0x0B0 unchanged for 10 frames | 1 | no lamp |
| U0415-83 | Invalid data from ABS: checksum | CRC of 0x0B0 wrong for 10 frames | 1 | no lamp |

The P-codes are emission relevant — visible to OBD-II, requesting the MIL and needing three
fault-free trips before the MIL goes out by itself — except the oil pressure codes P0522–P0524,
which light the red OIL lamp instead.

### Engine OBD pack (optional equipment)

Only with *Engine OBD pack* fitted (Settings → Vehicle equipment, or a lesson that needs it).

| Code | Description | Detection | Trips | Reaction |
|---|---|---|---|---|
| P0101 | Mass air flow sensor range/performance | measured flow differs > 30 % from the speed-density model for 5 s, warm engine | 2 | fuelling from the model |
| P0102 | Mass air flow sensor circuit low | < 0.2 V for 1 s (open circuit, short to ground) | 1 | fuelling from the model |
| P0103 | Mass air flow sensor circuit high | > 4.8 V for 1 s | 1 | fuelling from the model |
| P0131 | O2 sensor circuit low voltage B1S1 | < 0.04 V for 5 s, warm and running (a working cell stays above 0.08 V) | 1 | open loop |
| P0132 | O2 sensor circuit high voltage B1S1 | > 1.2 V for 2 s | 1 | open loop |
| P0134 | O2 sensor no activity B1S1 | stays between 0.3 and 0.6 V for a 10 s window | 1 | open loop |
| P0171 | System too lean bank 1 | STFT + LTFT > +23 % for 5 s in closed loop | 2 | |
| P0172 | System too rich bank 1 | STFT + LTFT < −23 % for 5 s in closed loop | 2 | |
| P0300 | Random / multiple cylinder misfire | misfires on more than one cylinder in a 200-revolution window | 1 | |
| P0301…P0304 | Cylinder 1…4 misfire | > 5 % of the cylinder's firings in a window; above 8 % of all firings the MIL flashes | 1 | MIL flashes (catalyst damage) |

An O2 sensor that sits at its 0.45 V bias for 3 s while the loop drives the mixture is treated as
dead: the ECM leaves closed loop instead of chasing it, and the long-term trim only learns while the
sensor switches.

### Wired vehicle-profile circuits

An add-on's [vehicle profile](addons.md#vehicle-profiles-schema-2) can wire the engine controller's
inputs through its own circuit. Monitors for those inputs run only when the circuit wires them.
Where SAE J2012 has no code for a monitor, the profile assigns a manufacturer-controlled one and
its scan-tool title; the application has no built-in text for it.

| Monitor | Code | Detection | Trips |
|---|---|---|---|
| `eld_low` | from the profile | electrical load detector input < 0.08 V for 3 s with the controller powered | 1 |
| `eld_high` | from the profile | electrical load detector input > 4.92 V for 3 s with the controller powered | 1 |
| `etcs_relay_on` | from the profile | throttle power input above 6 V during the key-on check, with the throttle control relay released (relay stuck on) | 1 |
| `etcs_relay_off` | from the profile | throttle power input below 6 V for 0.5 s with the relay energised; the electronic throttle shuts down for the drive cycle | 1 |
| ignition coils | P0351…P0354 | no primary current in the coil of cylinder 1…4 for 0.2 s while the controller triggers it (engine turning) | 1 |

## TCM — transmission

| Code | Description | Detection | Trips | Reaction |
|---|---|---|---|---|
| P0500 | Vehicle speed signal | speed from ABS missing or invalid for 0.5 s | 1 | speed estimated from engine speed and gear |
| P0711 | Fluid temperature sensor range/performance | jump > 10 °C in 100 ms | 2 | substitute 80 °C |
| P0712 | Fluid temperature sensor circuit low | pin voltage < 0.2 V for 0.5 s | 1 | substitute 80 °C |
| P0713 | Fluid temperature sensor circuit high | pin voltage > 4.8 V for 0.5 s | 1 | substitute 80 °C |
| P0218 | Transmission fluid over temperature | > 135 °C for 3 s | 1 | limp mode (3rd gear) |
| U0100-87 | Lost communication with ECM | ECM_Engine missing | 1 | limp mode |
| U0121-87 | Lost communication with ABS | ABS_Status missing | 1 | |

## ABS — brakes

The ABS modulates each wheel's brake pressure when that wheel slips more than 15 % against a
reference speed (the fastest trustworthy wheel, dropping at most 1.3 g) — that is normal work, not a
fault: `AbsActive` on `0B1`. Only the wheel speed sensors and the coding (U3000-55) switch it off; a
stability control fault does not.

**With stability control (ESC):**

| Code | Description | Detection | Reaction |
|---|---|---|---|
| C0460-11 | Steering angle sensor circuit low | below 0.2 V for 0.2 s | ESC off |
| C0460-54 | Steering angle sensor missing calibration | no zero point learned (new module) | ESC off; routine 0x0401 |
| C0460-64 | Steering angle sensor signal plausibility | above 30 km/h, 3 s without yaw, the angle reads more than 8° | ESC off; routine 0x0401 |
| C0196-11 / -12 | Yaw rate sensor circuit low / high | below 0.2 V / above 4.8 V for 0.2 s | ESC off |

Four DTCs per wheel: C0035 (front left), C0040 (front right), C0045 (rear left), C0050 (rear right).

| FTB | Meaning | Detection |
|---|---|---|
| -11 | circuit short to ground | 0.2 s |
| -12 | circuit short to battery | 0.2 s |
| -13 | circuit open | 0.2 s |
| -29 | signal invalid | deviates > 25 % from the median of the other wheels and from the other wheel on its side (a corner is no fault) above 10 km/h for 0.5 s |

Reaction: the wheel is flagged invalid on 0x0B0 and left out of the vehicle speed; ABS and traction
control are switched off and both lamps requested. The lamp stays on until the end of the ignition
cycle after the fault has gone (or until the DTC is cleared). Also U0100-87 and U0140-87.

**U3000-55** — control module not configured (FTB 0x55 = *not configured*, SAE J2012): the variant
coding (DID 0x0100) is blank. Without the rolling circumference the ABS cannot compute any wheel
speed: all wheels invalid, `VehicleSpeedValid` = 0, ABS and TCS lamps on, P0500 in the TCM.

## SRS — airbag module (optional equipment)

| Code | Description | Detection |
|---|---|---|
| B0001-1A / -1B | Driver frontal stage 1 deployment control: resistance below / above threshold | squib circuit < 1.0 Ω (leads touching) / > 4.0 Ω (open: connector, clock spring, fired airbag) for 2 s |
| B0010-1A / -1B | Passenger frontal stage 1 deployment control | as above; only tested when the passenger airbag is coded |
| B0050-13 | Driver seat belt buckle switch circuit open | neither the buckled nor the unbuckled resistance for 2 s |
| B0052 | Deployment commanded | the airbags fired; stored with the crash record |
| U3000-55 | Control module not configured | blank coding (new module) |

Every SRS fault lights the airbag lamp. **Clear DTCs is refused (`7F 14 22`) while a crash record is
stored**; only a new module starts without one. The codes follow the SAE J2012 restraint range
B0001–B00FF; the descriptions are the ones this simulator uses.

## BCM — body

| Code | Description | Detection |
|---|---|---|
| B1318-16 | Battery voltage low | < 11.0 V with ignition on for 3 s |
| B1601-13 | Left low beam circuit open | no lamp current while the output is on (only with lamp monitoring coded) |
| U3000-55 | Control module not configured | variant coding blank for 0.5 s; every coded function is off |
| C0750-87 / C0755-87 / C0760-87 / C0765-87 | Tire pressure sensor FL / FR / RL / RR, missing message | no radio message with the learned ID for 10 s with the ignition on — flat sensor battery, or a new sensor not learned yet. Only with tyre pressure monitoring. |
| U0100-87, U0101-87, U0121-87 | Lost communication with ECM / TCM / ABS | message timeout |

A tyre below 75 % of the placard pressure (1.8 bar) is a warning, not a DTC: the TPMS lamp is on
steadily. A missing sensor is a system fault: the lamp flashes for 60 s after each ignition on, then
stays on (FMVSS 138), until the sensor is heard again.

B1318 and B1601 are manufacturer specific examples.

## The status byte

| Bit | Name | Meaning |
|---|---|---|
| 0 | testFailed | the fault is present right now |
| 1 | testFailedThisOperationCycle | seen at least once since ignition on |
| 2 | pendingDTC | seen in this or the previous cycle |
| 3 | confirmedDTC | stored: seen in enough cycles |
| 4 | testNotCompletedSinceLastClear | the monitor has not produced a result since the last clear |
| 5 | testFailedSinceLastClear | |
| 6 | testNotCompletedThisOperationCycle | |
| 7 | warningIndicatorRequested | this DTC wants a lamp |

Typical values: `0x50` nothing known yet, `0x00` tested and fine, `0x27` pending in the first trip
of a two-trip DTC, `0xAF` active and confirmed, `0xAE` confirmed but no longer present in this
cycle, `0x28` stored history from an earlier cycle.
