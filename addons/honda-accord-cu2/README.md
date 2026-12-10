# Honda Accord CU2, personal package 0.4.0

Target: 2009 European saloon, Type S, K24Z3 2.4 petrol, five-speed automatic,
left-hand drive. The owner accepts the supplied 2011 exterior as the visual model.
This is an initial simulation profile, not a complete reproduction of Honda control software.

## Available now

- Owner-manual dimensions, fuel capacity and displacement drive the plant and GLB scale.
- Five forward ratios and reverse use a provisional Honda Japan CU2 reference. Their European
  MM7A applicability is not established. All such values are explicitly marked estimated.
- Kerb mass is provisionally 1560 kg within the owner's manual range; tyres are provisionally
  235/45R18. Exact loaded radius, mass, engine curve and redline need more evidence.
- PCM, VSA, driver Multiplex and cluster markers follow service-manual assembly locations.
  Coordinates are estimated from drawings, not measured CAD. Wheel markers use nominal track
  and wheelbase. Markers without a supported location are omitted from 3D, still accessible in
  the component list. Select a mapped component to see its evidence and location note.
- SRS and stability-control packs provide existing generic simulation behavior. Direct TPMS
  and the generic MAF/zirconia engine-OBD pack are excluded pending verification of the Honda
  equipment and sensor architecture. Exclusion is not a claim that the real car lacks any system.

- A 61-branch DC circuit represents the battery/body/engine returns, starting interlock and
  relay, starter solenoid/motor, main 100 A and ignition 50 A fuses, cabin fuel-pump 9 fuse
  (which also feeds PCM C10 IG1), FI MAIN 17, PGM-FI relays 1 and 2, PCM A7/A16 drivers, the
  inertia cutoff upstream of relay 2, and the G101/G603 returns. G101 is shared by the P/N
  starter return and the PCM grounds. Both logical ECM/TCM nodes share the physical PCM supply.
- Battery: an estimated 60 Ah battery behind 0.010 Ohm with state of charge and polarization.
  Cranking sags the terminal to about 10.5 V, lamps drain it with the engine stopped, and the
  cluster, BCM and PCM all see the resulting voltage.
- Charging: ACG 7 feeds the alternator IG terminal and the ELD; the alternator B output joins the
  No.1 100 A junction. The alternator is a 14.5 V / 0.0114 Ohm source derived from the documented
  13.9-15.1 V regulated voltage and 87.5 A at 13.5 V, with an estimated 12.7 V low set-point while
  its C input is held low. A resistive B cable now lowers the charging voltage.
- PCM charging inputs: ALTL (B46) drives the charge lamp over CAN, ALTC (B45) holds the regulator
  at its standard set-point, ALTF (B47) falls with field duty, and the ELD (A24) falls with load.
  Their key-on and running voltages match the PCM terminal table. ELD circuit faults set P1297/P1298.
- Lighting: AS LT MAIN 50 A and DR LT MAIN 40 A behind the ELD feed the Multiplex lamp drivers for
  55 W low beams, 60 W high beams and 30 W of small lamps. The BCM drives these loads, including
  during actuator tests.
- Open circuits, added series resistance and output-to-ground shorts affect downstream loads.
  Fuses latch open after a short; repair the root fault and replace the fuse separately. A
  virtual voltmeter in Faults can measure between any two listed nodes. Each branch shows its
  current, voltage drop and source assumptions; isolated nodes display a floating reading.
- Seven packaged lessons check capacity/starting, the two-second fuel-pump prime, loaded ground
  tests, P/N lead versus PCM lead versus shared G101 faults, short-circuit/fuse repair (with the
  PCM going offline because fuse 9 feeds its IG1 input), the charging circuit, the PCM charging
  signals and ELD codes, and battery/lighting load with a B-cable voltage-drop test. They run in tests.

## Remaining approximations

The plant still uses the generic torque parabola, shift schedule, converter, thermal, fuel-
consumption, ABS/VSA and SRS models. Parameters omitted from profile.json inherit the automatic-
car training defaults. Full throttle performance is not calibrated to the car. ECM and TCM
remain separate logical training nodes; the real automatic uses a PCM. The TCM does not receive
a separate physical marker. BCM is a logical representation, not a complete MICU/Multiplex
network. DTCs other than P0562, P1297 and P1298, UDS services, CAN IDs and wiring paths remain
the simulator's training definitions. D/S paddle logic, EPS, immobilizer, HVAC and sensor
circuits other than the 5 V supply are not yet implemented. The viewer's animated harness is
schematic; electrical branches use the separate extracted functional circuit and do not acquire
invented 3D wire routes.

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
