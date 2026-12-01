# Review guidance for EcuDiagSim

EcuDiagSim is a teaching tool: a Qt 6 / C++20 desktop app that simulates a car's ECUs, CAN bus
and a diagnostic scan tool. Students learn from what it shows, so a wrong value or a wrong
protocol response is a real bug, not a cosmetic one. Prioritise correctness, determinism and
safety of installed content over style.

## Layout

- `src/core` (`ecusim_core`): the whole vehicle, no UI. Links only QtCore, QtSerialBus and
  QtConcurrent (add-on scanning).
- `src/app`: Qt Quick front end (view models + QML).
- `tests/`: Qt Test suites, plus Python and Node tests for scripts and the 3D viewer.
- `resources/scenarios/`: lessons (JSON); `docs/lessons/`: one guide per lesson.
- `scripts/`: build, packaging and add-on installer tooling.

## What to check first

1. **Determinism.** Code in `src/core` must never read the wall clock, use unseeded randomness or
   depend on hash/iteration order of unordered containers. `Simulation::step()` advances exactly
   1 ms. Flag anything that could make two runs differ.
2. **Layering.** `src/core` must not include QtGui, QtQuick or anything from `src/app`. ECUs read
   the plant only through sensors and act only through actuator values; flag a controller that
   reads `VehicleModel` state directly.
3. **Standards.** UDS (ISO 14229-1), ISO-TP (ISO 15765-2), OBD-II (SAE J1979) and DTC format
   (SAE J2012) should follow the standard: negative response codes, timing (P2/P2*), frame
   layout, session/security rules. Intentional simplifications must be documented in `docs/`.
4. **Single source of truth.** CAN signals live only in `resources/dbc/vehicle.dbc`; DTC texts only
   in `src/core/diag/DtcCatalog.cpp`. Vehicle physics values come from `VehicleParameters`. Flag
   duplicated constants and changes that are not reflected in `docs/`.
5. **Tests.** New behaviour needs a Qt Test in `tests/`. A new lesson must run in `tst_scenarios`
   and have a guide in `docs/lessons/`. The base sedan's behaviour must not change unless the PR
   says so.

## Add-on packages and installers

Add-ons are third-party, data-only packages (`docs/addons.md`, `docs/addon.schema.json`). Treat
everything in a package as untrusted input:

- Path traversal, absolute paths, symlinks/junctions/hard links, undeclared files and executables
  must be rejected; SHA-256 digests and GLB structure must be verified before use.
- The `ecusim-model:` URL handler must only serve the selected vehicle's model, never arbitrary
  files.
- Install, update and removal must be safe if interrupted (publish by rename, lock handling,
  recovery of partial copies) and must not touch files outside the add-on folder.
- The packager (`scripts/package-addon.py`) and `AddonRegistry` must agree: limits and rules are
  shared through `tests/addon-conformance.json`. Flag a rule added to one side only.
- No add-on code is ever executed by the app.

## C++ and Qt

- Builds are warning-free on MSVC, Clang and GCC (the `ci` preset uses warnings as errors); Linux CI
  runs ASan and UBSan. Look for UB, lifetime bugs, signed/unsigned mixups and integer overflow in
  byte/bit packing.
- Prefer value types and RAII; watch QObject parent/ownership and cross-thread signal use
  (background scanning runs off the GUI thread).
- Formatting is handled by `.clang-format` / `.editorconfig`; do not comment on formatting.

## Pull requests

PR titles are Conventional Commits and become changelog entries, so the subject should describe
the change for users. Don't nitpick wording in docs or comments unless it is wrong or misleading.
