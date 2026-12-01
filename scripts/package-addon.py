#!/usr/bin/env python3
"""Build data-only vehicle add-ons and their separate, per-user platform installers.

The input is a source folder containing addon.json, GLBs, JSON lessons and licenses. No model is
fetched, bundled with the public application, or uploaded by this tool. The rules below mirror
the application's AddonRegistry; tests/addon-conformance.json holds cases both must agree on.
"""
import argparse
import importlib.util
import hashlib
import io
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile

_profile_spec = importlib.util.spec_from_file_location("vehicle_profile", Path(__file__).with_name("vehicle_profile.py"))
_profile_module = importlib.util.module_from_spec(_profile_spec)
_profile_spec.loader.exec_module(_profile_module)

# --- schema 1/2 limits: keep equal to addonlimits in src/core/addons/AddonRegistry.h -----------
MAX_FILE_BYTES = 150 * 1024 * 1024
MAX_PACKAGE_BYTES = 512 * 1024 * 1024
MAX_JSON_BYTES = 1024 * 1024
MAX_FILES = 256
MAX_VEHICLES = 32
MAX_LESSONS = 128
MAX_TEXT_LENGTH = 200
MAX_DESCRIPTION_LENGTH = 2000

ID = re.compile(r"[a-z0-9][a-z0-9-]{0,63}\Z")
RESERVED = re.compile(r"(con|prn|aux|nul|com[0-9]|lpt[0-9])\Z", re.I)
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+\Z")
SAFE_PATH = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*\Z")
EXTENSIONS = {".glb", ".json", ".txt", ".md"}
# Built-in simulations and the equipment each can carry (VehicleConfig::supports).
SIMULATIONS = {
    "automatic-car": {"engine_obd", "tpms", "srs", "esc"},
    "manual-car": {"engine_obd", "tpms", "srs", "esc"},
    "motorcycle": {"engine_obd"},
}


class PackageError(ValueError):
    """The source folder is not a valid schema 1 or 2 package."""


# An absent key, as opposed to a literal JSON null: null is never a valid value (the schema and
# the application's AddonRegistry reject it), absent optional values mean "none".
MISSING = object()


def valid_id(value):
    return isinstance(value, str) and bool(ID.fullmatch(value)) and not RESERVED.fullmatch(value)


def plain_text(value, max_length, required, multiline=False):
    """Absent (if optional) or a string without control characters; line feeds only in
    multi-line text (descriptions). Names, publishers and licenses are single lines."""
    if value is MISSING:
        return not required
    if not isinstance(value, str) or len(value) > max_length or (required and not value.strip()):
        return False
    return all(ord(c) >= 32 or (multiline and c == "\n") for c in value)


def string_list(value, field):
    if value is MISSING:
        return []
    if not isinstance(value, list) or not all(isinstance(v, str) for v in value) or len(set(value)) != len(value):
        raise PackageError(f"{field} must be an array of unique strings")
    return value


GLB_JSON, GLB_BIN = 0x4E4F534A, 0x004E4942


def valid_glb(path):
    """A complete, self-contained binary glTF 2.0 file (AddonRegistry's validGlb checks the same):
    header magic, version 2 and total length = file size; 4-byte aligned chunks that tile the rest
    of the file exactly, the first one JSON; JSON with asset.version 2.x whose buffers and images
    are embedded (no URI or a data: URI), a URI-less buffer backed by the second chunk, BIN."""
    size = path.stat().st_size
    with path.open("rb") as stream:
        header = stream.read(12)
        if len(header) != 12:
            return False
        magic, glb_version, length = struct.unpack("<4sII", header)
        if magic != b"glTF" or glb_version != 2 or length != size:
            return False
        offset, index, document, bin_length = 12, 0, None, -1
        while offset < size:
            chunk = stream.read(8)
            if len(chunk) != 8:
                return False
            chunk_length, chunk_type = struct.unpack("<II", chunk)
            if chunk_length % 4 or offset + 8 + chunk_length > size:
                return False
            if index == 0:
                if chunk_type != GLB_JSON or not chunk_length:
                    return False
                document = stream.read(chunk_length)
            else:
                if index == 1 and chunk_type == GLB_BIN:
                    bin_length = chunk_length
                stream.seek(offset + 8 + chunk_length)
            offset += 8 + chunk_length
            index += 1
    if document is None:
        return False
    try:
        gltf = json.loads(document.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return False
    if not isinstance(gltf, dict) or not isinstance(gltf.get("asset"), dict):
        return False
    asset_version = gltf["asset"].get("version")
    if not isinstance(asset_version, str) or not asset_version.startswith("2."):
        return False

    def embedded(uri):
        return isinstance(uri, str) and uri.startswith("data:")

    buffers = gltf.get("buffers") if isinstance(gltf.get("buffers"), list) else []
    for index, buffer in enumerate(buffers):
        buffer = buffer if isinstance(buffer, dict) else {}
        if "uri" not in buffer:
            byte_length = buffer.get("byteLength")
            if index != 0 or not isinstance(byte_length, int) or bin_length < byte_length:
                return False
        elif not embedded(buffer["uri"]):
            return False
    images = gltf.get("images") if isinstance(gltf.get("images"), list) else []
    return all("uri" not in image or embedded(image["uri"]) for image in images if isinstance(image, dict))


def read_json(path, what):
    if not path.is_file():
        raise PackageError(f"{what} is missing")
    if path.stat().st_size > MAX_JSON_BYTES:
        raise PackageError(f"{what} is larger than 1 MB")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PackageError(f"{what} is not valid JSON: {error}") from None
    if not isinstance(data, dict):
        raise PackageError(f"{what} must be a JSON object")
    return data


def validate(source):
    """Validates a source folder; returns (manifest, inventory). Raises PackageError."""
    source = Path(source).resolve()
    manifest = read_json(source / "addon.json", "addon.json")
    # Integral floats (1.0) are accepted, as the application's JSON reader does.
    if type(manifest.get("schemaVersion")) not in (int, float) or manifest["schemaVersion"] not in (1, 2):
        raise PackageError("Expected schemaVersion 1 or 2")
    if not valid_id(manifest.get("id")):
        raise PackageError("The add-on ID must be lowercase letters, digits and hyphens (at most 64)")
    if not isinstance(manifest.get("version"), str) or not VERSION.fullmatch(manifest["version"]):
        raise PackageError("version must be three numbers, such as 1.0.0")
    for key in ("minAppVersion", "maxAppVersion"):
        if key in manifest and (not isinstance(manifest[key], str) or not VERSION.fullmatch(manifest[key])):
            raise PackageError(f"{key} must be three numbers, such as 0.5.0")
    for key in ("name", "publisher", "license"):
        if not plain_text(manifest.get(key, MISSING), MAX_TEXT_LENGTH, True):
            raise PackageError(f"Invalid or missing {key} (one line of text)")
    if not plain_text(manifest.get("description", MISSING), MAX_DESCRIPTION_LENGTH, False, multiline=True):
        raise PackageError("Invalid description")
    if "files" in manifest:
        raise PackageError("Remove 'files' from the source manifest: the builder computes it")

    files, folded, total = [], set(), 0
    if (source / "addon.json").stat().st_nlink > 1:
        raise PackageError("Hard-linked source content is not permitted: addon.json")
    for path in sorted(source.rglob("*")):
        if path.is_symlink() or getattr(path, "is_junction", lambda: False)():
            raise PackageError(f"Linked source content is not permitted: {path}")
        if path.is_dir() or path.name == ".DS_Store" or path == source / "addon.json":
            continue
        if path.stat().st_nlink > 1:
            # Another name for content that may live outside the package.
            raise PackageError(f"Hard-linked source content is not permitted: {path}")
        relative = path.relative_to(source).as_posix()
        if len(relative) > MAX_TEXT_LENGTH or not SAFE_PATH.fullmatch(relative):
            raise PackageError(f"Unsafe file path: {relative}")
        for part in relative.split("/"):
            if part.endswith(".") or RESERVED.fullmatch(part.split(".")[0]):
                raise PackageError(f"Non-portable file name: {relative}")
        if path.suffix.lower() not in EXTENSIONS:
            raise PackageError(f"Unsupported file type (data only: .glb .json .txt .md): {relative}")
        if relative.casefold() in folded:
            raise PackageError(f"File names differing only in case: {relative}")
        size = path.stat().st_size
        if not 0 < size <= MAX_FILE_BYTES:
            raise PackageError(f"File must contain 1 byte through 150 MB: {relative}")
        total += size
        if total > MAX_PACKAGE_BYTES or len(files) >= MAX_FILES:
            raise PackageError("Package exceeds its size/file limit")
        with path.open("rb") as stream:
            checksum = hashlib.file_digest(stream, "sha256").hexdigest()
        files.append({"path": relative, "size": size, "sha256": checksum})
        folded.add(relative.casefold())
    paths = {entry["path"] for entry in files}
    if not isinstance(manifest.get("licenseFile"), str) or manifest["licenseFile"] not in paths:
        raise PackageError("A packaged licenseFile is required")

    vehicles = manifest.get("vehicles")
    if not isinstance(vehicles, list) or not 1 <= len(vehicles) <= MAX_VEHICLES:
        raise PackageError("Expected 1–32 vehicles")
    vehicle_ids = set()
    for vehicle in vehicles:
        if not isinstance(vehicle, dict):
            raise PackageError("Every vehicle must be an object")
        vehicle_id = vehicle.get("id")
        if not valid_id(vehicle_id) or vehicle_id == "sedan" or vehicle_id in vehicle_ids:
            raise PackageError(f"Invalid, reserved or repeated vehicle ID: {vehicle_id}")
        vehicle_ids.add(vehicle_id)
        if not plain_text(vehicle.get("name", MISSING), MAX_TEXT_LENGTH, True) or not plain_text(
                vehicle.get("description", MISSING), MAX_DESCRIPTION_LENGTH, False, multiline=True):
            raise PackageError(f"Invalid vehicle name or description: {vehicle_id}")
        simulation = vehicle.get("simulation")
        if simulation not in SIMULATIONS:
            raise PackageError(f"Unknown simulation {simulation!r}; expected one of {sorted(SIMULATIONS)}")
        model = vehicle.get("model")
        if not isinstance(model, str) or model not in paths or not model.endswith(".glb"):
            raise PackageError("A packaged .glb model is required")
        if not valid_glb(source / model):
            raise PackageError(f"Not a complete binary glTF 2.0 model: {model}")
        if "profile" in vehicle:
            profile = vehicle["profile"]
            if manifest["schemaVersion"] != 2 or not isinstance(profile, str) or profile not in paths or not profile.endswith(".json"):
                raise PackageError("Vehicle profiles require schema 2 and a declared JSON file")
            try:
                _profile_module.validate_profile(read_json(source / profile, profile), simulation)
            except ValueError as error:
                raise PackageError(f"{profile}: {error}") from None
        options = string_list(vehicle.get("equipmentOptions", MISSING), "equipmentOptions")
        defaults = string_list(vehicle.get("defaultEquipment", MISSING), "defaultEquipment")
        lessons = string_list(vehicle.get("lessons", MISSING), "lessons")
        if not set(options) <= SIMULATIONS[simulation]:
            raise PackageError(f"Equipment not available for a {simulation}: {sorted(set(options) - SIMULATIONS[simulation])}")
        if not set(defaults) <= set(options):
            raise PackageError("defaultEquipment must be a subset of equipmentOptions")
        if len(lessons) > MAX_LESSONS:
            raise PackageError("A vehicle may declare at most 128 lessons")
        for lesson in lessons:
            if lesson not in paths or not lesson.endswith(".json"):
                raise PackageError(f"Undeclared lesson: {lesson}")
            data = read_json(source / lesson, lesson)
            kinds = string_list(data.get("simulations", MISSING), f"{lesson}: simulations")
            string_list(data.get("topics", MISSING), f"{lesson}: topics")
            equipment = string_list(data.get("equipment", MISSING), f"{lesson}: equipment")
            if not plain_text(data.get("name", MISSING), MAX_TEXT_LENGTH, True) or not isinstance(data.get("steps"), list) \
                    or not data["steps"]:
                raise PackageError(f"{lesson} needs a name and steps")
            if simulation not in kinds:
                raise PackageError(f"{lesson} must list {simulation!r} in its 'simulations'")
            if not set(equipment) <= set(options):
                raise PackageError(f"{lesson} requires equipment outside the vehicle's options")
    return manifest, files


def stage(source, output):
    """Copies a validated package to output/<id> and writes the manifest with its inventory."""
    source = Path(source).resolve()
    manifest, files = validate(source)
    destination = Path(output).resolve() / manifest["id"]
    if destination.exists():
        raise PackageError(f"Output already exists: {destination}")
    destination.mkdir(parents=True)
    for entry in files:
        target = destination / entry["path"]
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / entry["path"], target)
    manifest = dict(manifest, files=files)
    (destination / "addon.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return destination, manifest


POSIX_INSTALLER = r'''#!/bin/sh
# EcuDiagSim add-on installer: per-user, data only. Usage: [--install|--uninstall]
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
case "$root" in /*) ;; *) echo 'The add-on folder (ECUSIM_ADDONS_DIR) must be an absolute path.' >&2; exit 1 ;; esac
action=${1:---install}
case "$action" in
    --install|--uninstall) ;;
    *) echo "Usage: $0 [--install|--uninstall]" >&2; exit 2 ;;
esac
target="$root/$addon_id"
backup="$root/.backup-$addon_id"
lock="$root/.lock-$addon_id"
staging=''
mkdir -p "$root"
for path in "$target" "$backup" "$lock"; do
    if [ -L "$path" ]; then echo "Refusing a linked add-on folder: $path" >&2; exit 1; fi
done

# One installer per add-on at a time. A lock whose owner is gone (killed, power loss) is stale.
locked=''
acquire_lock() {
    if mkdir "$lock" 2>/dev/null; then echo $$ > "$lock/pid"; return 0; fi
    owner=$(cat "$lock/pid" 2>/dev/null || :)
    if [ -z "$owner" ]; then sleep 1; owner=$(cat "$lock/pid" 2>/dev/null || :); fi
    if [ -n "$owner" ] && kill -0 "$owner" 2>/dev/null; then return 1; fi
    rm -rf -- "$lock"
    mkdir "$lock" 2>/dev/null || return 1
    echo $$ > "$lock/pid"
}
cleanup() {
    if [ -n "$staging" ]; then rm -rf -- "$staging"; fi
    if [ -n "$locked" ]; then rm -rf -- "$lock"; fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
if ! acquire_lock; then echo 'Another installer for this add-on is running.' >&2; exit 1; fi
locked=1

# The packager writes root fields at two spaces, with a comma after the ID.
check_owned_folder() {
    path=$1
    manifest="$path/addon.json"
    if [ ! -L "$path" ] && [ ! -e "$path" ]; then return 0; fi
    if [ -L "$path" ] || [ ! -d "$path" ] || [ -L "$manifest" ] || [ ! -f "$manifest" ] ||
        ! grep -Eq '^  "id": "@ID@",[[:space:]]*$' "$manifest"; then
        echo "Refusing to replace or remove an unrecognized add-on folder: $path" >&2
        exit 1
    fi
}
check_owned_folder "$target"
check_owned_folder "$backup"

# Finish an interrupted update: without the new folder the backup is the installation,
# with it the backup is only waiting to be deleted. Staging folders of earlier runs are stale.
if [ -d "$backup" ]; then
    if [ -e "$target" ]; then rm -rf -- "$backup"
    else mv -- "$backup" "$target"; echo "Restored the previous installation of $addon_id."; fi
fi
for stale in "$root"/.install-"$addon_id".*; do
    if [ -d "$stale" ] && [ ! -L "$stale" ]; then rm -rf -- "$stale"; fi
done

if [ "$action" = --uninstall ]; then
    rm -rf -- "$target"
    echo "Removed $addon_id. The main application is unchanged."
    exit 0
fi

staging=$(mktemp -d "$root/.install-$addon_id.XXXXXX")
line=$(awk '/^__ECUSIM_PAYLOAD__$/ {print NR+1; exit}' "$0")
tail -n +"$line" "$0" > "$staging/payload.tar.gz"
if command -v sha256sum >/dev/null 2>&1; then
    checksum=$(sha256sum "$staging/payload.tar.gz" | cut -d ' ' -f 1)
else
    checksum=$(shasum -a 256 "$staging/payload.tar.gz" | cut -d ' ' -f 1)
fi
if [ "$checksum" != '@SHA@' ]; then echo 'Installer integrity check failed: download it again.' >&2; exit 1; fi
mkdir "$staging/content"
tar -xzf "$staging/payload.tar.gz" -C "$staging/content"
# Publish by rename: the application never sees a partially copied package.
check_owned_folder "$target"
check_owned_folder "$backup"
if [ -d "$target" ]; then mv -- "$target" "$backup"; fi
if ! mv -- "$staging/content" "$target"; then
    if [ -d "$backup" ]; then mv -- "$backup" "$target"; fi
    echo 'Installation failed; the previous add-on was preserved.' >&2; exit 1
fi
rm -rf -- "$backup"
echo "Installed $addon_id @VERSION@. Choose its vehicle in EcuDiagSim."
exit 0
__ECUSIM_PAYLOAD__
'''


def portable_installer(payload, manifest, destination):
    """Self-extracting /bin/sh installer shared by Linux and the macOS installer app."""
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w:gz", format=tarfile.USTAR_FORMAT) as archive:
        for path in sorted(payload.rglob("*")):
            if path.is_file():
                info = archive.gettarinfo(str(path), arcname=path.relative_to(payload).as_posix())
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mode = 0o644
                info.mtime = 0
                with path.open("rb") as stream:
                    archive.addfile(info, stream)
    data = buffer.getvalue()
    script = (POSIX_INSTALLER.replace("@ID@", manifest["id"]).replace("@VERSION@", manifest["version"])
              .replace("@SHA@", hashlib.sha256(data).hexdigest()))
    destination.write_bytes(script.encode() + data)
    destination.chmod(0o755)
    return destination


def macos_installer(payload, manifest, output):
    if sys.platform != "darwin":
        raise RuntimeError("Build the macOS installer on macOS")
    with tempfile.TemporaryDirectory(prefix="ecusim-addon-mac-") as temp:
        temp = Path(temp)
        volume = temp / "volume"
        volume.mkdir()
        app = volume / (manifest["id"] + "-Installer.app")
        resources = app / "Contents/Resources"
        resources.mkdir(parents=True)
        executable = app / "Contents/MacOS/EcuDiagSimAddonInstaller"
        executable.parent.mkdir()
        source = Path(__file__).resolve().parent / "addon-installers/macos.m"
        subprocess.run(["xcrun", "clang", "-fobjc-arc", "-O2", "-Wall", "-arch", "arm64", "-arch", "x86_64",
                        "-mmacosx-version-min=12.0", str(source), "-framework", "Cocoa", "-o", str(executable)], check=True)
        metadata = {"CFBundleIdentifier": "io.github.alexxfromgit.ecudiagsim.addoninstaller." + manifest["id"],
                    "CFBundleExecutable": executable.name, "CFBundleName": "EcuDiagSim Add-on Installer",
                    "CFBundleDisplayName": manifest["name"], "CFBundlePackageType": "APPL",
                    "CFBundleShortVersionString": manifest["version"], "CFBundleVersion": manifest["version"],
                    "LSMinimumSystemVersion": "12.0", "NSHighResolutionCapable": True,
                    "NSPrincipalClass": "NSApplication"}
        icon = Path(__file__).resolve().parents[1] / "resources/icons/ecudiagsim.icns"
        if icon.is_file():
            shutil.copyfile(icon, resources / "AppIcon.icns")
            metadata["CFBundleIconFile"] = "AppIcon.icns"
        (app / "Contents/Info.plist").write_bytes(plistlib.dumps(metadata))
        portable_installer(payload, manifest, resources / "install.run")
        subprocess.run(["lipo", str(executable), "-verify_arch", "arm64", "x86_64"], check=True)
        # Ad hoc by default; set ECUSIM_CODESIGN_IDENTITY to a Developer ID for distribution.
        identity = os.environ.get("ECUSIM_CODESIGN_IDENTITY", "-")
        sign = ["codesign", "--force", "--deep", "--sign", identity]
        if identity != "-":
            sign += ["--options", "runtime", "--timestamp"]
        subprocess.run(sign + [str(app)], check=True)
        result = output / f"{manifest['id']}-{manifest['version']}-macos.dmg"
        subprocess.run(["hdiutil", "create", "-quiet", "-ov", "-format", "UDZO", "-volname", manifest["name"],
                        "-srcfolder", str(volume), str(result)], check=True)
        return result


INNO_RECIPE = r'''[Setup]
AppId=EcuDiagSimAddon-@ID@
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
Source: "@PAYLOAD@\*"; DestDir: "{code:GetStageDir}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Code]
const
  InvalidAttributes = $FFFFFFFF;
  ReparsePoint = $400;
var Stage, Root, Target, Backup: String;

{ Install/remove handshake with the application (AddonRegistry's InstallerLock): Setup creates
  its install mutex before touching anything, then gives up while the app's remove mutex exists.
  The handle is kept until Setup exits. }
function CreateMutex(Attributes: Cardinal; InitialOwner: Integer; Name: String): THandle;
  external 'CreateMutexW@kernel32.dll stdcall';

function ReadFileAttributes(Path: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function GetStageDir(Param: String): String;
begin
  Result := Stage;
end;

function IsAbsolute(Path: String): Boolean;
begin
  Result := ((Length(Path) >= 3) and (Path[2] = ':') and (Path[3] = '\')) or (Copy(Path, 1, 2) = '\\');
end;

{ The packager writes root fields at two spaces, with a comma after the ID. }
function IsAbsentOrOwnedFolder(Path: String): Boolean;
var Attributes: Cardinal; Lines: TArrayOfString; I: Integer;
begin
  Attributes := ReadFileAttributes(Path);
  Result := Attributes = InvalidAttributes;
  if Result then Exit;
  if ((Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0) or ((Attributes and ReparsePoint) <> 0) then Exit;
  Attributes := ReadFileAttributes(Path + '\addon.json');
  if (Attributes = InvalidAttributes) or ((Attributes and (FILE_ATTRIBUTE_DIRECTORY or ReparsePoint)) <> 0) then Exit;
  if not LoadStringsFromFile(Path + '\addon.json', Lines) then Exit;
  for I := 0 to GetArrayLength(Lines) - 1 do
    if Lines[I] = '  "id": "@ID@",' then begin
      Result := True;
      Exit;
    end;
end;

{ Staging folders of interrupted runs; SetupMutex guarantees none of them is in use. The '.'
  separator cannot occur in an ID, so another add-on's folder (ID "@ID@-...") never matches. }
procedure DeleteStaleStages();
var FindRec: TFindRec;
begin
  if FindFirst(Root + '\.install-@ID@.*', FindRec) then
  try
    repeat
      if (FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
        DelTree(Root + '\' + FindRec.Name, True, True, True);
    until not FindNext(FindRec);
  finally
    FindClose(FindRec);
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := False;
  if CreateMutex(0, 0, 'EcuDiagSimAddonInstall-@ID@') = 0 then begin
    SuppressibleMsgBox('Cannot start the add-on installation.', mbError, MB_OK, IDOK);
    Exit;
  end;
  if CheckForMutexes('EcuDiagSimAddonRemove-@ID@') then begin
    SuppressibleMsgBox('EcuDiagSim is removing this add-on. Try again when it has finished.', mbError, MB_OK, IDOK);
    Exit;
  end;
  Root := GetEnv('ECUSIM_ADDONS_DIR');
  if Root = '' then
    Root := ExpandConstant('{localappdata}\EcuDiagSim-AddOns')
  else if not IsAbsolute(Root) then begin
    SuppressibleMsgBox('ECUSIM_ADDONS_DIR must be an absolute path.', mbError, MB_OK, IDOK);
    Exit;
  end;
  Target := Root + '\@ID@';
  Backup := Root + '\.backup-@ID@';
  ForceDirectories(Root);
  if not IsAbsentOrOwnedFolder(Target) or not IsAbsentOrOwnedFolder(Backup) then begin
    SuppressibleMsgBox('An unrecognized folder is using this add-on''s installation or backup path. Move it before installing.', mbError, MB_OK, IDOK);
    Exit;
  end;
  { Finish an interrupted update: without the new folder the backup is the installation. }
  if DirExists(Backup) then begin
    if DirExists(Target) then
      DelTree(Backup, True, True, True)
    else if not RenameFile(Backup, Target) then begin
      SuppressibleMsgBox('A previous update was interrupted and could not be completed: ' + Backup, mbError, MB_OK, IDOK);
      Exit;
    end;
  end;
  DeleteStaleStages();
  Stage := Root + '\.install-@ID@.' + GetDateTimeString('yyyymmddhhnnsszzz', #0, #0);
  Result := True;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    if not IsAbsentOrOwnedFolder(Target) or not IsAbsentOrOwnedFolder(Backup) then
      RaiseException('An unrecognized folder is using this add-on''s installation or backup path.');
    { Publish by rename: the application never sees a partially copied package. }
    if DirExists(Target) and not RenameFile(Target, Backup) then
      RaiseException('Cannot update the add-on. Close applications using its files and retry.');
    if not RenameFile(Stage, Target) then begin
      if DirExists(Backup) then RenameFile(Backup, Target);
      RaiseException('Installation failed. The previous add-on was preserved.');
    end;
    if DirExists(Backup) then DelTree(Backup, True, True, True);
  end;
end;

procedure DeinitializeSetup();
begin
  { Cancelled or failed: remove the partial copy. After success the folder no longer exists. }
  if (Stage <> '') and DirExists(Stage) then
    DelTree(Stage, True, True, True);
end;
'''


def inno_value(value):
    """A [Setup] directive value: braces start Inno constants and must be doubled."""
    if any(ord(c) < 32 for c in value):
        raise PackageError("Setup values cannot contain control characters")
    return value.replace("{", "{{")


def windows_installer(payload, manifest, output, compile_installer=True):
    """Inno Setup, no elevation. Settings in the app owns removal: no orphan OS uninstall entry."""
    addon_id = manifest["id"]  # validated: lowercase letters, digits and hyphens only
    recipe = output / f"{addon_id}.iss"
    replacements = {"ID": addon_id, "NAME": inno_value(manifest["name"]), "VERSION": manifest["version"],
                    "PUBLISHER": inno_value(manifest["publisher"]), "OUTPUT": inno_value(str(output.resolve())),
                    "PAYLOAD": inno_value(str(payload.resolve())),
                    "LICENSE": inno_value(str((payload / manifest["licenseFile"]).resolve()))}
    content = INNO_RECIPE
    for key, value in replacements.items():
        content = content.replace("@" + key + "@", value)
    recipe.write_text(content, encoding="utf-8-sig")
    if not compile_installer:
        return recipe
    compiler = shutil.which("ISCC") or shutil.which("iscc")
    if not compiler:
        for base in (os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"), os.environ.get("ProgramFiles", "C:/Program Files")):
            candidate = Path(base) / "Inno Setup 6/ISCC.exe"
            if candidate.is_file():
                compiler = str(candidate)
                break
    if not compiler:
        raise RuntimeError("Install Inno Setup 6 to build the Windows Setup.exe")
    subprocess.run([compiler, "/Q", str(recipe)], check=True)
    return output / f"{addon_id}-{manifest['version']}-windows-Setup.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", type=Path, required=True, help="package source folder with addon.json")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--format", choices=["check", "stage", "linux", "macos", "windows"], required=True,
                        help="check validates only; stage writes the hashed payload folder")
    args = parser.parse_args()
    try:
        if args.format == "check":
            manifest, files = validate(args.source)
            print(f"{manifest['id']} {manifest['version']}: {len(files)} files, valid")
            return
        args.output.mkdir(parents=True, exist_ok=True)
        if args.format == "stage":
            result, _ = stage(args.source, args.output)
        else:
            with tempfile.TemporaryDirectory(prefix="ecusim-addon-build-") as temp:
                payload, manifest = stage(args.source, Path(temp))
                if args.format == "linux":
                    result = portable_installer(payload, manifest, args.output / f"{manifest['id']}-{manifest['version']}-linux.run")
                elif args.format == "macos":
                    result = macos_installer(payload, manifest, args.output)
                else:
                    result = windows_installer(payload, manifest, args.output)
    except PackageError as error:
        sys.exit(f"error: {error}")
    print(result)


if __name__ == "__main__":
    main()
