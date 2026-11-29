# Vehicle add-ons

The public application includes the original sedan. Additional vehicle models, equipment
selections and lessons are distributed independently, using per-user installers. The application
never downloads private models, requires a private repository token, or executes add-on code.
Its compiled simulation systems implement automatic cars, manual cars and modern motorcycles;
an installed add-on selects/configures those systems rather than providing native plug-ins.

## Installing and removing

- Windows: run the add-on's `*-windows-Setup.exe`. Administrator access is not required.
- macOS: open its DMG and run the enclosed Installer application. Choose Install or Remove.
- Linux: run `chmod +x <package>.run`, then `./<package>.run`. `--uninstall` removes that package.
- In the main app, Settings lists installed packages, versions, publisher/license information,
  compatibility/integrity errors and their vehicle counts. Remove uninstalls a package's data.
  Windows add-ons are managed in these Settings, not as separate Windows Installed Apps entries.

The app may remain open during installation. Finished payloads are published by directory rename;
partial downloads/copies and hidden staging directories are not vehicle catalogs. Native file
watching plus a two-second metadata fallback discovers changes without restarting the app.
Removing/updating the selected package resets and pauses its simulation. Removal returns to the
original sedan; the base application and other installed packages remain available.

Data lives outside the application bundle and survives normal application updates:

| Platform | Per-user add-on directory |
| --- | --- |
| Windows | `%LOCALAPPDATA%\EcuDiagSim-AddOns` |
| macOS | `~/Library/Application Support/EcuDiagSim-AddOns` |
| Linux | `${XDG_DATA_HOME:-~/.local/share}/EcuDiagSim-AddOns` |

The separate `EcuDiagSim-AddOns` namespace also avoids the Windows main application's Velopack
installation directory (`%LOCALAPPDATA%\EcuDiagSim`), so the main installer does not own add-on data.

`ECUSIM_ADDONS_DIR` selects an absolute alternate directory for development/testing. An installer
and the app must use the same override. This is not a GLB download or authentication setting.

## Package contract, schema 1

One directory per package, named exactly as its ID, contains `addon.json` and data files:

```json
{
  "schemaVersion": 1,
  "id": "example-motorcycles",
  "name": "Example motorcycles",
  "version": "1.0.0",
  "minAppVersion": "0.4.0",
  "publisher": "Example publisher",
  "description": "Modern motorcycle training",
  "license": "The model's actual license",
  "licenseFile": "licenses/model.txt",
  "vehicles": [{
    "id": "example-road-bike",
    "name": "Example road bike",
    "description": "Six-speed manual, two-wheel ABS",
    "simulation": "motorcycle",
    "model": "models/bike.glb",
    "equipmentOptions": ["engine_obd"],
    "defaultEquipment": ["engine_obd"],
    "lessons": ["lessons/stand-cutout.json"]
  }]
}
```

The packaging tool adds `files`, an inventory of relative paths, byte sizes and SHA-256 digests.
An optional inclusive `maxAppVersion` bounds compatibility. IDs are lowercase ASCII letters,
numbers and hyphens, at most 64 characters. Vehicle IDs are global across installed packages;
conflicting packages are both disabled. `sedan` is reserved for the built-in vehicle.

`simulation` is `automatic-car`, `manual-car` or `motorcycle`. Equipment identifiers are built-in
`engine_obd`, `tpms`, `srs`, `esc`; motorcycles support `engine_obd` only. New ECU algorithms or
equipment types need a main-application update. Lessons use the existing scenario JSON format
and can require only equipment offered by their vehicle. Every additional vehicle must include
a self-contained binary glTF model. Runtime GLB normalization/diagnostic annotations follow the
same illustrative training conventions as the original local-model implementation.

The registry rejects incompatible schemas/versions, corrupt or undeclared files, path traversal,
links, executable payload types and invalid model/equipment references. Limits are 32 vehicles,
256 data files and 512 MB per package, with GLBs at most 150 MB. SHA-256 detects corruption; it is
not a publisher signature. Distribute installers through a trusted channel. This version does
not implement an online store, dependency resolver, executable extensions or automatic add-on
updates. New installers update an existing package with the same ID.

## Building private packages

Keep licensed assets in a separate private repository. Each package folder holds its source
`addon.json`, models, license/attribution files and lessons. Do not put those payloads in this
public repository or the main app's resources. The generic builder contains no licensed models:

```sh
python3 scripts/package-addon.py --source /private/repo/packages/example-motorcycles \
  --output /private/releases --format linux
```

The builder requires Python 3.11+. Formats are `linux` (self-extracting `.run`), `macos` (DMG with a native Cocoa installer
application), `windows` (Inno Setup 6 executable) and `stage` (validated, hashed payload directory).
Build macOS packages on macOS and Windows packages on Windows with Inno Setup 6. Data is architecture
independent: the same Mac package supports Intel/Apple Silicon; Windows/Linux payloads contain no
CPU-specific add-on binaries. The main application's platform requirements still apply.

Mac installer apps are signed ad hoc by default, like a local development build. For frictionless
external distribution, use a Developer ID signature and notarization; Windows publisher signing
is likewise a separate release configuration. No signing credential is embedded in this repo.

Private GitHub Releases keep installers accessible to repository readers; recipients can download
once and install offline. The private asset repository and its release workflow are independent
of the public app's release workflow. Source licensing continues to apply to the models and any
copies distributed to collaborators; repository visibility does not grant new asset permissions.
