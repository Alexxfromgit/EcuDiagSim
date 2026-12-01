# Manual cars and motorcycle diagnostics

The application has three built-in simulations: the **automatic car** (the original sedan), a
**manual car** and a **motorcycle**. The public app ships the sedan; vehicles that use the manual
car or motorcycle simulation come from separately installed [add-ons](../addons.md). Every such
vehicle gets the built-in lessons below, plus any lessons its add-on brings. Choose the vehicle
in the top bar or in Settings. Switching vehicles starts a fresh, paused simulation; equipment
choices are saved per vehicle.

All parameters, CAN layouts, DTC assignments and component positions are illustrative training
values for a generic vehicle of each class, not any manufacturer's data or service software.

| | Manual car | Motorcycle |
| --- | --- | --- |
| Gearbox | R, N, 1–6, clutch pedal | N, 1–6 sequential, clutch lever; no reverse |
| Engine | 2.0 l four-cylinder, red line 6200 rpm | 650 cc four-cylinder, idle 1300, red line 12 000 rpm |
| Brakes | one pedal, four wheels, hand brake | front lever and rear pedal, separately |
| ABS | four sensors | two sensors (front, rear) |
| Optional equipment | engine OBD pack, TPMS, airbags, ESC | engine OBD pack |
| Tank, low fuel | 55 l, below 7 l | 15 l, below 3 l |

## Manual driving

1. Switch ignition on, leave neutral selected and start the engine.
2. On the motorcycle, raise the side stand and leave the engine stop switch in RUN.
3. Pull the clutch fully, select first gear and apply around 40 % throttle.
4. Release the clutch to about 50 %, let road speed build, then release it fully.
5. Pull the clutch before changing gear or stopping. Engaging it abruptly at low speed stalls.

Gears change only with the clutch pulled beyond 80 %. Reverse (manual car) is selected and left
only at a standstill. The motorcycle's sequential gearbox moves one position per lever stroke in
the order 1-N-2-3-4-5-6 (neutral between first and second): from neutral to sixth takes five
up-shifts. With the clutch engaged the engine turns with the wheels: closing the
throttle brakes the vehicle; pulling the clutch lets it coast.

## Motorcycle interlocks

The ECM reads four rider switches through a 0.5 / 4.5 V window. A voltage outside 0.2–4.8 V is a
circuit fault: it stores a code and the input counts as unsafe, so a broken wire never lets the
engine run in gear.

| Switch | Effect | Circuit code |
| --- | --- | --- |
| Side stand | with the stand down the engine runs only in neutral | P1601 |
| Clutch lever | in gear the starter needs the stand up and the lever pulled | P1602 |
| Engine stop | STOP stops the engine and inhibits starting | P1603 |
| Tip-over sensor | lying on its side stops the engine (non-latching here) | P1604 |

Neutral always permits starting. P1601–P1604 are this simulator's own codes in the
manufacturer-controlled P16xx range, not any manufacturer's assignments. Stuck or offset faults
can still give plausible voltages: compare the true and measured values instead of assuming every
interlock fault sets a code. ECM DIDs: 0x1020 measured gear + 1 (0xFF unknown), 0x1021 clutch
pulled %, 0x1022 stand down, 0x1023 STOP, 0x1024 tip-over, 0x1025 start permitted (start and run
interlocks both satisfied).

The ECM knows the gear only from the **gear position sensor** (manual car and motorcycle): a
resistor ladder from 0.5 V (reverse) to 4.5 V (sixth). Outside 0.2–4.8 V it stores P0914, reports
the gear as invalid and never treats it as neutral, so a broken wire does not permit starting or
running with the stand down.

## Motorcycle lessons

- **Side stand cutout:** neutral permits idling with the stand down; selecting a gear stops the
  engine. Raise the stand and pull the clutch before restarting in gear.
- **Engine stop switch:** STOP stops the engine and inhibits starting. An intentional switch
  position is not a circuit fault.
- **Tip-over shutdown:** the tilt input stops the engine; return upright, then restart.
- **Stand circuit diagnosis:** unplug the switch, inspect the measured signal, read the DTC
  memory, repair the connection and clear the stored code.
- **Two-wheel ABS:** disconnect the rear speed sensor, observe ABS degradation and the warning
  lamp, read its input, then repair and clear the memory.

## Two-wheel ABS

The four-slot wheel speed frame keeps its format. On the motorcycle **FL is the front wheel**,
**RL the rear**; the unused FR/RR slots are zero and flagged invalid, and the scan tool names the
channels front and rear (C0035, C0045). The front lever and the rear pedal are controlled
independently. A two-wheel speed mismatch cannot tell which sensor is wrong, so only the
electrical checks run; one working sensor still provides the vehicle speed, with ABS switched off
and its lamp lit.

## Manual cars

The ECM publishes the measured gear in the existing gearbox status message (reverse as gear 7, like
the automatic; 15 while the gear position circuit is faulty); no transmission control unit is
fitted, so no TCM codes, U0101 or TRANS lamp, and `TransTemp` is sent as not available (raw 0xFF).
Engine, charging, cooling, oil pressure, fuel, throttle, CAN and lighting faults and the optional
equipment behave as on the sedan.

## Lessons for a simulation

A lesson lists the simulations it runs on in `"simulations"`, for example
`["manual-car", "motorcycle"]`; lessons without the field are for the automatic car. The lesson
list shows only lessons for the selected vehicle's simulation, and opening a lesson file for another
simulation is refused. `tst_scenarios` runs every built-in lesson on every simulation it lists.
