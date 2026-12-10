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
| Honda Accord ESM, Europe 2009 (TL1, edition 1, March 2008), English, owner's disc | Design specifications, PCM inputs/outputs, DTC troubleshooting readings, fuse indexes, ground identification, wiring book, component locations, service tests | Manufacturer source; covers R20A/K24Z, M/T/A/T, LHD/RHD; page keys are cited with each fact |

No scanned manual pages or binary models are committed. Source references are retained with
the extracted facts. Do not redistribute the manuals as part of an installer.

## Reviewed page map

| Document | Printed pages | PDF pages (1-based) | Topic |
| --- | --- | --- | --- |
| Owner manual | 286-295 | 292-301 | Selector, interlocks, D paddle override, S sequential mode, second-gear launch |
| Owner manual | 418-422 | 424-428 | Dimensions, mass, engine, capacities, suspension/steering |
| Repair manual | 4 | 5 | Engine and gearbox identification, general output table |
| Repair manual | 221-228 onward | 222-229 onward | Fuel sender tests, PCM service, learning, DTCs, terminal checks |
| Repair manual | 225 | 226 | K24Z DTC table: P0562, P1297/P1298 (ELD; ACG fuse 7 among causes), P1549 |
| Repair manual | 229-231 | 230-232 | PCM terminal table continued: B45 ALTC 7.5 V, B46 ALTL 0 V / Vb, B47 ALTF 0.5-3.0 V |
| Repair manual | 494-495 | 513-514 | Sheets 19-1/19-2: headlamps without daytime lights; PDF 514 is a low-resolution scan |
| Repair manual | 243-244 | 244-245 | K24Z charging check: 13.9-15.1 V regulated, at least 87.5 A at 13.5 V |
| Repair manual | 397-400 | 398-401 | Module locations, grounds, harnesses; K24Z3 G101 on the engine harness (printed 400) |
| Repair manual | 462 | 463 | Electrical diagram symbols |
| Repair manual | 463-465 | 464-469 | R20A/K24Z charging, starting, cooling; select K24Z sheets (K24Z charging sheet 2 is PDF 465) |
| Repair manual | 473-480 | 484-498 | K24Z engine/AT wiring, sheets 8-1 to 8-15 |
| Repair manual | 485-490 | 503-509 | VSA, EPS, SRS, instruments |
| Repair manual | 222-226 | 223-227 | K24Z DTC table: sensor circuit codes P0102-P0123, P0222/P0223, P2122-P2138 |
| Repair manual | 228-232 | 229-233 | PCM connectors A/B/C: VCC1-VCC5, SG1-SG5, sensor inputs with key-on/idle voltages |
| Repair manual | 474 | 487 | Sheet 8-4: MAF/IAT, ECT1 (SG2 splice), MAP and output shaft sensor (VCC1/SG1) |
| Repair manual | 476 | 491 | Sheet 8-8: throttle body (VCC3/SG3, TPSA/TPSB), pedal sensor (VCC4/SG4, VCC5/SG5) |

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
| Main 100 A / IG MAIN 50 A, ST, starter relay, P/N return to G101, direct starter B feed | Repair PDF 467, printed 464, K24Z starting sheet 4 (G101 also legible on R20A sheet 3, PDF 466) |
| FI MAIN 17 (15 A) feeds both PGM-FI relay 1 coil and contact; PCM A7 sinks the coil | Repair PDF 494, sheet 8-11; PDF 229: A7 is Vb with ignition OFF, about 0 V ON |
| Pump fuse 9 (20 A, YEL F2) feeds PCM C10 IG1 and the inertia switch; inertia (RED, N16) feeds relay 2; relay 2 (PNK, D10) feeds pump pin 2; pin 4 to G603 | Repair PDF 495, printed 479, sheet 8-12 |
| PCM C44/C48 LG1/LG2 returns spliced to G101 | Repair PDF 486, sheet 8-3 |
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
inrush/back EMF, fuel-pressure decay, inertia-switch crash mechanics, sensor reference rails
and physical module diagnostic identity remain future work. Charging: see the 0.3.0 chapter.

### Review corrections (0.3.0)

A visual re-check of the cited sheets at native scan resolution found four topology errors in
0.2.0. All are corrected in the profile, lessons and tests:

| 0.2.0 assumption | Source shows | Diagnostic consequence |
| --- | --- | --- |
| P/N switch returned to a separate G501 | P/N pin 10 BLK goes to G101, the PCM ground (G501 is under the dash) | One open G101 eyelet now causes no-crank and PCM loss together; the P/N lead and the PCM leads remain separable faults |
| PCM C10 IG1 and main relay 1 coil fed from cabin ACG 7 | C10 IG1 is on the fuel-pump fuse 9 output; the relay 1 coil is on FI MAIN 17 | A blown fuse 9 takes the PCM offline as well as the pump; A7 reads Vb with ignition OFF, as the terminal table states |
| Inertia switch between relay 2 and the pump | Inertia switch between fuse 9 and relay 2 (RED, N16); relay 2 output is the PNK pump feed | A tripped switch leaves PCM IG1 powered and the RED wire dead even during prime |
| PCM A7 driver followed the key directly | PCM wake follows C10 IG1 and needs the PCM ground | Losing fuse 9, the IG1 input or the PCM ground drops main relay 1 |

ACG 7 is the alternator IG supply (charging sheet 2) and is now used for that purpose. Lesson 03
was rewritten around the shared ground; lesson 04 now expects the PCM to go offline with fuse 9.

## Charging chapter (0.3.0)

The solver gained a `source` branch: a controlled EMF behind its resistance, gated by a control
and optionally by a coil current, open while inactive. C++ and Python validate it identically;
the JSON Schema checks structure and ranges only (see the validation note in the 0.4.0 chapter).

| Extracted circuit | Visually checked source |
| --- | --- |
| IG1 to cabin No.7 ACG 15 A (BLK/RED, F14) to alternator IG pin 1 (BLK/YEL) | Repair PDF 465, printed 463, K24Z charging sheet 2; PDF 495 fuse legend |
| Alternator B (BLK) joins the battery feed after No.1 100 A | Repair PDF 465, sheet 2 |
| 13.9-15.1 V regulated output at 2000 rpm with headlights; at least 87.5 A at 13.5 V | Repair PDF 244-245, printed 243-244 |

The alternator is derived as 14.5 V behind (14.5 - 13.5) / 87.5 = 0.0114 Ohm, active while the
engine runs, the generic alternator fault is clear and the IG terminal draws current. The plant
charges only while that source delivers current to the battery; otherwise it discharges at the
existing failed-alternator rate while the engine keeps running. Lesson 05 separates a missing IG
supply (no output at B) from a broken B cable (output at B, none at the battery).

Known limits of 0.3.0 (battery, ELD and ALT signal lines) are addressed in 0.4.0 below.

## Battery, charging signals and lighting chapter (0.4.0)

Solver additions are validated by C++ and Python against shared mutation cases. The JSON Schema
also runs against those cases. Checks that depend on relationships between fields, such as
cross-references and unique branch IDs, are marked `schemaRejects: false` in the fixtures.

- `battery`: the battery node becomes an EMF behind its internal resistance. The simulation owns
  a lead-acid state (state of charge and a polarization voltage whose resistance rises steeply as
  the battery fills) and feeds the solved terminal voltage back as the vehicle's battery voltage.
  At zero usable charge the battery can only accept current.
- Sources may select `lowVolts` while a sensed voltage is low, or `track` a branch current
  linearly. Relays may follow a source's active state and may be normally closed.
- `signals` name PCM input node pairs; the ECM reads them, requests the charge lamp over CAN
  (`ECM_Status.ChargeWarnReq/Valid`) and runs P1297/P1298. DIDs 0x1030-0x1034 expose the readings.
- Lighting controls (`parking`, `low_beam`, `high_beam`) follow the BCM outputs, including diagnostic
  overrides. Solved lamp current drives the diagram and the left low-beam fault monitor (B1601).
- Drift of the battery EMF and dynamic sources is solved at the 10 ms cadence; switch, control and
  fault changes still re-solve immediately.

| Extracted behaviour | Source | Status |
| --- | --- | --- |
| B46 ALTL about 0 V key ON, Vb running; L pulled low while not generating | PDF 232 table; PDF 465 sheet 2 | Documented voltages; regulator stage modelled |
| B45 ALTC about 7.5 V running; C held low selects a low set-point | PDF 232 table | 7.5 V documented; 12.7 V low set-point and C pull-up estimated |
| B47 ALTF 0.5-3.0 V with load | PDF 232 table | Range documented; linear map to alternator current derived |
| A24 ELD 0.1-4.8 V with load; supply from ACG 7, ground G301, PCM 5 V pull-up | PDF 229, 465; DTCs PDF 226 | Range and causes documented; characteristic direction and 100 A full scale estimated |
| PCM VCC about 5.0 V | PDF 229-232 tables | Documented |
| AS LT MAIN 50 A, DR LT MAIN 40 A, Multiplex lamp drivers; 55/60/5 W bulbs | PDF 513-514 | Feeds and wattages documented; lamp fuses/grounds lumped |
| Battery 45 Ah (20 h), 0.010 Ohm, 85 % initial charge | ESM electrical ratings (0.5.1) | Capacity documented; resistance and charge estimated |
| P1297/P1298 at A24 below 0.08 V / above 4.92 V for 3 s | PDF 226 gives codes and causes only | Thresholds and debounce estimated |
| Alternator rectifier and 100 A output limit | PDF 244: at least 87.5 A at 13.5 V | Forward-only conduction modelled; limit estimated |

Diagnostic behaviour now available: cranking sag to about 10.5 V; charging settles inside the
documented 13.9-15.1 V; lamps drain the battery with the engine stopped and load the alternator
when running (ALTF and ELD respond); an open ACG fuse lights the charge lamp at once and sets
P1298; an open L wire hides the key-on charge lamp; a shorted C line undercharges without a lamp;
a resistive B cable shows a measurable drop and a lower battery voltage. Lessons 06 and 07 cover
these. Cluster ownership of the charge lamp moves to the PCM only for vehicles whose circuit wires
the L input; other vehicles keep the generic voltage-based lamp.

Known limits: battery constants and charge acceptance are generic estimates with surface-charge
settling shortened to seconds; the PCM's load-dependent ALTC strategy and P1549 are not modelled;
lamp inrush is not represented (individual lamp fuses and grounds were added in 0.5.1); light mains are assumed to pass
through the ELD with No.3-1.

## Engine sensor circuits chapter (0.5.0)

The solver gained sensor elements. A branch `sensor` follows a plant value: a `thermistor` load
against its PCM pull-up, the `upper`/`lower` halves of a potentiometer track, or an active `output`
source. The simulation passes each wired sensor's nominal pin voltage; the element is sized so a
healthy circuit reproduces it, and the PCM reads the solved pin voltage. Open supplies, returns
and signals, shorts and shared references therefore act through the wiring. The `sensors`
section names each PCM input pair with evidence and an optional characteristic `curve`. Limits rose
to 96 nodes and 160 branches; elimination now uses forward elimination and back substitution.

| Extracted circuit | Visually checked source |
| --- | --- |
| VCC1 C13 (YEL/RED) and SG1 C14 (GRN/WHT) through the 24-pin junction to MAP pins 1/3 and the output shaft speed sensor; MAP signal C11 (GRN/RED) | Sheet 8-4, PDF 487; C11 about 3.0 V key-on, 1.0 V idle (PDF 232) |
| SG2 B34 (GRN/BLK) spliced to ECT1 pin 2 and MAF/IAT pin 4; ECT1 B24 (RED/WHT), IAT B32 (RED/YEL) | Sheet 8-4, PDF 487; B24 0.1-4.8 V, B32 0.1-4.0 V, about 1.8 V warm (PDF 231) |
| MAF pin 3 YEL/BLK supply (off-sheet E, the PGM-FI main relay 1 output that feeds the injectors), VG+ B31 (RED/BLK), VG- B33 (BLK/BLU) | Sheet 8-4, PDF 487; sheet 8-1, PDF 484; B31 about 1.3 V idle (PDF 231) |
| Throttle body: VCC3 C12 (BLU) pin 2, SG3 C43 (GRN) pin 4, TPSA C20 (RED/BLK) pin 1, TPSB C21 (RED/BLU) pin 3 | Sheet 8-8, PDF 491; C20 0.8/3.9 V, C21 1.7/4.1 V (PDF 233) |
| Pedal sensor: VCC4 A26 (RED/BLK) pin 3, SG4 A36 (BLU/RED) pin 2, APSA A18 (YEL/BLK) pin 1; VCC5 A25 (BRN/WHT) pin 6, SG5 A35 (GRN) pin 5, APSB A19 (BLK) pin 4 | Sheet 8-8, PDF 491; A18 1.0/4.8 V, A19 0.5/2.4 V (PDF 229) |
| Sensor circuit codes P0102/P0103, P0107/P0108, P0112/P0113, P0117/P0118, P0122/P0123, P0222/P0223, P2122/P2123, P2127/P2128, P2135, P2138 | DTC table PDF 223-227; no separate VCC codes are listed |

| Value | Evidence | Status |
| --- | --- | --- |
| VCC outputs 5.0 V, held while the PCM is powered | Terminal tables | Documented; 1 Ohm output and 50 mA limit estimated |
| TP A/B and pedal A/B characteristics | Released/pressed voltages | Documented end points, linear between |
| MAP 3.0 V at 101.3 kPa, 1.0 V at idle | Terminal table | Documented; idle taken as 30 kPa, plant MAP model estimated |
| ECT1/IAT NTC characteristics, 2.2 kOhm pull-ups | Ranges only | Estimated inside the documented ranges |
| MAF characteristic | 1.3 V at idle | Idle point documented, rest estimated |
| 1 MOhm signal pull-downs, track resistances | None | Estimated |
| Per-sensor range limits (0.5.1: ESM DTC troubleshooting readings) | ESM P0102-P2128 pages | Documented; debounce, 10 % correlation and limp reactions estimated |
| A25 colour BRN/WHT | Sheet 8-8 and the ESM terminal table | Documented (the secondary table's Br/B was a misprint) |

Diagnostic behaviour now available: key-on and idle terminal voltages match the tables; an open
SG2 reads ECT1 and IAT cold together (P0118 + P0113) with substitute values; a short on VCC3 loses
both throttle tracks (P0122 + P0222), switches the throttle control off and leaves VCC1 working;
an open SG1 floats the MAP high (P0108) and an open VCC1 reads low (P0107); one lost pedal or
throttle track gives limp mode; a resistive pedal B connection can stay in range and still disagree
(P2138). A TP A/B correlation fault (P2135) closes the throttle and holds it closed until the
ignition is switched off. The physical MAF loses its output with an open supply or VG- return.
The optional engine-OBD pack monitors that input for P0102. Lessons 08 and 09 cover sensor supplies,
returns, and track redundancy.

Known limits: the engine-OBD pack's oxygen sensor is a generic narrowband cell (the K24Z3 uses an
A/F sensor), so the pack stays optional. ECT2 (A34), knock, cam and crank sensor wiring, the A/F
and secondary oxygen sensors, the oil pressure switch (B7) and the transmission sensors on SG2/VCC2
are not wired. The output shaft speed sensor is a supply load only. Sensor locations were
added in 0.5.1 from the ESM location drawings. The ETCS relay, DBW fuse 18 and the throttle motor are not
part of the circuit.

## Honda ESM cross-check (0.5.1)

The owner supplied Honda's own Electronic Service Manual for the European 2009 Accord. It was
indexed (2,964 contents entries, 3,358 pages); diagrams were read by composing each figure with its
text overlay. The ESM confirms the extracted circuits and replaces most estimates in the
implemented areas:

| Area | ESM evidence | Change |
| --- | --- | --- |
| PCM terminals A/B/C (49P, K24Z) | ECM/PCM Inputs and Outputs | Every modelled pin, colour and voltage confirmed; A25 VCC5 is BRN/WHT |
| Grounds | Ground Circuit Identification | G101 (PCM, engine harness), G301 (ELD), G603 (fuel pump) confirmed |
| Charging | Alternator specifications, charging troubleshooting, wiring sheet 9 | Rated 105 A at 13.5 V: 0.0095 Ohm, limited at 105 A (was 87.5 A / 100 A estimate); 13.9-15.1 V check uses the high beams; IG fuse No.7 is 15 A |
| Battery | Design specifications | 45 Ah (20 h) instead of an estimated 60 Ah; service load test 135 A for 15 s above 9.6 V |
| Lighting | Headlight circuit diagram, fuse indexes, ground identification | Individual fuses (driver's 30/28/27, passenger's 4/1/2), MICU outputs (F21, F13, F10/D11, E10, E2, E12), grounds G302, G201, G901; 55 W H11, 60 W HB3, 5 W small lamps |
| Sensor limits | DTC troubleshooting HDS readings | MAP 0.23/4.49 V (3/160 kPa), MAF 0.1/4.89 V (0/202 g/s), ECT/IAT 0.08/4.90 V (180/-40 degC), TP 0.3/4.8 V, APP A 0.2/4.9 V, APP B 0.2/4.0 V |
| Sensor characteristics | Same readings | MAP linear through both points (2.90 V atmospheric, 1.0 V at 31 kPa); ECT/IAT and MAF end points documented, shapes between them still estimated |
| ELD | P1297/P1298 troubleshooting | HDS reads amperes: 72 A or more at the low-voltage code, 0.2 A or less at the high one; confirms voltage falls with load |
| Vehicle | Design specifications, idle speed inspection, fuel supply description | K24Z3 A/T kerb mass 1,607 kg; MM7A ratios 2.651/1.613/1.081/0.772/0.566, R 2.000, final 4.437 (now documented); idle 800 +/- 50 rpm in P/N; fuel cutoff 7,300 rpm; track 1.5925 m |
| 3D | PGM-FI and ETCS component location indexes | Markers for ECT1, MAP, MAF/IAT, throttle body and pedal module (assembly documented, coordinates estimated from the perspective drawings) |

Also recorded but not yet modelled: starter 1.6 kW (bench draw 80 A or less at 11.5 V), fuel
pressure 330-380 kPa, deceleration fuel cut above 850 rpm (A/T) and 5,000 rpm stationary cut,
ECT2 on A34 with VCC6/SG6, oil pressure switch B7, the A/F sensor (C29/C30, about 2.2/1.8 V at idle),
the ETCS relay and DBW fuse 18, P1549 and P16BB/P16BC. The secondary Legion-Avtodata book remains
cited where its page numbers were the original extraction source. The online parts catalogue
offered as a fallback was not needed.

## ESM circuits, markers and knowledge base (0.6.0)

The owner's ESM was converted into a local Markdown knowledge base (`scripts/honda_esm_kb.py`, see
docs/vehicles/honda-esm-knowledge-base.md); it is kept outside the repository. Earlier chapters were
re-checked against Honda's own diagrams: the starting circuit (starter cut relay, P/N return to G101),
the fuel pump circuit (fuse 9, inertia switch, relay 2, A16) and the charging circuit match.

| Added from the ESM | Evidence | Behaviour |
| --- | --- | --- |
| CKP sensor: pin 3 YEL/BLK from PGM-FI main relay 1, pin 2 BRN/YEL logic ground, pin 1 BLU/YEL to C32 with a PCM pull-up | Wiring sheet 12 (K24Z3 PCM), P0335 troubleshooting, fuse 17 | Pulses only while the line averages 1.0-4.0 V (estimated): an open supply cranks without starting, a grounded signal stalls the engine; P0335 |
| Oil pressure switch on B7 (YEL/RED), 12 V PCM pull-up, closed on lost pressure | Low oil pressure indicator circuit diagram and troubleshooting, switch and pressure tests | Replaces the generic oil sensor: lamp at key-on, off running; grounded wire keeps it on, open wire hides the key-on check; switching point 30 kPa estimated |
| ECT sensor 2 at the radiator outlet, A34 YEL/RED, SG6 A10 | Terminal table, P2184/P2185 troubleshooting, cooling location index | Thermistor on the ECT1 characteristic; P2184/P2185 at 0.08 / 4.90 V; radiator outlet temperature modelled from the thermostat (estimated) |
| 3D markers: CKP, oil pressure switch and pump, ECT2 and water pump, ATF temperature sensor, A/F sensor, ignition coils, throttle body, intake duct, alternator, left low beam, yaw-rate and steering-angle sensors, SRS unit | Component location indexes (PGM-FI, lubrication, cooling, A/T, ignition, ETCS, intake, EPS, VSA, SRS) | Assembly locations documented; coordinates estimated |

The solver now treats a relay whose own switching removes its coil current (the PCM A7 driver with
its ground open) as a chattering relay held released, instead of failing the whole network; with
the PCM ground open, the oil switch pull-up gives the floating PCM ground a sneak return, so it reads
about 7 V rather than near battery voltage. Lesson 10 covers the three circuits. Add-on 0.6.0.

## Electronic throttle, camshaft, knock and heater circuits (0.7.0)

Traced from the ESM wiring diagram sheets 1 (under-hood fuse/relay box, LHD) and 12 (K24Z3 PCM),
the 49P terminal tables and the K24Z DTC troubleshooting pages.

| Circuit | ESM evidence | Behaviour |
| --- | --- | --- |
| ETCS control relay: fuse No. 18 DBW (15 A) to relay pin 1, coil pin 4 from the PGM-FI main relay 1 output, coil return pin 3 to A21 (WHT), output pin 2 to C1 IG1ETCS (BLU, YEL/GRN) | Sheet 1 D; sheet 12; P1658/P1659 troubleshooting; fuse index (fuse 18) | C1 at battery voltage and A21 about 0 V with the ignition ON. A dead C1 (fuse, relay, coil feed, A21 or C1 wire) sets P1659; A21 grounded keeps the relay energised during the key-on check: P1658 |
| Throttle actuator: PCM C3 ETCSM- (GRN/YEL) and C4 ETCSM+ (BLU/RED) to throttle body pins 5/6, C2 PGM ETCS (BLK) to G101 | Sheet 12; terminal table (C3 about 0/2.0 V released/pressed, C4 about 0 V); P2101 and P2118 troubleshooting | An open actuator or insufficient power at the motor sets P2101. Either lead shorted to ground sets P2118 once the pedal is pressed. The shutdown and its DTC latch until key-off, including across ECU resets and memory clears. The unpowered plate rests at its default position |
| CMP sensor A: pin 3 BLK/YEL from fuse No. 7 ACG, pin 2 BRN/YEL logic ground, pin 1 BLU/WHT to C45 | Sheet 12; P0340 troubleshooting (battery voltage at pin 3 from fuse 7, about 5 V at pin 1 unplugged) | No pulses: P0340; the engine keeps running on the CKP sensor |
| CMP sensor B: pin 3 YEL/BLK from PGM-FI main relay 1, pin 2 BRN/YEL, pin 1 GRN to C31 | Sheet 12; P0365 troubleshooting; fuse index (fuse 17) | No pulses: P0365 |
| Knock sensor: pin 1 RED/BLU (shielded) to C46, case grounded to the block | Sheet 12; P0325 troubleshooting (held at 3,000-4,000 rpm) | An open or grounded C46 sets P0325 at 3,000 rpm or more, not at idle |
| A/F sensor heater: fuse No. 14 FI SUB (15 A) feeds the PGM-FI subrelay coil (returned by A22 SUBRLY) and contact; contact to sensor pin 3 (WHT, WHT/BLK), heater 2.0-2.7 Ohm, pin 4 GRN to C9 AFSHTC | Sheet 1 B-C; sheet 12; P0135 troubleshooting; terminal table (C9 battery voltage key-on, pulses warm) | No heater current while switched on, or no voltage at C9 while off: P0135 |
| Secondary HO2S heater: pin 4 BLK/YEL from fuse No. 7, heater 5.4-7.3 Ohm, pin 3 BLK/WHT to B4 SO2SHTC | Sheet 12; P0141 troubleshooting; terminal table (B4) | As the A/F heater: P0141. One open fuse 7 gives the charge lamp, P0340 and P0141 together |
| PCM power grounds PG1 B10 and PG2 B1 (BLK) to G101 | Sheet 12; terminal table | The heater drivers return through them, not through the C44/C48 logic ground |

| Value | Evidence | Status |
| --- | --- | --- |
| Heater resistances 2.35 / 6.35 Ohm | P0135 step 10 (2.0-2.7 Ohm), P0141 step 8 (5.4-7.3 Ohm) | Documented ranges, middle used; hot resistance rise not modelled |
| Actuator 1.5 Ohm | P2118 step 12 replaces the body at about 1.0 Ohm or less | Estimated above the documented limit |
| Actuator drive: averaged 2.0 V at C3 behind 0.1 Ohm, 10 % holding level, 10 A limit; C4 low side 0.1 Ohm | Terminal table C3/C4 readings | Estimated |
| Default plate position 6 % (fast idle about 1,170 rpm in P) | None | Estimated |
| ETCS thresholds 6 V (C1), motor voltage/current binding thresholds, 4 A overcurrent, 40 mA drive/return imbalance at 25 % drive or higher; 100 ms key-on relay check; debounces | Code titles and troubleshooting only | Estimated |
| CMP/knock 1.0-4.0 V pulse window, 2.2 kOhm CMP pull-ups, 47 kOhm knock bias | ESM unplugged reading about 5 V at the CMP signal | Pull-ups derived, values estimated |
| Heater check 6 V / 1 A, 10 kOhm driver sense, 2 s debounce; drivers released for 2 ms every 100 ms to check terminal voltage while running | Terminal table (battery voltage key-on, pulses warm) | Estimated diagnostic timing |

Engine and validators: circuits may now have 128 nodes and 192 branches (the Honda circuit uses 123
and 175). The averaged throttle driver draws its output power through C1, so the DBW fuse
current and voltage drop vary with motor load. The PCM reads `ig1etcs`, `af_heater` and `ho2s_heater`,
checks the `throttle_actuator` and heater loads, and compares the `throttle_drive` source with
the `throttle_return` load to detect current bypassing either output. Camshaft speed reads half
crankshaft speed, and the knock sensor shows activity on a unitless 0–1 scale. A
consumer's minimum voltage may be as low as 0.1 V. A wired ETCS replaces the generic P0121 monitor,
which the Honda code table does not have. DIDs 0x103E-0x1045 report C1, the actuator driver
current, C45, C31, C46, C9, B4 and the ETCS state.

Known limits: the A/F sensor and secondary HO2S signal circuits (C29/C30, B36) are not wired, so the
heaters have no effect on mixture control; knock retard, VTC and the PCM's strategy without camshaft
signals are not modelled; the knock signal is represented by an average level so DC wiring faults
show. The ignition coil relay (fuse 13, coil returned by A7 with PGM-FI main relay 1) and the
ignition coils are next on sheet 1 and 12. Lesson 11 covers the circuits. Add-on 0.7.0.

## Remaining work and acceptance criteria

1. **Extend electrical coverage.** Starting, PGM-FI, charging, battery, PCM charging inputs, the
   VCC1/3/4/5 sensor supplies with MAP, ECT1, ECT2, IAT, MAF, TP and pedal sensors, the crankshaft,
   camshaft and knock sensors, the oil pressure switch, the ETCS relay and throttle actuator, the
   exhaust sensor heaters and headlamp loads are implemented. Add the A/F and secondary oxygen sensor
   signals (replacing the generic narrowband cell), the ignition coil relay and coils, VTC/VTEC
   solenoids, the transmission sensors on SG2/VCC2, the remaining body loads, then replace estimated
   electrical properties with applicable specifications. Expand shared-supply regression scenarios
   for every newly extracted circuit.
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
  in build/honda-electrical-addons/honda-accord-cu2. The source PDFs remain in the owner's local copy.


Review and charging chapter verification (0.3.0):

- Cited sheets re-rendered at native scan resolution (PDF 229, 401, 465-467, 486, 494, 495) and
  traced wire by wire; findings are in the review-corrections table above.
- Release application and tests compiled with warnings as errors. All 15 CTest suites passed;
  the Honda electrical suite has 46 checks, including the terminal-table A7 states, shared G101,
  the four charging fault paths and all five packaged lessons.
- Python packaging/schema suite: 13 tests, 5 platform/opt-in skips, with jsonschema available so
  the profile and staged manifests are checked against the published schemas. 24 shared invalid
  circuit mutations are rejected by both validators. Node viewer suite: 18 passed.
- Not repeated for 0.3.0: the native Qt/WebGL viewer check, the offline browser check with the
  supplied GLB, and restaging the personal payload under build/.


Battery, charging signals and lighting verification (0.4.0):

- PCM terminal tables (PDF 229-232), DTC table (PDF 226), charging sheet (PDF 465) and lighting
  sheets (PDF 513-514) rendered and read; the low resolution of PDF 514 is recorded above.
- All 15 CTest suites passed with warnings as errors. The Honda electrical suite has 59 checks,
  including terminal-table voltages, cranking sag, charging range, lamp load, the charge lamp, the
  ALTC set-point, all four ELD fault paths and all seven packaged lessons. The native QML test now
  also checks the battery readout in the Faults panel.
- Python packaging/schema suite: 13 tests, 5 platform/opt-in skips. 37 shared invalid-circuit
  mutations are rejected by both validators. Node viewer suite: 18 passed.
- Offline browser check with the supplied GLB passed (profile markers, source inspector, marker
  removal, vehicle switching); review images are in build/honda-0.4-review.
- Native Qt check passed against the staged package: the app loaded the GLB through its model
  bridge (normalised length 4.725 m, WebGL frames rendered), showed the 0.4.0 profile summary and
  opened the alternator, ELD, headlamp, G101 and ALTL components with their location evidence.
  QtWebEngine's DevTools endpoint lacks browser-context support, so the page was inspected over raw
  DevTools; remote debugging was enabled only for that verification process.
- The complete personal payload, including the uncommitted local GLB and integrity inventory, is
  staged in build/honda-0.4-addons/honda-accord-cu2.


Independent review follow-up (0.4.0):

- A separate read-only review found an active alternator could draw current back from the battery
  after a C-line short; sources now conduct forward only and the L terminal follows the regulator's
  active state. Other fixes: per-input wiring flags (a missing ELD can no longer set P1298), a
  100 A alternator limit, the generic motorcycle OBD PID 04 scale restored, anchored ID patterns
  (no trailing newline), integral-float version numbers accepted by the Python tools, a blown fuse
  kept when a fault is re-injected on it, ST staying live while the key is held, id-based
  conformance paths, non-blank name patterns and a schema pass over the shared cases.
- The rectifier is an explicit per-source `rectifier` flag: driven outputs (ELD, ALTC, FR) must
  also sink current against their pull-ups. An idle rectified output uses a small reverse-current
  tolerance so rounding cannot toggle it until the solver gives up.
- Verification after the fixes: 15/15 CTest suites; the Honda suite has 64 checks, including a
  per-millisecond settling check with the B cable open and a minimal-circuit current-limit test.
  44 shared invalid-circuit cases; the new schema pass agrees with every `schemaRejects` mark.
  Python suite 14 tests (5 platform/opt-in skips); Node viewer suite 18 passed.


Engine sensor circuits verification (0.5.0):

- PCM terminal tables (PDF 229-233), DTC table (PDF 223-227) and sheets 8-1, 8-4 and 8-8 (PDF 484,
  487, 491) rendered at native scan resolution and traced pin by pin.
- All 15 CTest suites passed with warnings as errors. The Honda electrical suite has 76 checks,
  including terminal-table voltages, every wired sensor against its characteristic, shared SG2,
  VCC3 short, MAP supply and return, MAF supply and VG-, pedal and throttle track loss, pedal
  correlation, element-only sensor faults, an unchanged generic vehicle and all nine lessons.
- Python packaging/schema suite: 14 tests, 5 platform/opt-in skips. 61 shared invalid-circuit cases;
  the schema pass agrees with every `schemaRejects` mark. Node viewer suite: 18 passed.
- Offline browser check with the supplied GLB passed against the staged 0.5.0 package in
  build/honda-0.5-addons/honda-accord-cu2. The native Qt viewer check was not repeated: this chapter
  adds no 3D markers or viewer changes.


ESM cross-check verification (0.5.1):

- All 15 CTest suites passed. The Honda electrical suite has 79 checks, adding documented sensor
  thresholds (including APP B's 4.0 V limit), individual lamp fuses and grounds (open G302, a short
  that blows No.30 alone) and the ESM service specifications; lesson 05 now checks the charging
  voltage with the high beams on.
- Python packaging/schema suite: 14 tests, 5 platform/opt-in skips; 63 shared invalid-circuit cases.
  Node viewer suite: 18 passed.
- Offline browser check passed with the supplied GLB against build/honda-0.5-addons (0.5.1); it now
  uses an unmapped crankshaft sensor for the no-generic-marker rule and checks the ECT marker's ESM
  location evidence. Review images are in build/honda-0.5-review.


ESM circuits verification (0.6.0):

- All 15 CTest suites passed. The Honda electrical suite has 84 checks, adding the CKP supply and
  signal faults, the oil pressure switch (key-on, running, pump failure, grounded and open wire),
  ECT2 codes, the chattering-driver case and lesson 10.
- Python suite: 17 tests including the knowledge-base converter (5 platform/opt-in skips); CI now runs
  every tests/test_*.py. Node viewer suite: 18 passed. Offline browser check passed against
  build/honda-0.6-addons with 67 components; review images in build/honda-0.6-review.


Electronic throttle, camshaft, knock and heater verification (0.7.0):

- ESM sheets 1 (B-C and D) and 12 (K24Z3 PCM) read at native resolution and traced pin by pin against
  the 49P terminal tables and the P0135, P0141, P0325, P0340, P0365, P1658, P1659, P2101 and P2118
  troubleshooting pages.
- Release build with warnings as errors; all 15 CTest suites passed. The Honda electrical suite has
  111 checks, adding the ETCS terminal-table voltages, every ETCS supply and actuator fault with its
  default-position fast idle and next-cycle recovery, the stuck-on relay, both camshaft sensors (and
  that a stall sets neither code), one open fuse 7 with three symptoms, the knock sensor's rpm
  condition, every heater supply, driver and wiring fault, the Honda/generic code split and lesson 11.
- Python suite: 17 tests (5 platform/opt-in skips), with jsonschema available; 68 shared invalid-
  circuit cases, and the schema pass agrees with every `schemaRejects` mark. Node viewer suite: 18
  passed. No markers or viewer code changed, so the offline browser and native Qt checks were not
  repeated.
