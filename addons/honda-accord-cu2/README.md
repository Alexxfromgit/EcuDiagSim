# Honda Accord CU2, personal package 0.2.0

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

- A 30-branch DC circuit represents the starting and PGM-FI wiring. The starter interlock and
  PCM share the G101 eyelet through separate ground leads. FI MAIN 17 feeds the coil and contact
  of main relay 1. Cabin fuse 9 feeds PCM C10 and the fuel pump through the inertia switch and
  relay 2. Both logical ECM/TCM nodes share the physical PCM supply and ground.
- Open circuits, added series resistance and output-to-ground shorts affect downstream loads.
  Fuses latch open after a short; repair the root fault and replace the fuse separately. A
  virtual voltmeter in Faults can measure between any two listed nodes. Each branch shows its
  current, voltage drop and source assumptions; isolated nodes display a floating reading.
- Four packaged lessons check capacity/starting, the two-second fuel-pump prime, loaded ground
  tests, no-crank faults, shared PCM power loss and short-circuit/fuse repair. They run in tests.

## Remaining approximations

The plant still uses the generic torque parabola, shift schedule, converter, charging/battery,
thermal, fuel-consumption, ABS/VSA and SRS models. Parameters omitted from profile.json inherit
the automatic-car training defaults. Full throttle performance is not calibrated to the car.
ECM and TCM remain separate logical training nodes; the real automatic uses a PCM. The TCM
does not receive a separate physical marker. BCM is a logical representation, not a complete
MICU/Multiplex network. DTCs, UDS services, CAN IDs and wiring paths remain the simulator's
training definitions. D/S paddle logic, EPS, immobilizer, HVAC, charging and sensor reference
circuits are not yet implemented. The viewer's animated harness is schematic; electrical branches
use the separate extracted functional circuit and do not acquire invented 3D wire routes.

Circuit resistances, pickup currents and consumer voltage/current thresholds are estimates.
Motors use constant resistance; this omits inrush, back EMF and speed-dependent current. Fuse
clearing selects the largest overload above twice the rating, without a time/current curve.
The generic battery voltage is the external source; circuit current does not feed back into its
state of charge or alternator loading. PCM main-relay wake/control is simplified. Pump prime
occurs on an ignition cycle, not on every possible PCM restart. Loss of pump supply stops the
engine without calibrated residual fuel pressure. The inertia cutoff is a normally closed branch;
its open fault represents a trip/disconnection, without modelling its mechanical crash response.
Locations added for circuits are assembly areas with estimated coordinates; connectors and ground
studs without location evidence remain available in the list and voltmeter without a 3D marker.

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
