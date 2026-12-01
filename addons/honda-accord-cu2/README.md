# Honda Accord CU2, personal package 0.1.0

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

- A packaged baseline lesson verifies capacity, the Drive starting interlock and recovery after
  refuelling an empty tank. The tests exercise the same lesson.

## Remaining approximations

The plant still uses the generic torque parabola, shift schedule, converter, electrical,
thermal, fuel-consumption, ABS/VSA and SRS models. Parameters omitted from profile.json inherit
the automatic-car training defaults. Full throttle performance is not calibrated to the car.
ECM and TCM remain separate logical training nodes; the real automatic uses a PCM. The TCM
does not receive a separate physical marker. BCM is a logical representation, not a complete
MICU/Multiplex network. DTCs, UDS services, CAN IDs and wiring paths remain the simulator's
training definitions. D/S paddle logic, EPS, immobilizer, HVAC and detailed power circuits are
not yet implemented. The viewer's harness is schematic, not an extracted Honda netlist.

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
