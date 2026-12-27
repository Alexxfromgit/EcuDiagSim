# Diagnostics reference

## Transport: ISO-TP (ISO 15765-2)

A CAN frame carries eight bytes; diagnostic messages can be up to 4095. The first nibble of each
frame says what it is:

| First byte | Frame | Layout |
|---|---|---|
| `0L` | single frame | L data bytes follow (1…7) |
| `1L LL` | first frame | 12-bit total length, then 6 data bytes |
| `2N` | consecutive frame | sequence number N = 1…F, 0, 1, …; 7 data bytes |
| `3S BS ST` | flow control | S: 0 continue, 1 wait, 2 overflow; block size; minimum separation time |

Reading the VIN shows all of them (`09 02` to 0x7DF):

```
7DF  02 09 02 55 55 55 55 55     tester: single frame, 2 bytes
7E8  10 14 49 02 01 57 53 4D     ECM: first frame, 20 bytes in total
7E0  30 00 00 55 55 55 55 55     tester: flow control - send everything, no delay
7E8  21 45 43 55 44 47 38 54     ECM: consecutive frame 1
7E8  22 53 30 30 30 30 34 32     ECM: consecutive frame 2
```

Unused bytes are padded (tester 0x55, ECUs 0xCC). Timeouts: 1 s for the flow control (N_Bs) and
between consecutive frames (N_Cr). The tester waits 150 ms for a response (P2).

## OBD-II (SAE J1979 / ISO 15031-5)

Answered by the ECM and the TCM. A positive response repeats the mode + 0x40.

| Mode | Request | Response | |
|---|---|---|---|
| 01 | `01 PID [PID…]` (up to 6) | `41 PID data …` | current data |
| 02 | `02 PID 00` | `42 PID 00 data` | freeze frame; PID 02 = the DTC that stored it |
| 03 | `03` | `43 count DTC…` | confirmed emission DTCs, 2 bytes each |
| 04 | `04` | `44` | clear all diagnostic information |
| 07 | `07` | `47 count DTC…` | pending DTCs |
| 09 | `09 type` | `49 type 01 data` | 02 VIN, 04 calibration ID, 0A ECU name |

| PID | Value | Formula |
|---|---|---|
| 00 / 20 / 40 | supported PIDs | bit mask, MSB = PID + 1 |
| 01 | monitor status | A bit 7 = MIL, A bits 0…6 = number of confirmed DTCs |
| 04 | engine load | A · 100 / 255 % |
| 05 | coolant temperature | A − 40 °C |
| 0C | engine speed | (256 A + B) / 4 rpm |
| 0D | vehicle speed | A km/h |
| 11 | throttle position | A · 100 / 255 % |
| 1F | run time since start | 256 A + B s |
| 06 / 07 | short / long term fuel trim bank 1 (engine OBD pack) | (A − 128) · 100 / 128 % |
| 10 | mass air flow (engine OBD pack) | (256 A + B) / 100 g/s |
| 14 | O2 sensor B1S1 (engine OBD pack) | A · 0.005 V; B = STFT it drives, FF = open loop |
| 2F | fuel tank level input | A · 100 / 255 % |
| 42 | control module voltage | (256 A + B) / 1000 V |
| 5E | engine fuel rate | (256 A + B) / 20 l/h |

Unsupported PIDs and modes are simply not answered.

## UDS (ISO 14229-1)

All four ECUs. A positive response is the service + 0x40; a negative one is `7F service NRC`.

| Service | Request | Notes |
|---|---|---|
| 0x10 DiagnosticSessionControl | `10 01` default, `10 03` extended | response carries P2 = 50 ms, P2* = 5000 ms |
| 0x11 ECUReset | `11 01` hard, `11 03` soft | the ECU is off the bus for 300 ms |
| 0x14 ClearDiagnosticInformation | `14 FF FF FF` all, or one DTC | |
| 0x19 ReadDTCInformation | `19 01 mask` count, `19 02 mask` list, `19 0A` all supported, `19 04 DTC 01` snapshot, `19 06 DTC 01` extended data | extended data = occurrence counter, aging counter |
| 0x22 ReadDataByIdentifier | `22 DID [DID…]` | unsupported identifiers are left out; 0x31 only if none is supported |
| 0x27 SecurityAccess | `27 01` request seed, `27 02 key` | extended session only |
| 0x2E WriteDataByIdentifier | `2E DID data` | extended session and unlocked; the ECU checks the length (0x13) and the value (0x31) |
| 0x2F InputOutputControlByIdentifier | `2F DID 03 state` force, `2F DID 00` release | extended session and unlocked |
| 0x31 RoutineControl | `31 01 id [option]` start, `31 02 id` stop, `31 03 id` results | extended session; 0x22 when the routine's conditions are not met, 0x24 for stop / results before a start |
| 0x3E TesterPresent | `3E 00`, or `3E 80` without response | |

Bit 7 of a sub-function suppresses the positive response (`10 83`, `3E 80`).

**Sessions.** After power-up an ECU is in the default session. The extended session ends by itself
when no request arrives for 5 s (S3 timeout) — send TesterPresent to keep it. Leaving the session
locks the ECU again and releases all forced outputs.

**Security access.** Three wrong keys cause a 10 s lock-out. The attempt counter and the delay
survive an ECU reset, so resetting is no way around it. The algorithm is intentionally simple:

```
key = rotl32(seed XOR 0x5EC0DE5A, 5) + 0x1234ABCD
```

### Negative response codes

| NRC | Name | Typical cause here |
|---|---|---|
| 0x11 | serviceNotSupported | unknown service; OBD mode sent to ABS or BCM |
| 0x12 | subFunctionNotSupported | `10 02`, `19 55` |
| 0x13 | incorrectMessageLengthOrInvalidFormat | bytes missing or too many |
| 0x14 | responseTooLong | the answer would exceed 4095 bytes, the ISO-TP limit |
| 0x22 | conditionsNotCorrect | throttle adaptation started with the engine running; clearing the SRS fault memory while a crash record is stored |
| 0x24 | requestSequenceError | key sent without requesting a seed; routine results before the routine ran |
| 0x31 | requestOutOfRange | unknown identifier or DTC |
| 0x33 | securityAccessDenied | IO control while locked |
| 0x35 | invalidKey | |
| 0x36 | exceededNumberOfAttempts | third wrong key |
| 0x37 | requiredTimeDelayNotExpired | seed requested during the lock-out |
| 0x7F | serviceNotSupportedInActiveSession | 0x27 / 0x2F in the default session |

With functional addressing an ECU does not send 0x11, 0x12, 0x31, 0x7E or 0x7F — otherwise every
ECU would reject a request meant for one of them.

### Data identifiers

| DID | ECU | Content | Encoding |
|---|---|---|---|
| F186 | all | active session | 1 byte |
| F187 / F18C / F195 | all | part number / serial number / software version | 12 ASCII |
| F190 | all | VIN | 17 ASCII |
| F4xx | ECM, TCM | OBD PID xx | as Mode 01 |
| F40D, F442 | ABS, BCM (F442) | vehicle speed, supply voltage | as PID 0D / 42 |
| 1001 / 1002 | ECM | coolant / throttle sensor voltage | 2 bytes, mV |
| 1003 | ECM | state: bit 0 running, bit 1 limp, bit 2 MIL | 1 byte |
| 1004 | ECM | throttle adaptation: learned (0/1), closed position in mV | 3 bytes |
| 1005 | ECM | oil pressure | 1 byte, 0.05 bar |
| 1010 | ECM (engine OBD pack) | misfires per cylinder 1…4 in the last 200-revolution window | 4 bytes |
| 1011 | ECM (engine OBD pack) | air flow sensor voltage | 2 bytes, mV |
| 1006 / 1007 | ECM | oil pressure sensor / fuel level sender voltage | 2 bytes, mV |
| 1046 | ECM (wired ignition coils) | primary current present: bit 0…3 = cylinder 1…4 | 1 byte |
| 0100 | ABS | variant coding, **writable**: flags (bit 0 stability control — only with that equipment, its default flags are `01`), rolling circumference in mm (1600…2400) | 3 bytes, `FF FF FF` = blank |
| 0100 | BCM | variant coding, **writable**: bit 0 lamp monitoring, bit 1 auto-lock above 15 km/h, bit 2 daytime running lights, bit 3 tyre pressure monitoring (only with that equipment; its default coding is `09`) | 1 byte, `FF` = blank |
| 4020…4023 | BCM (TPMS) | tyre pressure FL, FR, RL, RR | 1 byte, 0.02 bar |
| 4024 | BCM (TPMS) | tyre temperatures FL, FR, RL, RR | 4 bytes, −40 °C |
| 0310…0313 | BCM (TPMS) | learned sensor ID FL, FR, RL, RR, **writable** (extended session + unlock) | 4 bytes |
| 0314 | BCM (TPMS) | IDs received that belong to no wheel: count, then 4 bytes each | variable |
| 0100 | SRS | variant coding, **writable**: bit 0 passenger airbag fitted, bit 1 seat belt reminder | 1 byte, default `03`, `FF` = blank |
| 5001 / 5002 | SRS | driver / passenger squib resistance | 2 bytes, 0.01 Ω, `FFFF` = open |
| 5003 | SRS | belt switch: bit 0 buckled, bit 1 circuit open | 1 byte |
| 5010 | SRS | crash record: stored (0/1), delta-v km/h, driver belted | 3 bytes |
| 2001 / 2002 / 2003 | TCM | gear / fluid temperature (−40) / sensor voltage mV | |
| 3001…3004 | ABS | wheel speed FL, FR, RL, RR | 2 bytes, 0.01 km/h |
| 3005 | ABS | brake pressure | 1 byte, bar |
| 3020 | ABS (ESC) | steering angle, calibrated | 2 bytes, 0.1°, offset −3276.8 |
| 3021 | ABS (ESC) | yaw rate | 2 bytes, 0.01 deg/s, offset −327.68 |
| 3022 | ABS (ESC) | steering angle sensor calibrated (0/1) | 1 byte |
| 4001 | BCM | battery voltage | 1 byte, 0.1 V |
| 4002 | BCM | lamp outputs: bit 0 low, 1 high, 2 parking, 3 left flashing, 4 right flashing | 1 byte |
| 4003 | BCM | doors: bits 0…3 ajar FL/FR/RL/RR, bit 7 locked | 1 byte |
| 4004 | BCM | switch inputs: bit 0 park brake | 1 byte |

IO control identifiers: `3010` ABS warning lamp (ABS), `4010` low beam, `4011` door lock (BCM);
state `00` off, `01` on.

### Routines

| Routine | ECU | What it does | Conditions | Status record |
|---|---|---|---|---|
| 0201 | ECM | throttle adaptation: opens the plate fully, closes it, learns the closed stop (3 s) | ignition on, engine stopped, pedal released, car at rest | status (01 running, 02 completed, 03 aborted, 04 failed), closed position mV (2 bytes) |
| 0202 | ECM (engine OBD pack) | reset the fuel trim adaptation: long- and short-term trim to 0 | none | 02 completed |
| 0301 | BCM (TPMS) | sensor relearn: stores the ID heard from each wheel position (max. 30 s) | ignition on, car at rest, TPMS coded | status (01 running, 02 completed, 03 aborted, 04 failed), bit mask of the learned positions |
| 0401 | ABS (ESC) | steering angle calibration: learns the current reading as straight ahead | car at rest, sensor circuit intact, extended session **and unlocked** | 02 completed |

Pressing the pedal or cranking aborts the adaptation; it fails if the throttle sensor does not
follow the plate within 15 %.
