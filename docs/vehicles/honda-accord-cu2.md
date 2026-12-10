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

The Honda template, baseline lesson and local assembly tool form a usable personal package. This milestone
does not implement the remaining vehicle systems listed below or validate Honda protocol fidelity.

## Remaining work and acceptance criteria

1. **Electrical graph and instruments.** Extract K24Z battery/ignition supplies, fuses, main
   relays, PCM feeds and grounds. Implement open, short and resistance faults and virtual
   meter readings. Verify every connection against a sheet and terminal table. One shared
   supply/ground failure must affect all downstream loads, not just a named ECU toggle.
2. **PCM and engine management.** Model combined PCM power/diagnostic identity, fuel-pump
   prime, starter authorization, immobilizer, documented sensor architecture, throttle and
   idle learning. Verify crank/no-start/stall and repair sequences. No invented Honda CAN IDs.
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


Verification of this milestone:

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
