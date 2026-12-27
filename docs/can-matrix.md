# CAN matrix

Classic CAN, 500 kbit/s, 11-bit identifiers, all signals little endian (Intel). The authoritative
definition is [`resources/dbc/vehicle.dbc`](../resources/dbc/vehicle.dbc); it opens in any DBC editor.

## Application messages

| ID | Name | Sender | Cycle | Receivers |
|---|---|---|---|---|
| 0x0B0 | ABS_WheelSpeeds | ABS | 10 ms | ECM |
| 0x0B1 | ABS_Status | ABS | 20 ms | ECM, TCM, BCM, IPC |
| 0x0B2 | ABS_Chassis | ABS | 20 ms | ECM, IPC — only with *Stability control (ESC)* |
| 0x100 | ECM_Engine | ECM | 10 ms | TCM, ABS, IPC |
| 0x1A0 | TCM_Status | TCM | 20 ms | ECM, BCM, IPC |
| 0x300 | ECM_Status | ECM | 100 ms | TCM, BCM, IPC |
| 0x310 | ECM_Fuel | ECM | 100 ms | IPC |
| 0x320 | ECM_Mixture | ECM | 100 ms | IPC — only with the *Engine OBD pack* |
| 0x350 | BCM_Status | BCM | 100 ms | ECM, ABS, IPC |
| 0x360 | BCM_Tpms | BCM | 500 ms | IPC — only with *Tyre pressure monitoring* |
| 0x370 | SRS_Status | SRS | 100 ms | ECM, BCM, IPC — only with the *Airbag system* |

Lower identifiers have higher priority: safety relevant chassis data comes first. With the ignition
on the bus carries 330 frames per second, about 8 % load.

### 0x0B0 ABS_WheelSpeeds

| Signal | Start bit | Length | Factor | Unit | Notes |
|---|---|---|---|---|---|
| WheelSpeed_FL / FR / RL / RR | 0 / 12 / 24 / 36 | 12 | 0.1 | km/h | 0 when the sensor delivers no pulses |
| WheelSpeed_xx_Valid | 48…51 | 1 | | | 0 = do not use this wheel |
| ABS_AliveCounter | 52 | 4 | | | +1 with every frame, wraps at 15 |
| ABS_Checksum | 56 | 8 | | | CRC-8 SAE J1850 over bytes 0…6 |

Counter and checksum form the end-to-end protection. A receiver that sees the same counter twice
knows the sender's application is stuck even though frames keep coming; a wrong CRC means the
content was corrupted. The ECM checks both and stores U0415.

### 0x0B1 ABS_Status

| Signal | Start bit | Length | Factor | Unit |
|---|---|---|---|---|
| VehicleSpeed | 0 | 16 | 0.01 | km/h |
| BrakePressure | 16 | 8 | 1 | bar |
| VehicleSpeedValid | 24 | 1 | | |
| AbsActive | 25 | 1 | | the ABS is modulating a wheel's brake pressure |
| AbsLampReq | 26 | 1 | | |
| TcsLampReq | 27 | 1 | | also lit when the ESC is off |

The vehicle speed is the mean of the valid wheels and stays valid with at least two of them.

### 0x0B2 ABS_Chassis (stability control)

| Signal | Start bit | Length | Factor | Notes |
|---|---|---|---|---|
| SteeringAngle | 0 | 16 | 0.1 deg, offset −3276.8 | calibrated steering wheel angle, + = left |
| YawRate | 16 | 16 | 0.01 deg/s, offset −327.68 | + = turning left |
| EscActive | 32 | 1 | | intervening: the ECM limits the throttle to 10 % |
| EscOff | 33 | 1 | | switched off by a fault or the coding |
| SasCalibrated | 34 | 1 | | |

### 0x100 ECM_Engine

| Signal | Start bit | Length | Factor | Offset | Unit |
|---|---|---|---|---|---|
| EngineRPM | 0 | 16 | 0.25 | 0 | rpm |
| ThrottlePos | 16 | 8 | 0.4 | 0 | % |
| PedalPos | 24 | 8 | 0.4 | 0 | % |
| EngineTorque | 32 | 12 | 0.5 | −500 | Nm |

### 0x300 ECM_Status

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| CoolantTemp | 0 | 8 | offset −40 °C; the substitute value 80 °C while the sensor is faulty |
| MilReq | 8 | 1 | malfunction indicator lamp |
| CoolantWarnReq | 9 | 1 | above 112 °C |
| EngineRunning | 10 | 1 | |
| EngineLimp | 11 | 1 | throttle opening limited |
| MilFlash | 12 | 1 | catalyst-damaging misfire: the MIL flashes |
| ChargeWarnReq | 13 | 1 | charge lamp request from the PCM's alternator L input |
| ChargeWarnValid | 14 | 1 | the PCM monitors the alternator L terminal and owns the charge lamp |

### 0x310 ECM_Fuel

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| FuelLevel | 0 | 8 | factor 0.25 l; damped against sloshing; 0 while the sender is faulty |
| FuelLevelValid | 8 | 1 | 0 = fuel sender fault (P0462 / P0463) |
| OilPressureWarn | 9 | 1 | below 0.4 bar, engine stopped, or oil pressure sensor fault |
| FuelRate | 16 | 16 | factor 0.01 l/h; 0 on the overrun (fuel cut-off) |
| OilPressure | 32 | 8 | factor 0.05 bar |
| FuelLevelExtended | 40 | 16 | factor 0.25 l; full level for profiles with tanks above 63.75 l; zero for original training vehicles |

The original `FuelLevel` field saturates at 63.75 l. Larger-tank profiles use the extended
field for the cluster, preserving the original fields and their payload values for the sedan.
These are EcuDiagSim training messages, including for manufacturer-specific profiles.

The cluster's trip computer integrates `FuelRate` and the vehicle speed: l/100 km now, the average
since the trip reset, and the range from the tank level.

### 0x320 ECM_Mixture (engine OBD pack)

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| AirMassFlow | 0 | 16 | factor 0.01 g/s; the model's value while the meter is not trusted |
| O2Voltage | 16 | 8 | factor 0.005 V, upstream sensor B1S1 |
| ShortTermFuelTrim / LongTermFuelTrim | 24 / 32 | 8 | factor 0.78125 %, offset −100 % |
| ClosedLoop | 40 | 1 | |
| MisfireCyl | 44 | 4 | bit n−1 = cylinder n misfires in the last window |

### 0x1A0 TCM_Status

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| CurrentGear | 0 | 4 | 0 none, 1…6, 7 reverse, 15 invalid (manual gearbox: gear position circuit fault) |
| TargetGear | 4 | 4 | |
| GearSelector | 8 | 2 | 0 P, 1 R, 2 N, 3 D |
| ShiftInProgress | 10 | 1 | |
| LimpMode | 11 | 1 | fixed third gear |
| TcmMilReq | 12 | 1 | the TCM has no lamp of its own; the ECM stores P0700 and lights the MIL |
| TransTemp | 16 | 8 | offset −40 °C; raw 0xFF = not available (manual gearbox: no fluid temperature sensor) |

### 0x350 BCM_Status

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| IgnitionState | 0 | 2 | 0 off, 1 on, 2 start |
| Headlamps | 2 | 2 | 0 off, 1 parking, 2 low beam |
| HighBeam, TurnLeft, TurnRight, DoorLock | 4…7 | 1 | turn signals already blink in the signal |
| DoorAjar_FL / FR / RL / RR | 8…11 | 1 | |
| LampFault | 12 | 1 | |
| ParkBrake | 13 | 1 | park brake switch closed → red BRAKE tell-tale |
| ParkBrakeWarn | 14 | 1 | park brake applied above 10 km/h → BRAKE flashes |
| BatteryVoltage | 16 | 8 | factor 0.1 V |

The BCM is on permanent supply and sends this message with the ignition off as well.

### 0x370 SRS_Status (airbag system)

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| AirbagLampReq | 0 | 1 | fault, blank coding or crash record |
| BeltWarn / BeltChime | 1 / 2 | 1 | driver not buckled (or buckle circuit open); chime above 20 km/h |
| DriverBuckled | 3 | 1 | |
| CrashDetected | 4 | 1 | airbags fired in this ignition cycle: the ECM stops the fuel pump, the BCM unlocks and switches the hazards on |
| DeltaV | 8 | 8 | km/h of the last deployment |

Receivers only act on `CrashDetected` from a message of the current ignition cycle, never on the value
left in their receive buffer from before the key was turned off.

### 0x360 BCM_Tpms (tyre pressure monitoring)

| Signal | Start bit | Length | Notes |
|---|---|---|---|
| TirePressure_FL / FR / RL / RR | 0 / 8 / 16 / 24 | 8 | factor 0.02 bar, as last received from the wheel's sensor |
| TpmsLampReq | 32 | 2 | 0 off, 1 low pressure (steady), 2 system fault (flashes 60 s after ignition on, then steady) |
| TpmsSensorValid | 34 | 4 | bit n: wheel n (FL, FR, RL, RR) heard since ignition on and not timed out |
| TpmsLearnActive | 38 | 1 | relearn routine running |

## Diagnostic identifiers (ISO 15765-4)

| ID | Meaning |
|---|---|
| 0x7DF | Functional request: every ECU listens, only single frames |
| 0x7E0 / 0x7E8 | ECM request / response |
| 0x7E1 / 0x7E9 | TCM request / response |
| 0x7E2 / 0x7EA | ABS request / response |
| 0x7E3 / 0x7EB | BCM request / response |
| 0x7E4 / 0x7EC | SRS request / response (only with the airbag system) |

The response identifier is always the request identifier + 8. The instrument cluster has no
diagnostic server.

## Timeout supervision

| Receiver | Message | Timeout | DTC |
|---|---|---|---|
| ECM | ABS_Status 200 ms, TCM_Status 200 ms, BCM_Status 500 ms | | U0121, U0101 (automatic only), U0140 |
| TCM | ECM_Engine 200 ms, ABS_Status 200 ms | | U0100, U0121 |
| ABS | ECM_Engine 200 ms, BCM_Status 500 ms | | U0100, U0140 |
| BCM | ECM_Status 1000 ms, TCM_Status 500 ms, ABS_Status 500 ms | | U0100, U0101 (automatic only), U0121 |
| IPC | all of the above | | no DTC; lights the lamp of the silent ECU |
