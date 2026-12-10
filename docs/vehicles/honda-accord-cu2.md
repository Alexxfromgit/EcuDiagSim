# Honda Accord CU2 implementation record

Branch base: feature/addon-packages at 697f2f4. Target fixed by the owner: Europe, 2009,
CU2 Type S, K24Z3 2.4 petrol, automatic, left-hand drive. Personal offline use. Supplied
2011 exterior accepted. No real vehicle, scan reports or CAN captures are available.

## Source inventory

| Source | Useful evidence | Applicability / limitations |
| --- | --- | --- |
| AccordVIIIguide.pdf, 436 PDF pages | Driver controls, indicators, D/S paddles, capacities, dimensions, mass ranges | Russian Honda owner-manual text; several engines and equipment variants, not a VIN build sheet |
| Honda Accord s2008_LA.pdf, 545 PDF pages, Legion-Avtodata 2012 | Circuits, grounds, fuse boxes, pin checks, DTCs, service procedures | Secondary repair publication; check K24Z/AT/LHD and equipment footnotes |
| [Honda Europe launch](https://hondanews.eu/eu/no/cars/media/pressreleases/754/the-all-new-honda-accord) | Original platform and system descriptions | Early launch values; not exact ECU calibration |
| [Honda Japan December 2008 factbook](https://www.honda.co.jp/factbook/auto/ACCORD/200812/21.html) | CU2 five-speed ratio reference | Japanese market; EU MM7A applicability unverified |
| [Honda Europe 2011 press kit](https://hondanews.eu/gb/en/cars/media/pressreleases/3540/honda-accord-press-kit) | Revision history | Contains later transmission changes and UK diesel Type S; do not substitute for 2009 petrol specifications |
| [Honda repair portal](https://www.techinfo.honda-eu.com/en/automobile) | Potential authoritative locations, diagrams, diagnostic procedures | Public portal inspected; subscription repair content not accessed |
| Supplied GLB | Static exterior, metadata attribution | 2011 exterior; 74 meshes, no animations; not mechanical CAD |

No scanned manual pages or binary models are committed. Source references are retained with
the extracted facts. Do not redistribute the manuals as part of an installer.

## Reviewed page map

| Document | Printed pages | PDF pages (1-based) | Topic |
| --- | --- | --- | --- |
| Owner manual | 286-295 | 292-301 | Selector, interlocks, D paddle override, S sequential mode, second-gear launch |
| Owner manual | 418-422 | 424-428 | Dimensions, mass, engine, capacities, suspension/steering |
| Repair manual | 4 | 5 | Engine and gearbox identification, general output table |
| Repair manual | 221-228 onward | 222-229 onward | Fuel sender tests, PCM service, learning, DTCs, terminal checks |
| Repair manual | 397-400 | 398-401 | Module locations, grounds, harnesses |
| Repair manual | 462 | 463 | Electrical diagram symbols |
| Repair manual | 463-465 | 464-469 | R20A/K24Z charging, starting, cooling; select K24Z sheets |
| Repair manual | 473-480 | 484-498 | K24Z engine/AT wiring, sheets 8-1 to 8-15 |
| Repair manual | 485-490 | 503-509 | VSA, EPS, SRS, instruments |

PDF offsets change around split diagram scans. Record both page numbers and sheet labels;
never apply one offset to the whole book. OCR is an index; visually verify terminals, junction
dots, wire colours, component orientation and variant footnotes before implementing circuits.

## Implemented foundation

Schema-2 add-ons can reference immutable, validated profile JSON. Profiles supply bounded
parameter overrides and location evidence. Schema 1 remains supported. The plant, fuel and
crank sensors, transmission gear limit, model alignment/scale and marker inspector consume the profile.
An extended training CAN fuel signal carries the full 65-litre tank to the cluster; the
original sedan payload fields and values are preserved.
Parameter bounds are shared between C++ and Python. Unknown profile fields and missing source
references fail validation. Profiles survive resets, equipment changes and lesson rebuilds.

The Honda template, lessons and local assembly tool form a usable personal package. The
starting/fuel electrical chapter below extends this foundation. Remaining systems are listed
separately; Honda diagnostic protocol fidelity is not established.

## Starting and PGM-FI electrical chapter (0.2.0)

The version-2 profile defines 24 named nodes and 30 resistor branches. A bounded nodal solver
resolves switches, separate relay coils/contacts, shared grounds, load voltage/current and
latched fuse clearing. Islands without a voltage reference remain unknown. Version-1 profiles
and vehicles without a circuit preserve their existing behavior; an older loader rejects v2.
C++ and Python reject the same malformed definitions using shared conformance mutations.

| Extracted circuit | Visually checked source |
| --- | --- |
| Main 100 A / IG MAIN 50 A, ST, starter relay, P/N return to the shared G101 eyelet, direct starter B feed | Repair PDF 467, printed 464, K24Z starting sheet 4 |
| FI MAIN 17 (15 A) feeds the coil and contact of PGM-FI relay 1 | Repair PDF 494, sheet 8-11 |
| Cabin fuse 9 (20 A) feeds PCM C10 IG1 and the pump through the inertia cutoff, then relay 2, pump pins 2/4 and G603 | Repair PDF 495, printed 479, sheet 8-12 |
| PCM C44/C48 ground leads join the P/N return at engine-harness ground G101 | Repair PDF 486, sheet 8-3 |
| PCM A16 low-side drive: key-on first 2 seconds, then high; low while running | Repair PDF 229, printed 228, terminal table |

PCM C10 wakes the PCM through its local ground leads and the G101 eyelet. A7 then pulls
relay 1's coil return low. With ignition off, A7 reads near battery voltage through the coil
and the ECM and TCM sleep. A fault at the G101 eyelet removes the starter relay return and
PCM ground together. A fault on either individual lead interrupts only that lead's circuit.

After the two-second prime, the pump command requires a measured crank signal. It also
respects the existing training SRS fuel cutoff. The physical PCM feed powers both logical
ECM/TCM training nodes. Plant cranking and running depend on supply voltage and load current.

The Faults panel exposes branch faults, current, voltage drop and a two-probe virtual meter.
Blown fuses appear in the active fault list, including when a lesson or single-step operation
triggers clearing. Repairing a short leaves the fuse open until it is replaced. The viewer
shows circuit readings and evidence beside estimated assembly locations. Additional lessons
verify prime and ground drop, separate lead faults and the common G101 eyelet, and a short
that blows fuse 9 after relay 2 releases. Ground shorts return through the chassis and the
negative battery cable.

Known limits: all resistances, load thresholds, relay pickup and instantaneous selective fuse
clearing are estimates. When relay feedback prevents a steady solution, the solver holds
unstable contacts open as needed for the current solve. The graph uses the plant battery voltage without feeding load current
back into battery/charging physics. Main-relay wake logic is functional, not firmware. Motor
inrush/back EMF, fuel-pressure decay, inertia-switch crash mechanics, sensor reference rails,
charging circuits and physical module diagnostic identity remain future work.

## Remaining work and acceptance criteria

1. **Extend electrical coverage.** Starting and PGM-FI supplies/grounds, branch faults and
   voltage measurements are implemented. Add charging, sensor-reference rails and remaining
   loads, then replace estimated electrical properties with applicable specifications. Expand
   shared-supply regression scenarios for every newly extracted circuit.
2. **PCM and engine management.** Model combined PCM diagnostic
   identity, immobilizer, documented sensor architecture, throttle and idle learning. Fuel-pump
   prime and the P/N starting circuit are implemented. Verify crank/no-start/stall and repair sequences. No invented Honda CAN IDs.
3. **Automatic transmission.** Confirm MM7A ratios and final drive, then implement D/S/paddles,
   gear indication and selector locks. Owner-manual recommended shift speeds are advisory,
   not firmware protection thresholds. Separate documented transitions from estimated timing.
4. **Powertrain calibration.** Source torque curve, warm/cold idle, tyres and loaded radius,
   equipment mass, charging and thermal values. Record uncertainty; validate gear/rpm/speed,
   idle stability and performance against applicable evidence before claiming calibration.
5. **Chassis and restraints.** Expand Honda VSA/ABS, EPS, complete SRS and warning behavior.
   Confirm pressure-monitoring equipment; generic direct TPMS must not be assumed fitted.
6. **Body and comfort.** Lighting, MICU/Multiplex, locks/windows/mirrors, wipers, HVAC, rear
   demister, seat heating and documented audio/security functions. Confirm options before
   making them defaults. Start with observable controls and electrical load dependencies.
7. **3D expansion.** Add more service-location evidence, detailed connector views, then mesh
   identification and pivots for wheels, steering, doors and lights. Keep assembly-location
   confidence separate from exact coordinate confidence. Validate heading against the GLB.

Each system requires deterministic regression scenarios covering normal operation, root fault,
downstream behavior, warnings/diagnostics, measurement, repair and reset. Existing generic
vehicle tests must continue to pass. No claims of HDS compatibility or original ECU software
emulation are made without protocol-level evidence.


## Local verification environment

The verification build is `build/honda-verify`, Release with ECUSIM_WERROR=ON and updates off.
MSVC 19.52 diagnoses Qt 6.10.3's generated Vehicle3D AOT code with C4864. The local CMake cache
uses CMAKE_CXX_FLAGS=/wd4864 to suppress that generated-code warning; repository compiler
settings are unchanged. The compiler's helper IPC requires execution outside this task's sandbox.
Qt WebEngine, WebChannel and Positioning 6.10.3 were added to the existing local Qt installation
for native 3D verification. These are development dependencies, not add-on payloads.

The optional local browser check can exercise the actual supplied GLB without publishing it:
set ECUSIM_HONDA_PACKAGE to the staged package directory and run
`node scripts/test-vehicle-profiles.mjs` with the documented Playwright/browser environment.
It verifies upright proportions, exact normalized length, sourced inspector notes and removal
of old generic markers when a component has no profile location.


Foundation verification (0.1.0):

- Native 3D application compiled successfully. 14/14 CTest suites passed, including the Honda
  profile, full 65-litre bus/cluster/OBD reading, baseline lesson, application rebuilds and original
  car/manual/motorcycle regressions. The Node state suite contains 17 passing checks.
- Python packaging/schema suite: 12 tests completed, 5 platform/opt-in installer checks skipped
  on this Windows run. The supplied profile and staged manifest pass their published schemas.
- Browser integration: supplied GLB, alignment/scale, source inspector, marker removal and
  vehicle switching passed. Visual review corrected both the source up axis and reversed heading.
- Native Qt integration: the qrc viewer loaded the model through ecusim-model, reported
  modelLoaded=true, rendered WebGL frames, showed the Honda profile, and normalized length to
  4.725 m. Verified through the page's local debugging protocol, without browser-only model hooks.
  Hidden-window screenshot capture is not supported by this environment; browser PNGs are the
  visual review artifacts. Remote debugging was enabled only for the owned verification process.


Electrical chapter verification (0.2.0):

- Release application and tests compiled with the existing warning-as-error configuration.
  All 15 CTest suites passed. Expanded Honda coverage then passed for all main/PCM feed failures,
  including cases where a healthy starter still cranks while the PCM has lost power.
- All four packaged lessons pass. Shared C++/Python invalid-circuit cases cover bounds, node and
  coil references, source evidence, consumer bindings and refusal of circuits in version 1.
- Python packaging/schema suite: 13 tests, 5 platform/opt-in skips. Node viewer suite: 18 passed.
- Native QML meter test passed: correct initial probes, live differential readings, selection
  preserved across steps and a floating reading with both pump feed and ground disconnected.
- Offline browser checks passed with the supplied GLB and electrical inspector. Visual review
  artifacts are in build/honda-electrical-review. Native Qt loaded the staged 0.2.0 package through
  the real model bridge, rendered WebGL frames and reported the correct 4.725 m normalized length.
- Complete personal payload, including the uncommitted local GLB and integrity inventory, is staged
  in build/honda-electrical-addons/honda-accord-cu2. The source PDFs remain in D:/HONDA.
