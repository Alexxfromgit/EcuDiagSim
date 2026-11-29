#!/usr/bin/env python3
"""Build data-only vehicle add-ons and their separate, per-user platform installers.

The input is a private source folder containing addon.json, GLBs, JSON lessons and licenses.
No model is fetched, bundled with the public application, or uploaded by this tool.
"""
import argparse
import hashlib
import io
import json
import os
import plistlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile


ID = re.compile(r"[a-z0-9][a-z0-9-]{0,63}\Z")
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+\Z")
EXTENSIONS = {".glb", ".json", ".txt", ".md"}


def valid_id(value):
    return isinstance(value, str) and ID.fullmatch(value) and not re.fullmatch(r'con|prn|aux|nul|com[0-9]|lpt[0-9]', value)


def stage(source, output):
    source = Path(source).resolve()
    manifest = json.loads((source / "addon.json").read_text(encoding="utf-8"))
    if manifest.get("schemaVersion") != 1 or not valid_id(manifest.get("id", "")):
        raise ValueError("Expected schemaVersion 1 and a safe add-on ID")
    if not VERSION.fullmatch(manifest.get("version", "")) or not VERSION.fullmatch(manifest.get("minAppVersion", "")):
        raise ValueError("Versions must be three numbers, such as 1.0.0")
    for key in ("name", "publisher", "license"):
        value = manifest.get(key, "")
        if not isinstance(value, str) or not value or len(value) > 200 or any(ord(c) < 32 or c in '{}"' for c in value):
            raise ValueError(f"Invalid {key}")
    destination = Path(output).resolve() / manifest["id"]
    if destination.exists():
        raise ValueError(f"Output already exists: {destination}")
    files = []
    folded = set()
    total = 0
    for path in sorted(source.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Linked source content is not permitted: {path}")
        if path.is_dir() or path.name == ".DS_Store" or path == source / "addon.json":
            continue
        relative = path.relative_to(source).as_posix()
        if len(relative) > 200 or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*", relative):
            raise ValueError(f"Unsafe file path: {relative}")
        for part in Path(relative).parts:
            if part.endswith('.') or re.fullmatch(r"CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9]", part.split('.')[0], re.I):
                raise ValueError(f"Non-portable file name: {relative}")
        if path.suffix.lower() not in EXTENSIONS or relative.lower() in folded:
            raise ValueError(f"Unsupported or conflicting file: {relative}")
        size = path.stat().st_size
        if not 0 < size <= 150 * 1024 * 1024:
            raise ValueError(f"File must contain 1 byte through 150 MB: {relative}")
        total += size
        if total > 512 * 1024 * 1024 or len(files) >= 256:
            raise ValueError("Package exceeds its size/file limit")
        with path.open('rb') as stream:
            checksum = hashlib.file_digest(stream, 'sha256').hexdigest()
        files.append({"path": relative, "size": size, "sha256": checksum})
        folded.add(relative.lower())
    paths = {entry['path'] for entry in files}
    if manifest.get('licenseFile') not in paths:
        raise ValueError("A packaged licenseFile is required")
    vehicles = manifest.get('vehicles', [])
    if not 1 <= len(vehicles) <= 32:
        raise ValueError("Expected 1–32 vehicles")
    vehicle_ids = set()
    for vehicle in vehicles:
        vehicle_id = vehicle.get('id', '')
        if not valid_id(vehicle_id) or vehicle_id == 'sedan' or vehicle_id in vehicle_ids:
            raise ValueError("Invalid or repeated vehicle ID")
        vehicle_ids.add(vehicle_id)
        if not isinstance(vehicle.get('name'), str) or not vehicle['name']:
            raise ValueError('Every vehicle needs a display name')
        if vehicle.get('simulation') not in {'automatic-car', 'manual-car', 'motorcycle'}:
            raise ValueError("Unknown built-in simulation")
        if vehicle.get('model') not in paths or not vehicle['model'].endswith('.glb'):
            raise ValueError("A packaged GLB is required")
        for field in ('equipmentOptions', 'defaultEquipment', 'lessons'):
            values = vehicle.setdefault(field, [])
            if not isinstance(values, list) or not all(isinstance(v, str) for v in values) or len(set(values)) != len(values):
                raise ValueError(f'{field} must be an array of unique strings')
        options = vehicle['equipmentOptions']
        allowed = {'engine_obd'} if vehicle['simulation'] == 'motorcycle' else {'engine_obd', 'tpms', 'srs', 'esc'}
        if len(set(options)) != len(options) or not set(options) <= allowed or not set(vehicle.get('defaultEquipment', [])) <= set(options):
            raise ValueError("Invalid equipment options")
        if len(vehicle['lessons']) > 128:
            raise ValueError('A vehicle may declare at most 128 lessons')
        for lesson in vehicle['lessons']:
            if lesson not in paths or not lesson.endswith('.json'):
                raise ValueError("Undeclared lesson")
            data = json.loads((source / lesson).read_text(encoding='utf-8'))
            if not set(data.get('equipment', [])) <= set(options):
                raise ValueError("A lesson requires unavailable equipment")
    destination.mkdir(parents=True)
    for entry in files:
        target = destination / entry['path']
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / entry['path'], target)
    manifest['files'] = files
    (destination / 'addon.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    return destination, manifest


def portable_installer(payload, manifest, destination):
    """Native /bin/sh installer shared by Linux and the macOS graphical installer app."""
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode='w:gz', format=tarfile.USTAR_FORMAT) as archive:
        for path in sorted(payload.rglob('*')):
            if path.is_file():
                info = archive.gettarinfo(str(path), arcname=path.relative_to(payload).as_posix())
                info.uid = info.gid = 0; info.uname = info.gname = ''; info.mode = 0o644; info.mtime = 0
                with path.open('rb') as stream:
                    archive.addfile(info, stream)
    data = buffer.getvalue()
    script = r'''#!/bin/sh
set -eu
addon_id='@ID@'
if [ -n "${ECUSIM_ADDONS_DIR:-}" ]; then
    root=$ECUSIM_ADDONS_DIR
elif [ "$(uname -s)" = Darwin ]; then
    root="$HOME/Library/Application Support/EcuDiagSim-AddOns"
else
    case "${XDG_DATA_HOME:-}" in /*) base=$XDG_DATA_HOME ;; *) base="$HOME/.local/share" ;; esac
    root="$base/EcuDiagSim-AddOns"
fi
case "$root" in /*) ;; *) echo 'The add-on folder must be absolute.' >&2; exit 1 ;; esac
target="$root/$addon_id"
mkdir -p "$root"
lock="$root/.lock-$addon_id"
if ! mkdir "$lock" 2>/dev/null; then echo 'An installer is already running for this add-on.' >&2; exit 1; fi
staging=''
cleanup() { if [ -n "$staging" ]; then rm -rf -- "$staging"; fi; rmdir "$lock" 2>/dev/null || :; }
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
if [ -L "$target" ]; then echo 'Refusing a linked installation folder.' >&2; exit 1; fi
case "${1:---install}" in
    --uninstall)
        rm -rf -- "$target"
        echo "Removed $addon_id. The main application is unchanged."
        exit 0 ;;
    --install) ;;
    *) echo "Usage: $0 [--install|--uninstall]" >&2; exit 2 ;;
esac
staging=$(mktemp -d "$root/.install-$addon_id.XXXXXX")
line=$(awk '/^__ECUSIM_PAYLOAD__$/ {print NR+1; exit}' "$0")
tail -n +"$line" "$0" > "$staging/payload.tar.gz"
if command -v sha256sum >/dev/null 2>&1; then
    checksum=$(sha256sum "$staging/payload.tar.gz" | cut -d ' ' -f 1)
else
    checksum=$(shasum -a 256 "$staging/payload.tar.gz" | cut -d ' ' -f 1)
fi
if [ "$checksum" != '@SHA@' ]; then echo 'Installer integrity check failed.' >&2; exit 1; fi
mkdir "$staging/content"
tar -xzf "$staging/payload.tar.gz" -C "$staging/content"
backup="$root/.backup-$addon_id"
if [ -e "$backup" ] || [ -L "$backup" ]; then echo 'A previous installation needs recovery; its backup was preserved.' >&2; exit 1; fi
if [ -d "$target" ]; then mv -- "$target" "$backup"; fi
if ! mv -- "$staging/content" "$target"; then
    if [ -d "$backup" ]; then mv -- "$backup" "$target"; fi
    echo 'Installation failed; the previous add-on was preserved.' >&2; exit 1
fi
if [ -d "$backup" ]; then rm -rf -- "$backup"; fi
echo "Installed $addon_id @VERSION@. Open Settings in EcuDiagSim to select its vehicles."
exit 0
__ECUSIM_PAYLOAD__
'''.replace('@ID@', manifest['id']).replace('@VERSION@', manifest['version']).replace('@SHA@', hashlib.sha256(data).hexdigest())
    destination.write_bytes(script.encode() + data)
    destination.chmod(0o755)
    return destination


def macos_installer(payload, manifest, output):
    if sys.platform != 'darwin':
        raise RuntimeError('Build the macOS installer on macOS')
    with tempfile.TemporaryDirectory(prefix='ecusim-addon-mac-') as temp:
        temp = Path(temp)
        volume = temp / 'volume'; volume.mkdir()
        app = volume / (manifest['id'] + '-Installer.app')
        resources = app / 'Contents/Resources'; resources.mkdir(parents=True)
        executable = app / 'Contents/MacOS/EcuDiagSimAddonInstaller'; executable.parent.mkdir()
        source = Path(__file__).resolve().parent / 'addon-installers/macos.m'
        subprocess.run(['xcrun', 'clang', '-fobjc-arc', '-O2', '-arch', 'arm64', '-arch', 'x86_64',
                        '-mmacosx-version-min=12.0', str(source), '-framework', 'Cocoa', '-o', str(executable)], check=True)
        metadata = {'CFBundleIdentifier': 'io.github.alexxfromgit.ecudiagsim.addoninstaller.' + manifest['id'],
                    'CFBundleExecutable': executable.name, 'CFBundleName': 'EcuDiagSim Add-on Installer',
                    'CFBundleDisplayName': manifest['name'], 'CFBundlePackageType': 'APPL',
                    'CFBundleShortVersionString': manifest['version'], 'CFBundleVersion': manifest['version'],
                    'LSMinimumSystemVersion': '12.0', 'NSHighResolutionCapable': True,
                    'NSPrincipalClass': 'NSApplication'}
        icon = Path(__file__).resolve().parents[1] / 'resources/icons/ecudiagsim.icns'
        if icon.is_file():
            shutil.copyfile(icon, resources / 'AppIcon.icns'); metadata['CFBundleIconFile'] = 'AppIcon.icns'
        (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(metadata))
        portable_installer(payload, manifest, app / 'Contents/Resources/install.run')
        subprocess.run(['lipo', str(executable), '-verify_arch', 'arm64', 'x86_64'], check=True)
        subprocess.run(['codesign', '--force', '--deep', '--sign', '-', str(app)], check=True)
        result = output / f"{manifest['id']}-{manifest['version']}-macos.dmg"
        subprocess.run(['hdiutil', 'create', '-quiet', '-ov', '-format', 'UDZO', '-volname', manifest['name'], '-srcfolder', str(volume), str(result)], check=True)
        return result


def windows_installer(payload, manifest, output, compile_installer=True):
    """Inno Setup runs without elevation; Settings owns package removal (no orphan OS entry)."""
    def pascal(value): return value.replace("'", "''")
    addon_id = manifest['id']
    recipe = output / f"{addon_id}.iss"
    content = '''[Setup]
AppName=@NAME@
AppVersion=@VERSION@
AppPublisher=@PUBLISHER@
CreateAppDir=no
Uninstallable=no
PrivilegesRequired=lowest
DisableProgramGroupPage=yes
SetupMutex=EcuDiagSimAddon-@ID@
OutputDir=@OUTPUT@
OutputBaseFilename=@ID@-@VERSION@-windows-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
LicenseFile=@LICENSE@

[Files]
Source: "@PAYLOAD@\\*"; DestDir: "{code:GetStageDir}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Code]
var Stage, Root, Target, Backup: String;
function GetStageDir(Param: String): String;
begin
  Result := Stage;
end;
function InitializeSetup(): Boolean;
begin
  Root := GetEnv('ECUSIM_ADDONS_DIR');
  if Root = '' then Root := ExpandConstant('{localappdata}\\EcuDiagSim-AddOns');
  Target := Root + '\\@ID@';
  Backup := Root + '\\.backup-@ID@';
  Stage := Root + '\\.install-@ID@-' + GetDateTimeString('yyyymmddhhnnss', #0, #0);
  Result := not DirExists(Backup) and not DirExists(Stage);
  if not Result then MsgBox('A previous installation needs recovery. Its backup was preserved.', mbError, MB_OK);
end;
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    if DirExists(Target) and not RenameFile(Target, Backup) then
      RaiseException('Cannot update the add-on. Close applications using its files and retry.');
    if not RenameFile(Stage, Target) then begin
      if DirExists(Backup) then RenameFile(Backup, Target);
      RaiseException('Installation failed. The previous add-on was preserved.');
    end;
    if DirExists(Backup) then DelTree(Backup, True, True, True);
  end;
end;
'''
    replacements = {'ID': addon_id, 'NAME': manifest['name'], 'VERSION': manifest['version'],
                    'PUBLISHER': manifest['publisher'], 'OUTPUT': str(output.resolve()),
                    'PAYLOAD': str(payload.resolve()), 'LICENSE': str((payload / manifest['licenseFile']).resolve())}
    for key, value in replacements.items(): content = content.replace('@' + key + '@', pascal(value) if key == 'ID' else value)
    recipe.write_text(content, encoding='utf-8-sig')
    if not compile_installer: return recipe
    compiler = shutil.which('ISCC') or shutil.which('iscc')
    if not compiler:
        candidate = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Inno Setup 6/ISCC.exe'
        if candidate.is_file(): compiler = str(candidate)
    if not compiler: raise RuntimeError('Install Inno Setup 6 to build the Windows Setup.exe')
    subprocess.run([compiler, str(recipe)], check=True)
    return output / f"{addon_id}-{manifest['version']}-windows-Setup.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--format', choices=['stage', 'linux', 'macos', 'windows'], required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    if args.format == 'stage':
        result, _ = stage(args.source, args.output)
    else:
        with tempfile.TemporaryDirectory(prefix='ecusim-addon-build-') as temp:
            payload, manifest = stage(args.source, Path(temp))
            if args.format == 'linux':
                result = portable_installer(payload, manifest, args.output / f"{manifest['id']}-{manifest['version']}-linux.run")
            elif args.format == 'macos': result = macos_installer(payload, manifest, args.output)
            else: result = windows_installer(payload, manifest, args.output)
    print(result)


if __name__ == '__main__':
    main()
