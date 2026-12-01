# Honda Accord CU2, personal package 0.7.0

Target: 2009 European saloon, Type S, K24Z3 2.4 petrol, five-speed automatic,
left-hand drive. The owner accepts the supplied 2011 exterior as the visual model.
This is an initial simulation profile, not a complete reproduction of Honda control software.

## Available now

- Owner-manual dimensions, fuel capacity and displacement drive the plant and GLB scale.
- Five forward ratios and reverse use a provisional Honda Japan CU2 reference. Their European
  MM7A applicability is not established. All such values are explicitly marked estimated.
- Honda's 2009 European service manual (ESM) supplies the K24Z3 automatic's kerb mass (1,607 kg),
  MM7A ratios and final drive, 800 rpm idle and 7,300 rpm fuel cutoff. Tyres remain provisionally
  235/45R18; loaded radius and the engine torque curve still need evidence.
- PCM, VSA, driver Multiplex and cluster markers follow service-manual assembly locations.
  Coordinates are estimated from drawings, not measured CAD. Wheel markers use nominal track
  and wheelbase. Markers without a supported location are omitted from 3D, still accessible in
  the component list. Select a mapped component to see its evidence and location note.
- SRS and stability-control packs provide existing generic simulation behavior. Direct TPMS is
  excluded pending verification of the equipment. The engine-OBD pack is optional and off by
  default: it makes the PCM read the sourced MAF circuit, but its oxygen sensor is the generic
  narrowband cell, whereas the K24Z3 uses an A/F sensor (C29/C30) that is not modelled.

- A 107-branch DC circuit represents the battery/body/engine returns, starting interlock and
  relay, starter solenoid/motor, main 100 A and ignition 50 A fuses, cabin fuel-pump 9 fuse
  (which also feeds PCM C10 IG1), FI MAIN 17, PGM-FI relays 1 and 2, PCM A7/A16 drivers, the
  inertia cutoff upstream of relay 2, and the G101/G603 returns. G101 is shared by the P/N
  starter return and the PCM grounds. Both logical ECM/TCM nodes share the physical PCM supply.
- Battery: the documented 45 Ah battery behind an estimated 0.010 Ohm with state of charge and polarization.
  Cranking sags the terminal to about 10.5 V, lamps drain it with the engine stopped, and the
  cluster, BCM and PCM all see the resulting voltage.
- Charging: ACG 7 feeds the alternator IG terminal and the ELD; the alternator B output joins the
  No.1 100 A junction. The alternator is a 14.5 V / 0.0095 Ohm source from the ESM's rated 105 A at
  13.5 V, limited to 105 A, regulating inside the documented 13.9-15.1 V (checked with the high beams
  on); its 12.7 V low set-point while C is held low is estimated. A resistive B cable lowers the
  charging voltage.
- PCM charging inputs: ALTL (B46) drives the charge lamp over CAN, ALTC (B45) holds the regulator
  at its standard set-point, ALTF (B47) falls with field duty, and the ELD (A24) falls with load.
  Their key-on and running voltages match the PCM terminal table. ELD circuit faults set P1297/P1298.
- Lighting: AS LT MAIN 50 A and DR LT MAIN 40 A behind the ELD feed the MICU lamp outputs through
  their own fuses (driver's 30/28/27, passenger's 4/1/2) to 55 W low beams, 60 W high beams and 5 W
  small lamps, returning through G302 (left front), G201 (right front) and G901 (rear).
- Engine sensors on the PCM 5 V supplies: VCC1/SG1 (C13/C14) feed the MAP sensor (C11) and the
  output shaft speed sensor supply; SG2 (B34) returns ECT1 (B24) and IAT (B32) against PCM
  pull-ups; VCC3/SG3 (C12/C43) feed both throttle position tracks (C20, C21); the pedal sensor
  has independent tracks on VCC4/SG4 (A26/A36, A18) and VCC5/SG5 (A25/A35, A19); the MAF (B31/B33)
  is supplied from PGM-FI main relay 1. Key-on and idle pin voltages follow the terminal table,
  and each input's fault limits are the ESM troubleshooting readings. ECT1, MAP, MAF/IAT, the
  throttle body and the pedal module have 3D markers from the ESM location drawings.
  Each VCC output is separately current-limited and drops with the PCM supply. Circuit codes
  P0107/P0108, P0112/P0113, P0117/P0118, P0122/P0123, P0222/P0223, P2122/P2123, P2127/P2128,
  P2135 and P2138 (and P0102/P0103 with the engine-OBD pack) follow the wiring; DIDs 0x1035-0x1039
  and OBD PIDs 0B, 0F, 49 and 4A report the new inputs. One pedal or throttle track left means
  limp mode (25 % opening); no usable track means idle.
- From the ESM: the crankshaft position sensor (supplied from PGM-FI main relay 1; no pulses means
  crank without start and P0335), the oil pressure switch on B7 (the PCM requests the lamp; replaces the
  generic oil sensor) and ECT sensor 2 at the radiator outlet (P2184/P2185). More components have 3D
  markers from the ESM location indexes.
- Electronic throttle power (0.7.0): fuse No. 18 DBW feeds the ETCS control relay, whose coil the PCM
  grounds through A21; the relay output reaches PCM C1 IG1ETCS, which powers the actuator driver
  (C3/C4, throttle body pins 5/6). A dead C1 sets P1659, an open actuator circuit P2101, a short in
  its wiring P2118 once the pedal is pressed, and A21 grounded P1658 at the key-on relay check. The
  PCM then shuts the electronic throttle down for the drive cycle: the plate rests at its default
  position, a fast idle that ignores the pedal.
- Camshaft sensors A (C45, supplied from fuse No. 7 ACG) and B (C31, from PGM-FI main relay 1) set
  P0340/P0365; the engine keeps running on the crankshaft sensor. The knock sensor (C46) sets P0325,
  tested at 3,000 rpm or more as the ESM troubleshoots it.
- Exhaust sensor heaters: the A/F sensor heater (2.0-2.7 Ohm) is fed by fuse No. 14 through the
  PGM-FI subrelay (A22) and switched by C9; the secondary HO2S heater (5.4-7.3 Ohm) by fuse No. 7
  and B4. They return through the PCM power grounds PG1/PG2. Faults set P0135/P0141. One blown
  fuse 7 shows the charge lamp, P0340 and P0141 together.
- Open circuits, added series resistance and output-to-ground shorts affect downstream loads.
  Fuses latch open after a short; repair the root fault and replace the fuse separately. A
  virtual voltmeter in Faults can measure between any two listed nodes. Each branch shows its
  current, voltage drop and source assumptions; isolated nodes display a floating reading.
- Eleven packaged lessons check capacity/starting, the two-second fuel-pump prime, loaded ground
  tests, P/N lead versus PCM lead versus shared G101 faults, short-circuit/fuse repair (with the
  PCM going offline because fuse 9 feeds its IG1 input), the charging circuit, the PCM charging
  signals and ELD codes, battery/lighting load with a B-cable voltage-drop test, the sensor
  supplies and shared returns, the pedal/throttle track redundancy, the crank sensor, oil pressure
  switch and ECT2 circuits, and the ETCS, camshaft, knock and heater circuits. They run in tests.

## Remaining approximations

The plant still uses the generic torque parabola, shift schedule, converter, thermal, fuel-
consumption, ABS/VSA and SRS models. Parameters omitted from profile.json inherit the automatic-
car training defaults. Full throttle performance is not calibrated to the car. ECM and TCM
remain separate logical training nodes; the real automatic uses a PCM. The TCM does not receive
a separate physical marker. BCM is a logical representation, not a complete MICU/Multiplex
network. DTCs other than P0562, P1297/P1298 and the circuit codes listed above, UDS
services, CAN IDs and wiring paths remain the simulator's training definitions. D/S paddle
logic, EPS, immobilizer, HVAC, the A/F and secondary oxygen sensor signals (only their heaters
are wired), VTC/VTEC solenoids, ignition coils and the transmission sensors are not yet
implemented. Sensor characteristics between documented points, pull-up/pull-down and track
resistances, the 50 mA VCC limit, DTC debounce and the limp reactions are estimates. The
throttle actuator is a 1.5 Ohm resistance (the ESM only gives the 1.0 Ohm replacement limit)
driven by an averaged 2.0 V source; the plate's 6 % default position, the ETCS thresholds and the
key-on relay check are estimates. Heater duty cycles, knock retard and the PCM's run strategy
without camshaft signals are not modelled. The viewer's animated harness is schematic;
electrical branches use the separate extracted functional circuit and do not acquire invented 3D
wire routes.

Circuit resistances, pickup currents and consumer voltage/current thresholds are estimates. The
battery capacity, internal resistance, open-circuit curve and charge acceptance are generic
lead-acid estimates, and its surface-charge settling is shortened to seconds for interactive
training. Motors and bulbs use constant resistance; this omits inrush, back EMF and cold-
filament current. Fuse clearing selects the largest overload above twice the rating, without a
time/current curve. The alternator conducts forward only and is capped at an estimated 100 A; it
has no speed dependence or temperature compensation. The P1297/P1298 thresholds and debounce are
estimates. ALTC is represented by its documented average voltage; the PCM strategy that lowers
the set-point is not documented and not modelled. The ELD characteristic direction and full
scale are estimated. Lamp fuse numbers and grounds are lumped because sheet 19-2 is a low-
resolution scan, and the light mains are assumed to pass through the ELD with No.3-1. PCM A7
follows C10 IG1 as a sense switch, not firmware. Pump prime occurs on an ignition cycle, not on
every possible PCM restart. Loss of pump supply stops the engine without calibrated residual
fuel pressure. The inertia cutoff is a normally closed branch; its open fault represents a
trip/disconnection, without modelling its mechanical crash response. Locations added for
circuits are assembly areas with estimated coordinates; connectors and ground studs without
location evidence remain available in the list and voltmeter without a 3D marker.

Profile records contain source, locator, status and an explanatory note. A documented source
does not establish applicability to every year, market, gearbox or equipment variant. The
same-generation Japanese transmission reference is retained as an estimate, not EU proof.

## Local preparation

From the repository root, using Python 3.11+:

```powershell
python scripts/prepare-honda-addon.py --model 'D:\HONDA\Honda_Accord_VIII_TypeS\honda__accord_sedan_type_s.glb'
$env:ECUSIM_ADDONS_DIR = (Resolve-Path build/honda-addons).Path
./build/honda-verify/EcuDiagSim.exe --vehicle honda-accord-cu2-2009
```

The script stages and hashes a complete schema-2 package in build/honda-addons. Existing
destinations are refused; choose a new --output folder to build another revision. It does not
download, upload, or install assets into the user's persistent add-on folder. The binary model
and original manuals stay outside version control. Schema-1 application versions reject this
package rather than silently substitute generic physical parameters.
