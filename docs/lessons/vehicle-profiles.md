# Manual vehicles and motorcycle diagnostics

Install the corresponding vehicle add-ons, then choose a manual car or motorcycle in the top bar.
The public app includes only the original sedan; see [add-ons](../addons.md). Switching vehicles starts a
fresh, paused simulation. Equipment choices are saved separately for each vehicle. The original
sedan retains its automatic transmission and its existing lessons.

The new profiles are educational simulations using Honda exteriors, with illustrative parameters,
CAN layouts, DTC assignments and component positions. They do not reproduce Honda service software.

## Manual driving

1. Switch ignition on, leave neutral selected and start the engine.
2. On the motorcycle, raise the side stand and leave the engine stop switch in RUN.
3. Pull the clutch fully, select first gear and apply around 40% throttle.
4. Release the clutch to about 50%, let road speed build, then release gradually.
5. Pull the clutch before changing gear or stopping. Abrupt engagement at low speed can stall.

The Civic supports reverse, neutral and gears 1–6. Stop before selecting or leaving reverse.
The motorcycle supports neutral and gears 1–6. The clutch must be pulled to change gear.
The car brake acts on all wheels; the motorcycle front lever and rear pedal operate separately.

## Motorcycle lessons

- **Side stand cutout:** neutral permits idling with the stand down; selecting a gear inhibits the
  engine. Raise the stand and pull the clutch before restarting in gear.
- **Engine stop switch:** STOP stops the engine and inhibits starting. An intentional switch
  position is not a circuit fault.
- **Tip-over shutdown:** the tilt input stops the engine. This profile uses a non-latching interlock:
  return upright, then explicitly restart. Model-year-specific reset latching is not simulated.
- **Stand circuit diagnosis:** unplug the switch, inspect the measured signal, read DTC memory,
  repair the connection, and clear the stored DTC.
- **Two-wheel ABS:** disconnect the rear speed sensor, observe ABS degradation and the warning lamp,
  read its input, then repair and clear the memory.

Motorcycle circuit codes P1601–P1604 are defined by this simulator, respectively for side stand,
clutch lever, engine stop and tip-over inputs outside the accepted voltage range. These codes
are not Honda-specific assignments. Stuck/offset switch faults can produce plausible voltages;
compare the true and measured values instead of assuming every interlock has a DTC.

The existing four-slot teaching CAN frame keeps its format. On the motorcycle, **FL is front**,
**RL is rear**, and the unused FR/RR slots are zero and invalid. Only the two fitted sensors are
monitored. Training DTCs C0035 and C0045 correspond to the front and rear channels. Two-wheel
speed mismatch alone cannot identify which sensor is faulty, so electrical diagnostics remain
available without applying the four-wheel median plausibility algorithm.

The ECM publishes manual gear state in the existing gearbox-status message; no TCM is fitted.
UDS ECM DIDs 0x1020 (gear + 1), 0x1021 (clutch pulled %), and motorcycle DIDs 0x1022 (stand down),
0x1023 (STOP), 0x1024 (tip-over), 0x1025 (starter permission) expose these states. Existing engine,
charging, cooling, oil pressure, fuel, throttle, CAN and lighting faults remain available.

## Add-on 3D assets

Install the appropriate vehicle add-on using its platform installer. Its model, options,
license/attribution files and lessons are managed together. Only self-contained glTF 2.0 GLBs
with embedded textures are accepted by the viewer. Check the package status in Settings if a
model becomes unavailable; reinstall a damaged package to restore it.

The public application has no checkout-relative Honda asset dependency or automatic download.
See [add-on installation and publishing](../addons.md) for the package contract and platform paths.

The supplied Civic asset lists **geyges**, Sketchfab Standard, source:
https://sketchfab.com/3d-models/honda-civic-type-r-ca6eb4e2cf7b4da38eb80dbc06e15180.

This work is based on **Honda CBR650R**
(https://sketchfab.com/3d-models/honda-cbr650r-b9ec190f902d4180aa527659af3f5089) by **VTX**
(https://sketchfab.com/VTX_car), licensed under **CC BY-NC-SA 4.0**
(http://creativecommons.org/licenses/by-nc-sa/4.0/).
The source license files remain with the user's original downloads. Neither asset is included in
this public repository or the main app release packages; they are maintained in private add-on packages. These asset licenses are separate from the MIT application.

The new exteriors preserve authored meshes and materials and support orbiting, camera presets,
diagnostic transparency, live markers and fault inspection. Imported panel and wheel animations
are not authored yet; the original sedan retains its existing doors, wheels and lamp animations.
