# Vehicle add-ons

The public application includes the original sedan. Additional vehicle models, equipment
selections and lessons are distributed independently, using per-user installers. The application
never downloads models, needs a repository token or executes add-on code: its compiled
simulations implement automatic cars, manual cars and motorcycles, and an add-on selects and
configures one of them for each of its vehicles.

## Installing and removing

- Windows: run the add-on's `*-windows-Setup.exe`. Administrator access is not required.
- macOS: open its DMG and run the enclosed Installer application, then choose Install or Remove.
  The installer apps are not notarized by default: if macOS refuses to open one, use
  **System Settings → Privacy & Security → Open Anyway** (macOS 15+) or Control-click → Open.
- Linux: `chmod +x <package>.run`, then `./<package>.run`. `--uninstall` removes that package.
- In the main app, Settings lists installed packages with version, publisher, license and the
  reason a package is unavailable. **License** displays the verified license file as plain text
  (up to 1 MB). **Remove** uninstalls a package's data. Windows add-ons are
  managed there, not as separate entries under Installed apps.

The app may stay open during installation: installers publish a finished package by renaming it
into place, the app watches the add-on folder and checks it every two seconds, and new vehicles
appear without a restart. Updating the selected vehicle's package resets and pauses its
simulation; removing it returns to the original sedan. Other packages are unaffected.

An interrupted installation (power loss, a killed installer) is completed by the next run of any
installer for that package: a package moved aside for an update is restored or discarded, and
partial copies and stale locks are removed. An installer refuses to replace an installation or
backup folder whose manifest does not identify that add-on.

Data lives outside the application and survives application updates:

| Platform | Per-user add-on folder |
| --- | --- |
| Windows | `%LOCALAPPDATA%\EcuDiagSim-AddOns` |
| macOS | `~/Library/Application Support/EcuDiagSim-AddOns` |
| Linux | `${XDG_DATA_HOME:-~/.local/share}/EcuDiagSim-AddOns` |

The separate `EcuDiagSim-AddOns` folder also keeps add-on data out of the Windows application's
Velopack installation folder (`%LOCALAPPDATA%\EcuDiagSim`), which the main installer owns.
`ECUSIM_ADDONS_DIR` selects another absolute folder for development and testing; installers and
the app must use the same value.

## Package formats, schemas 1 and 2

One folder per package, named exactly as its ID, holds `addon.json` and data files. The manifest
is described by [addon.schema.json](addon.schema.json), which editors can use for completion.
Schema 1 keeps the original generic simulation behavior. Schema 2 additionally allows a vehicle
to reference a `profile` JSON file with physical parameters, evidence and marker locations:

```json
{
  "$schema": "https://raw.githubusercontent.com/Alexxfromgit/EcuDiagSim/main/docs/addon.schema.json",
  "schemaVersion": 1,
  "id": "example-motorcycles",
  "name": "Example motorcycles",
  "version": "1.0.0",
  "publisher": "Example publisher",
  "description": "Modern motorcycle training",
  "license": "The model's actual license",
  "licenseFile": "licenses/model.txt",
  "vehicles": [{
    "id": "example-road-bike",
    "name": "Example road bike",
    "description": "Six-speed sequential gearbox, two-wheel ABS",
    "simulation": "motorcycle",
    "model": "models/bike.glb",
    "equipmentOptions": ["engine_obd"],
    "defaultEquipment": ["engine_obd"],
    "lessons": ["lessons/chain-drive.json"]
  }]
}
```

- **IDs** are lowercase ASCII letters, digits and hyphens, at most 64 characters. Vehicle IDs are
  global across installed packages: conflicting packages are both disabled. `sedan` is reserved.
- **`simulation`** is `automatic-car`, `manual-car` or `motorcycle`. Equipment identifiers are
  `engine_obd`, `tpms`, `srs` and `esc`; a motorcycle supports `engine_obd` only. New simulations
  or equipment need an application update; an older application rejects a package that uses
  them with a message saying so.
- **Compatibility** comes from `schemaVersion` and from that validation. Optional
  `minAppVersion` / `maxAppVersion` (inclusive) restrict a package further, for example to the
  release whose behaviour its lessons were written against.
- **Model:** every vehicle needs a self-contained binary glTF 2.0 file (`.glb`, textures embedded).
  The viewer normalises its size, ground position and heading; diagnostic markers use the
  simulation's illustrative layout.
- **Lessons:** each vehicle gets the application's built-in lessons for its simulation (see
  [manual cars and motorcycles](lessons/manual-and-motorcycle.md)). Those lessons are written for
  the generic vehicles: when a [vehicle profile](#vehicle-profiles-schema-2) changes the physics, the
  application first runs each of them on the profile in the background and offers only those that
  pass with the selected equipment. Packaged lessons use the
  [scenario format](scenarios.md), must list the vehicle's simulation in `"simulations"`, need a
  name and steps, and may require only equipment the vehicle offers.
- **Files:** only `.glb`, `.json`, `.txt` and `.md`, with portable names. The packaging tool adds
  `files`, an inventory of every file with its size and SHA-256.

The application rejects packages with an unknown schema, unsafe or undeclared files, links,
executable payloads, a corrupt file, an incomplete GLB or invalid references. Limits: 32
vehicles, 256 files and 512 MB per package, 150 MB per file, 128 lessons per vehicle. SHA-256
detects corruption; it is not a publisher signature, so distribute installers through a trusted
channel. Verification runs in the background and remembers digests by file size and modification
time, so only new or changed files are hashed again. There is no online store, dependency
resolution, executable extension or automatic update; installing a newer package with the same ID
replaces the old one.

## Building packages

Keep licensed assets in a separate (private, if their license requires it) repository. Each
package folder holds its source `addon.json` (without `files`), models, license/attribution
files and lessons. The generic builder contains no models:

```sh
python3 scripts/package-addon.py --source path/to/packages/example-motorcycles --output dist --format check
python3 scripts/package-addon.py --source path/to/packages/example-motorcycles --output dist --format linux
```

The builder needs Python 3.11+. Formats: `check` (validate only), `stage` (validated, hashed
payload folder), `linux` (self-extracting `.run`), `macos` (DMG with a native installer app; build
on macOS) and `windows` (Inno Setup 6 executable; build on Windows). Payloads are data only, so
one Mac package serves Intel and Apple silicon and no installer contains CPU-specific add-on code.

To test a release as users get it on Windows, `scripts/build-installers.ps1 -Version X.Y.Z` builds
and tests the app, packs its Velopack installer, and builds a `windows` installer for every package
in `addons/` and in a sibling `EcuDiagSim-AddOns/packages` checkout, into `dist/`. Models kept
outside a package folder are passed with `-Models @{ '<package id>' = '<path to .glb>' }`; see the
script's help (`Get-Help ./scripts/build-installers.ps1 -Full`) for the other options.

The builder and the application implement the same rules; `tests/addon-conformance.json` holds
the cases both test suites run, and a test checks that their size limits are equal.

Installer apps for macOS are signed ad hoc unless `ECUSIM_CODESIGN_IDENTITY` names a Developer ID
identity (notarize the DMG afterwards for frictionless distribution). Windows publisher signing
is likewise a separate release step. No signing credential is part of this repository.

Asset licenses continue to apply to every copy of a package, including copies shared with
collaborators through a private repository: repository access does not grant any rights the
asset license does not.


## Vehicle profiles (schema 2)

A schema-2 manifest can add `"profile": "profile.json"` to a vehicle. The profile must be a declared,
hashed JSON file. Older schema-1-only applications reject the package. Existing schema-1 packages
remain supported; using a profile with schema 1 is an error. The profile's `simulation` must match
its vehicle. See [vehicle-profile.schema.json](vehicle-profile.schema.json) for editor validation;
the test suite's synthetic [profile fixture](../tests/fixtures/profile-car/profile.json) is a complete example.

Profiles have `profileVersion: 1` or `2`, `simulation`, a user-facing `summary`, `sources`, `parameters`
and `markers`. Each parameter or marker has a `value`, `status` (`documented`, `derived`,
`estimated`), `source` referencing a source ID, `locator` and `note`. Every source has a `title`
and `reference`. These are text references; loading a profile never fetches a URL or local file.

The numeric bounds in `resources/vehicle-profiles/parameter-rules.json` are shared by the C++
loader and Python builder. `ratios` is an array of 1-6 strictly decreasing positive forward
ratios; it determines the gear count, with no zero placeholder. Unspecified parameters retain
training defaults. The bounds keep every value within what the simulation can report: the
redline plus the 200 rpm limiter overshoot fits CAN `EngineRPM` and OBD PID 0C, peak torque fits
CAN `EngineTorque`, and the wheel radius gives a rolling circumference within the ABS coding range
(1600-2400 mm), which becomes the ABS factory coding. Cross-field checks reject invalid fuel
capacities and engine speed limits: the crank sensor range must cover the limiter overshoot, idle
must stay below the inherited idle-hold speed (and so below the overrun fuel cut-off), and
displacement and redline may demand at most 500 g/s of air, for which the MAF range is fitted with
25 % headroom. The tallest gear at the rev limiter, the top forward gear or a taller reverse
gear, may reach at most 380 km/h (the wheel speed sensors measure up to 400 km/h), and full load at any engine speed may burn at most 640 l/h (CAN `FuelRate`
carries 655.35 l/h). A `reverseRatio` of zero removes reverse. On a sequential gearbox with
reverse fitted, it is selected from neutral at a standstill with the clutch disengaged.
Text limits count Unicode characters, and IDs must match the whole pattern.
The current plant still uses a torque parabola and generic control logic; numeric overrides do
not establish OEM calibration or diagnostic compatibility.

`markers` maps simulation target IDs to evidence records whose values are `[x, y, z]` in metres:
+Y up, front at -Z, vehicle left at -X, body centred horizontally and tyres on the ground. The
GLB is scaled to `lengthM`. An optional `modelRotationDeg` evidence record supplies Euler XYZ
rotation in degrees before scaling, for assets whose authored up axis or heading needs correction. Profile vehicles have no invented marker fallback: unmapped targets
stay available in the component list. The inspector shows mapped location notes and evidence.
The existing harness remains schematic. Do not label estimated coordinates as measured mounting
positions merely because a manual identifies the assembly location.

The generic packager validates schema-2 packages, profiles included, and builds them into the same
platform installers as schema-1 packages.


Profile version 2 optionally adds `electrical` for automatic cars: 2–160 named nodes including
`battery` and `ground`, 1–256 branches (`wire`, `switch`, `fuse`, `relay`, `load`, `source`), consumer
bindings and pump `primeMs`. Optional `shortReturn` names the node used for shorts to ground and
defaults to `ground`. Use the chassis side of the battery return cable when the profile models it.
Branches require source evidence and bounded resistance. Relay coils refer
to load branches. A `source` is a controlled EMF (`volts`) behind its `ohms`, positive at `from`; it
needs a `control` and may be gated by a load `coil`/`pullInA` pair, and it is open while inactive.
A source with `rectifier: true` conducts only forward (an alternator output); any source may cap its
delivered current with `maxA`.
A source may switch to `lowVolts` while a sensed `lowSense` voltage is below `belowV` (a regulator
control input) or `track` another branch's current linearly (a sensor output). A relay coil may also
be a source, following its active state; `normallyClosed` inverts a relay contact. Switch controls are
`always`, `ignition`, `start`, `park_neutral`, `pump`, `alternator`, `parking`, `low_beam` and
`high_beam` and `oil_pressure_low`, plus the engine controller's outputs `etcs_relay` (its ETCS control relay driver, released
during a key-on check and after an ETCS shutdown), `throttle_drive` (the throttle actuator driver) and
`af_heater` / `ho2s_heater` (exhaust sensor heater drivers, briefly released for diagnostics while
the engine runs) and `ignition_coils` (the coil trigger outputs, active while the controller sees the
engine turn). A source whose control is `throttle_drive` scales its final EMF by the controller's
drive level (0–1, an averaged PWM duty). Optional `powerSupply` on a source names the positive
and negative input nodes. The source draws the equivalent of its delivered power across those
nodes on the next solve. An optional `battery` section (`ohms`, `capacityAh`, `initialSoc`) replaces the ideal
battery with an EMF behind its internal resistance whose state of charge and polarization evolve
with the circuit current. A depleted battery stops supplying current and can still accept charge.
The circuit determines the vehicle's battery voltage. Optional `signals`
(`eld`, `alt_l`, `alt_f`, `alt_c`) name node pairs the engine controller reads as charging-system
inputs, which enables its charge-lamp request and the electrical load detector (ELD) monitors.
`etcs_power` (the electronic throttle power input) enables the electronic-throttle monitors in
place of P0121: the throttle control relay checks and P2101/P2118. It requires the
`throttle_drive` and `throttle_actuator` consumers and is required by the `etcs_relay` and
`throttle_drive` controls. `af_heater` / `ho2s_heater` (the heater driver terminals) enable
P0135/P0141 and each requires its matching consumer.
Monitors like the ELD and throttle control relay checks, whose trouble codes are
manufacturer-specific, have no built-in code: the profile assigns them in `dtcs`, keyed by monitor
(`eld_low`, `eld_high`, `etcs_relay_on`, `etcs_relay_off`), each with a `code`, a scan-tool
`title` and `evidence`. A wired signal needs the codes of the monitors that read it. Codes are
manufacturer-controlled powertrain codes (P1xxx, P30xx-P33xx) that the application does not use
itself ([dtc-rules.json](../resources/vehicle-profiles/dtc-rules.json)), each at most once. The
scan tool shows the profile's title for them.
Optional `sensors` (`ect`, `ect2`, `iat`, `map`, `maf`, `tps`, `tps_b`, `app_a`, `app_b`, `ckp`, `cmp_a`, `cmp_b`,
`ks`) name the node pair
each sensor is read at, with evidence and an optional monotonic `curve` of 2–16 `[physical, volts]`
points that replaces the generic characteristic. An input at or below `lowV` or at or above `highV`
counts as a circuit fault. The limits default independently to 0.08 V and 4.92 V, and the effective
low limit must be less than the high limit. A branch `sensor` (`id`, `role`) makes it follow the
plant value: `thermistor` (a load sized against its `pullup` load), `upper` / `lower` (the two
halves of a potentiometer track, joined at the wiper and using the same whole-track `ohms`) or
`output` (a source whose EMF is the nominal voltage). A sensor element cannot also use branch
current tracking or a regulator sense input. Every listed sensor needs a complete element. The
engine controller then reads the solved pin voltage, so open supplies, returns and signals, shorts
and shared references act through the wiring. It defines the matching circuit codes only for wired sensors. Wired sensors offer
element faults (stuck, offset, gain, noise, erratic). Their wiring faults are branch faults.
A digital sensor (`ckp`, `cmp_a`, `cmp_b`, or `ks`) is wired as an `output` whose EMF is its pulse train's average (2.5 V
while turning). The ECU sees pulses only while the input lies between `lowV` and `highV`.
The `oil_pressure` signal reads an oil pressure switch (closed by the `oil_pressure_low` control).
The switch replaces the generic oil pressure sensor and its codes. If the circuit's switching
state repeats during a solve, the solver holds a chattering relay open or disables a source
whose pickup cycles.
Consumers bind both terminals, a matching branch and minimum voltage/current. `ECM`, `TCM`,
`starter` and `fuel_pump` bind to loads, while `alternator` binds to a source. Optional lighting
consumers bind the low and high beams on either side and the position lamps. Profiles can bind
`parking_right` and `parking_rear` to separate loads. `parking` reports the left position lamp
and supplies the fallback state for either group without its own binding. The BCM drives the
lighting controls and the circuit determines which lamps light and whether a commanded left
low beam draws current. The `throttle_actuator` load determines whether the plate is driven or rests at its
estimated 6 % default opening. The `throttle_drive` source exposes driver current. An optional
`throttle_return` load enables a drive/return current comparison to detect a grounded lead.
The `af_heater` and `ho2s_heater` loads expose heater current. The `ignition_coil_1` to
`ignition_coil_4` loads are the coil primaries, carrying their average current. A cylinder fires only
while its coil draws current: each dead one costs a quarter of the torque and counts as misfires, and
the engine needs at least two firing cylinders to start and run. They enable P0351–P0354 and come as
a set, together with a branch on the `ignition_coils` control. These bindings accept
minimum voltages of 0.1–16 V. See the published schema and the
profile fixture for the contract. Application/package validation additionally checks node references,
unique branch IDs, relay/load references and consumer terminal consistency. These are local DC
training circuits; profiles contain no executable control code or original ECU calibration.
