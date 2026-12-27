"""Packager and installer tests. Native installer builds are opt-in (ECUSIM_TEST_NATIVE_INSTALLERS=1)."""
import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("package_addon", ROOT / "scripts/package-addon.py")
pack = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pack)
CONFORMANCE = json.loads((Path(__file__).resolve().parent / "addon-conformance.json").read_text(encoding="utf-8"))


GLB_JSON, GLB_BIN = 0x4E4F534A, 0x004E4942


def glb(version=2, extra_length=0, document=b'{"asset":{"version":"2.0"},"scenes":[{}],"scene":0}',
        first_type=GLB_JSON, binary=None, json_overrun=0):
    """A binary glTF file; tests/AddonTestUtil.h builds the same bytes for the registry tests."""
    data = document + b" " * (-len(document) % 4)
    body = struct.pack("<II", len(data) + json_overrun, first_type) + data
    if binary is not None:
        binary += b"\0" * (-len(binary) % 4)
        body += struct.pack("<II", len(binary), GLB_BIN) + binary
    return struct.pack("<4sII", b"glTF", version, 12 + len(body) + extra_length) + body


GLB_FILES = {
    "@glb": glb(), "@glb-v1": glb(version=1), "@glb-truncated": glb(extra_length=64),
    "@glb-header-only": struct.pack("<4sII", b"glTF", 2, 12),
    "@glb-bin-first": glb(first_type=GLB_BIN),
    "@glb-chunk-overrun": glb(json_overrun=8),
    "@glb-external-buffer": glb(document=b'{"asset":{"version":"2.0"},"buffers":[{"uri":"model.bin","byteLength":4}]}'),
    "@glb-with-bin": glb(document=b'{"asset":{"version":"2.0"},"buffers":[{"byteLength":4}]}', binary=b"\1\2\3\4"),
}


def file_bytes(content):
    return GLB_FILES.get(content) or content.encode("utf-8")


def merge_patch(target, patch):
    """RFC 7386: objects merge, null removes, anything else replaces. The string "@null" sets a
    literal JSON null (merge patch alone cannot express one)."""
    if patch == "@null":
        return None
    if not isinstance(patch, dict):
        return copy.deepcopy(patch)
    result = dict(target) if isinstance(target, dict) else {}
    for key, value in patch.items():
        if value is None:
            result.pop(key, None)
        else:
            result[key] = merge_patch(result.get(key), value)
    return result


def write_case(source, case):
    """Writes the base package with the case's patches into an empty source folder."""
    base = CONFORMANCE["base"]
    manifest = merge_patch(base["manifest"], case.get("manifest", {}))
    if "vehicle" in case and manifest.get("vehicles"):
        manifest["vehicles"] = [merge_patch(manifest["vehicles"][0], case["vehicle"])] + manifest["vehicles"][1:]
    lesson = merge_patch(base["lesson"], case.get("lesson", {}))
    files = dict(base["files"], **case.get("files", {}))
    files["lessons/stand.json"] = json.dumps(lesson)
    for relative, content in files.items():
        path = source / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(file_bytes(content))
    (source / "addon.json").write_text(json.dumps(manifest), encoding="utf-8")
    return manifest


class AddonPackaging(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ecusim-addon-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "private source"
        self.source.mkdir()
        self.manifest = write_case(self.source, {"name": "base", "valid": True})

    def test_conformance_cases(self):
        for case in CONFORMANCE["cases"]:
            if case.get("skipOnWindows") and os.name == "nt":
                continue
            with self.subTest(case["name"]):
                source = Path(tempfile.mkdtemp(dir=self.root))
                write_case(source, case)
                if case["valid"]:
                    pack.validate(source)
                else:
                    with self.assertRaises(pack.PackageError):
                        pack.validate(source)

    def test_limits_match_the_application_registry(self):
        header = (ROOT / "src/core/addons/AddonRegistry.h").read_text(encoding="utf-8")
        found = {name: eval(expression) for name, expression in  # noqa: S307 - digits and '*' only
                 re.findall(r"constexpr \w+ (k\w+) = ([0-9 *]+);", header)}
        self.assertEqual(found, {"kMaxFileBytes": pack.MAX_FILE_BYTES, "kMaxPackageBytes": pack.MAX_PACKAGE_BYTES,
                                 "kMaxJsonBytes": pack.MAX_JSON_BYTES, "kMaxFiles": pack.MAX_FILES,
                                 "kMaxVehicles": pack.MAX_VEHICLES, "kMaxLessons": pack.MAX_LESSONS,
                                 "kMaxTextLength": pack.MAX_TEXT_LENGTH,
                                 "kMaxDescriptionLength": pack.MAX_DESCRIPTION_LENGTH})

    def test_staged_manifests_match_the_published_schema(self):
        try:
            import jsonschema
        except ImportError:
            self.skipTest("jsonschema is not installed")
        schema = json.loads((ROOT / "docs/addon.schema.json").read_text(encoding="utf-8"))
        jsonschema.Draft202012Validator.check_schema(schema)
        validator = jsonschema.Draft202012Validator(schema)
        for case in CONFORMANCE["cases"]:
            if case.get("skipOnWindows") and os.name == "nt":
                continue  # e.g. a reserved device name: the file cannot be created here
            with self.subTest(case["name"]):
                source = Path(tempfile.mkdtemp(dir=self.root))
                manifest = write_case(source, case)
                if case["valid"]:
                    _, staged = pack.stage(source, Path(tempfile.mkdtemp(dir=self.root)))
                    validator.validate(staged)
                elif case.get("schemaRejects"):
                    self.assertTrue(list(validator.iter_errors(manifest)), "the schema accepts this mistake")

    def test_vehicle_profiles(self):
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        manifest = copy.deepcopy(self.manifest)
        manifest["schemaVersion"] = 2.0  # matches the runtime's JSON numeric comparison
        manifest["vehicles"][0]["profile"] = "profile.json"
        # The base fixture is a motorcycle; use a matching automatic vehicle.
        manifest["vehicles"][0]["simulation"] = "automatic-car"
        manifest["vehicles"][0]["lessons"] = []
        (self.source / "addon.json").write_text(json.dumps(manifest), encoding="utf-8")
        profile_path = self.source / "profile.json"
        legacy = dict(profile, profileVersion=1.0)
        del legacy["electrical"]
        profile_path.write_text(json.dumps(legacy), encoding="utf-8")
        pack.validate(self.source)
        profile["profileVersion"] = 2.0
        profile_path.write_text(json.dumps(profile), encoding="utf-8")
        pack.validate(self.source)
        def parameter(name):
            return profile["parameters"][name]["value"]

        for field, value in [("tankL", -1), ("displacementL", True), ("massKg", 10**400), ("firmware", 1),
                             ("tankL", 20), ("redlineRpm", parameter("peakTorqueRpm") - 100),
                             ("ratios", [7, 6, 5, 4, 3, 2, 1]), ("ratios", [3, 3, 1]), ("ratios", [3, 0]),
                             # Same limits as tests/tst_vehicle_data.cpp: transport ranges, crank
                             # sensor overshoot, inherited idle thresholds, ABS coding, MAF range.
                             ("redlineRpm", 16000), ("peakTorqueNm", 1600), ("ckpMaxRpm", parameter("redlineRpm") + 100),
                             ("idleRpm", 1100), ("idleRpm", 1500), ("wheelRadiusM", .4), ("displacementL", 10),
                             # The wired MAF characteristic is made for a smaller engine than 6 l.
                             ("displacementL", 6)]:
            with self.subTest(field=field, value=value):
                invalid = copy.deepcopy(profile)
                record = dict(invalid["parameters"]["tankL"], value=value)
                invalid["parameters"][field] = record
                profile_path.write_text(json.dumps(invalid), encoding="utf-8")
                with self.assertRaises(pack.PackageError):
                    pack.validate(self.source)
        profile_path.write_text(json.dumps(profile), encoding="utf-8")
        manifest["schemaVersion"] = 1
        (self.source / "addon.json").write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaises(pack.PackageError):
            pack.validate(self.source)

    def test_profile_schema_matches_shared_bounds(self):
        try:
            import jsonschema
        except ImportError:
            self.skipTest("jsonschema is not installed")
        schema = json.loads((ROOT / "docs/vehicle-profile.schema.json").read_text(encoding="utf-8"))
        jsonschema.Draft202012Validator.check_schema(schema)
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        jsonschema.validate(profile, schema)
        for name, (minimum, maximum) in pack._profile_module.RULES.items():
            value_schema = schema["properties"]["parameters"]["properties"][name]["properties"]["value"]
            self.assertEqual((value_schema["minimum"], value_schema["maximum"]), (minimum, maximum))
        for change in ({"sources": None}, {"modelRotationDeg": {"value": [0, 0, 361]}},
                       {"sources": {"bad\n": {"title": "Manual", "reference": "p. 1"}}},
                       {"markers": {"bad\n": profile["markers"]["ecm"]}},
                       {"electrical": {"nodes": {"ground\n": "Ground"}}},
                       {"markers": {"ecm": {"source": profile["markers"]["ecm"]["source"] + "\n"}}}):
            invalid = merge_patch(profile, change)
            with self.assertRaises(jsonschema.ValidationError):
                jsonschema.validate(invalid, schema)
            with self.assertRaises(ValueError):
                pack._profile_module.validate_profile(invalid, "automatic-car")

    @staticmethod
    def _apply_case(profile, case):
        def index(container, key):
            # {"id": ...} selects an array element by its id.
            if isinstance(key, dict):
                return next(i for i, item in enumerate(container) if item.get("id") == key["id"])
            return key

        invalid = copy.deepcopy(profile)
        parent = invalid
        for key in case["path"][:-1]:
            parent = parent[index(parent, key)]
        key = index(parent, case["path"][-1])
        if "value" in case:
            parent[key] = case["value"]
        else:
            del parent[key]
        return invalid

    def test_electrical_cases_and_schema_agree(self):
        try:
            import jsonschema
        except ImportError:
            self.skipTest("jsonschema is not installed")
        schema = json.loads((ROOT / "docs/vehicle-profile.schema.json").read_text(encoding="utf-8"))
        validator = jsonschema.Draft202012Validator(schema)
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        for case in json.loads((ROOT / "tests/electrical-conformance.json").read_text(encoding="utf-8")):
            with self.subTest(case["name"]):
                # schemaRejects: false documents a check only the C++ and Python validators make.
                self.assertEqual(not validator.is_valid(self._apply_case(profile, case)), case.get("schemaRejects", True))

    def test_electrical_validation_matches_application(self):
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        cases = json.loads((ROOT / "tests/electrical-conformance.json").read_text(encoding="utf-8"))
        for case in cases:
            with self.subTest(case["name"]):
                with self.assertRaises(ValueError):
                    pack._profile_module.validate_profile(self._apply_case(profile, case), "automatic-car")
        integral = copy.deepcopy(profile)
        integral["profileVersion"] = 2.0  # Qt reads JSON numbers as doubles and accepts this too
        pack._profile_module.validate_profile(integral, "automatic-car")
        # Ignition coils come as a set: four consumers and a driver, or no coil circuit at all.
        coils = [f"ignition_coil_{cylinder}" for cylinder in range(1, 5)]
        no_consumers, no_driver = copy.deepcopy(profile), copy.deepcopy(profile)
        for coil in coils:
            del no_consumers["electrical"]["consumers"][coil]
        for branch in no_driver["electrical"]["branches"]:
            if branch.get("control") == "ignition_coils":
                branch["control"] = "always"
        for name, invalid in (("consumers", no_consumers), ("driver", no_driver)):
            with self.subTest(name), self.assertRaisesRegex(ValueError, "Ignition coils"):
                pack._profile_module.validate_profile(invalid, "automatic-car")
        for coil in coils:
            del no_driver["electrical"]["consumers"][coil]
        pack._profile_module.validate_profile(no_driver, "automatic-car")
        legacy = copy.deepcopy(profile)
        del legacy["electrical"]
        legacy["profileVersion"] = 1
        pack._profile_module.validate_profile(legacy, "automatic-car")

    def test_speed_and_fuel_limits_match_the_loader(self):
        """The same examples as tst_VehicleData::speedAndFuelStayWithinTheBus."""
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        # Without the circuit: the fixture's own MAF characteristic ends below the fast engine's air flow.
        del profile["electrical"]
        profile["profileVersion"] = 1
        validate = pack._profile_module.validate_profile

        def changed(ratios=None, **values):
            result = copy.deepcopy(profile)
            for key, value in values.items():
                result["parameters"][key] = dict(result["parameters"]["tankL"], value=value)
            if ratios:
                result["parameters"]["ratios"]["value"] = ratios
            return result
        fast = {"redlineRpm": 15800, "ckpMaxRpm": 16000}
        validate(changed(finalDrive=10, **fast), "automatic-car")
        validate(changed(finalDrive=10, reverseRatio=0, **fast), "automatic-car")  # 0: no reverse gear
        validate(changed(redlineRpm=6000, peakTorqueNm=1500, peakTorqueRpm=4000, torqueSpanRpm=25000), "automatic-car")
        for name, invalid in (("speed", changed([1.0], finalDrive=3.2, **fast)),
                              ("speed", changed(finalDrive=10, reverseRatio=0.5, **fast)),
                              ("speed", changed([15], finalDrive=0.5, reverseRatio=5e-324)),
                              ("fuel", changed(finalDrive=10, peakTorqueNm=1500, peakTorqueRpm=9000, torqueSpanRpm=25000, **fast))):
            with self.subTest(name), self.assertRaisesRegex(ValueError, name):
                validate(invalid, "automatic-car")

    def test_evidence_statuses_match_the_loader(self):
        """The same examples as tst_VehicleData::evidenceStatuses."""
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        validate = pack._profile_module.validate_profile
        for status in ("documented", "derived", "estimated"):
            with self.subTest(status):
                profile["parameters"]["tankL"]["status"] = status
                validate(profile, "automatic-car")
        profile["parameters"]["tankL"]["status"] = "invented"
        with self.assertRaisesRegex(ValueError, "tankL"):
            validate(profile, "automatic-car")

    def test_profile_text_and_identifiers_match_the_loader(self):
        profile = json.loads((ROOT / "tests/fixtures/profile-car/profile.json").read_text(encoding="utf-8"))
        validate = pack._profile_module.validate_profile
        # Characters, not UTF-16 units: 1001 emoji are 2002 units in the application's QString.
        car = "\U0001F697"
        for note, valid in ((car * 1001, True), ("x" * 2000, True), (car * 2001, False), ("x" * 2001, False)):
            with self.subTest(length=len(note), valid=valid):
                changed = copy.deepcopy(profile)
                changed["parameters"]["tankL"]["note"] = note
                if valid:
                    validate(changed, "automatic-car")
                else:
                    with self.assertRaises(ValueError):
                        validate(changed, "automatic-car")
        for section in ("markers", "sources"):
            with self.subTest(section=section):
                changed = copy.deepcopy(profile)
                first = next(iter(changed[section]))
                changed[section][first + "\n"] = changed[section][first]
                with self.assertRaises(ValueError):
                    validate(changed, "automatic-car")

    def test_inventory_and_data_only_policy(self):
        payload, manifest = pack.stage(self.source, self.root / "stage")
        for file in manifest["files"]:
            data = (payload / file["path"]).read_bytes()
            self.assertEqual(len(data), file["size"])
            self.assertEqual(hashlib.sha256(data).hexdigest(), file["sha256"])
        self.assertNotIn("files", json.loads((self.source / "addon.json").read_text()))
        (self.source / "plugin.py").write_text('print("must never run")')
        with self.assertRaisesRegex(pack.PackageError, "Unsupported"):
            pack.stage(self.source, self.root / "other stage")

    def test_rejects_links(self):
        if os.name == "nt":
            self.skipTest("symbolic links need extra privileges on Windows")
        (self.source / "linked.glb").symlink_to(self.source / "models/vehicle.glb")
        with self.assertRaisesRegex(pack.PackageError, "Linked"):
            pack.stage(self.source, self.root / "stage")

    def test_rejects_hard_links(self):
        # A hard link is another name for a file that may live outside the package.
        outside = self.root / "outside.txt"
        outside.write_text("not part of the package")
        os.link(outside, self.source / "NOTICE.txt")
        with self.assertRaisesRegex(pack.PackageError, "Hard-linked"):
            pack.stage(self.source, self.root / "stage")

    def test_windows_recipe(self):
        manifest = dict(self.manifest, name="Test {braces} package")
        (self.source / "addon.json").write_text(json.dumps(manifest))
        payload, manifest = pack.stage(self.source, self.root / "stage")
        out = self.root / "windows"
        out.mkdir()
        content = pack.windows_installer(payload, manifest, out, compile_installer=False).read_text(encoding="utf-8-sig")
        self.assertIn("PrivilegesRequired=lowest", content)
        self.assertIn("Uninstallable=no", content)  # removal belongs to the main app's Settings
        self.assertIn("RenameFile(Stage, Target)", content)
        self.assertIn("procedure DeinitializeSetup", content)  # cancelled copies are removed
        self.assertIn("DeleteStaleStages", content)
        self.assertIn("CheckForMutexes('EcuDiagSimAddonRemove-conformance')", content)  # app removal handshake
        self.assertIn("AppName=Test {{braces} package", content)  # Inno doubles only the opening brace
        self.assertNotRegex(content, r"@[A-Z]+@")


@unittest.skipIf(os.name == "nt", "the POSIX installer is exercised on macOS and Linux")
class PosixInstaller(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ecusim-installer-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        source = self.root / "source"
        source.mkdir()
        write_case(source, {"name": "base", "valid": True})
        self.payload, self.manifest = pack.stage(source, self.root / "stage")
        self.installer = pack.portable_installer(self.payload, self.manifest, self.root / "install.run")
        self.addons = self.root / "user data" / "addons"
        self.installed = self.addons / self.manifest["id"]
        self.env = dict(os.environ, ECUSIM_ADDONS_DIR=str(self.addons))

    def run_installer(self, *args, path=None):
        return subprocess.run([str(path or self.installer), *args], env=self.env, capture_output=True, text=True)

    def test_install_update_integrity_and_removal(self):
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertEqual((self.installed / "models/vehicle.glb").read_bytes(), (self.payload / "models/vehicle.glb").read_bytes())
        # An update replaces the complete directory; obsolete payloads do not survive.
        (self.installed / "obsolete.txt").write_text("old package file")
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertFalse((self.installed / "obsolete.txt").exists())
        corrupt = self.root / "corrupt.run"
        raw = self.installer.read_bytes()
        corrupt.write_bytes(raw[:-1] + bytes([raw[-1] ^ 0xFF]))
        corrupt.chmod(0o755)
        result = self.run_installer(path=corrupt)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("integrity", result.stderr)
        self.assertTrue((self.installed / "models/vehicle.glb").is_file())
        self.assertEqual(self.run_installer("--uninstall").returncode, 0)
        self.assertFalse(self.installed.exists())
        self.assertTrue(self.addons.is_dir())
        self.assertEqual(sorted(p.name for p in self.addons.iterdir()), [])  # no lock or staging left

    def test_recovers_an_interrupted_update(self):
        # Interrupted after the old folder was moved aside: the backup is the installation.
        backup = self.addons / f".backup-{self.manifest['id']}"
        backup.mkdir(parents=True)
        shutil.copyfile(self.payload / "addon.json", backup / "addon.json")
        stale_stage = self.addons / f".install-{self.manifest['id']}.abc123"
        stale_stage.mkdir()
        result = self.run_installer("--uninstall")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Restored", result.stdout)
        self.assertFalse(backup.exists() or stale_stage.exists() or self.installed.exists())
        # Interrupted after the new folder was published: only the backup's deletion remained.
        self.assertEqual(self.run_installer().returncode, 0)
        backup.mkdir()
        shutil.copyfile(self.payload / "addon.json", backup / "addon.json")
        self.assertEqual(self.run_installer().returncode, 0)
        self.assertFalse(backup.exists())
        self.assertTrue((self.installed / "addon.json").is_file())

    def test_preserves_unrecognized_folders(self):
        self.installed.mkdir(parents=True)
        note = self.installed / "personal-note.txt"
        note.write_text("Unrelated data")
        for args in [(), ("--uninstall",)]:
            with self.subTest(args=args):
                result = self.run_installer(*args)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("unrecognized", result.stderr)
                self.assertEqual(note.read_text(), "Unrelated data")

        # A backup with a different ID must not be restored or purged either.
        backup = self.addons / f".backup-{self.manifest['id']}"
        self.installed.rename(backup)
        (backup / "addon.json").write_text(json.dumps(dict(self.manifest, id="another-addon"), indent=2))
        result = self.run_installer()
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.installed.exists())
        self.assertEqual((backup / note.name).read_text(), "Unrelated data")

    def test_stale_and_live_locks(self):
        lock = self.addons / f".lock-{self.manifest['id']}"
        lock.mkdir(parents=True)
        dead = subprocess.Popen(["true"])
        dead.wait()
        (lock / "pid").write_text(str(dead.pid))
        self.assertEqual(self.run_installer().returncode, 0)  # owner gone: stale lock replaced
        self.assertFalse(lock.exists())
        lock.mkdir()
        (lock / "pid").write_text(str(os.getpid()))  # a running process owns it
        result = self.run_installer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("running", result.stderr)
        self.assertTrue(lock.exists())


@unittest.skipUnless(os.environ.get("ECUSIM_TEST_NATIVE_INSTALLERS") == "1", "native installer builds are opt-in")
class NativeInstaller(unittest.TestCase):
    def test_native_installer_build(self):
        with tempfile.TemporaryDirectory(prefix="ecusim-native-") as temp:
            root = Path(temp)
            source = root / "source"
            source.mkdir()
            write_case(source, {"name": "base", "valid": True})
            payload, manifest = pack.stage(source, root / "stage")
            out = root / "native"
            out.mkdir()
            if sys.platform == "darwin":
                result = pack.macos_installer(payload, manifest, out)
                subprocess.run(["hdiutil", "imageinfo", str(result)], check=True, capture_output=True)
            elif os.name == "nt":
                result = pack.windows_installer(payload, manifest, out)
                addons = root / "native installed"
                env = dict(os.environ, ECUSIM_ADDONS_DIR=str(addons))
                setup = [str(result), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"]
                installed = addons / manifest["id"]
                backup = addons / f".backup-{manifest['id']}"
                installed.mkdir(parents=True)
                note = installed / "personal-note.txt"
                note.write_text("Unrelated data")
                self.assertNotEqual(subprocess.run(setup, env=env).returncode, 0)
                self.assertEqual(note.read_text(), "Unrelated data")
                installed.rename(backup)
                backup_manifest = backup / "addon.json"
                backup_manifest.write_text(json.dumps(dict(manifest, id="another-addon"), indent=2))
                self.assertNotEqual(subprocess.run(setup, env=env).returncode, 0)
                self.assertFalse(installed.exists())
                self.assertEqual((backup / note.name).read_text(), "Unrelated data")

                # An interrupted earlier update left only its backup: Setup completes it.
                shutil.copyfile(payload / "addon.json", backup_manifest)
                (addons / f".install-{manifest['id']}.20000101000000000").mkdir()
                # Staging of another add-on whose ID starts with this one's: not ours to delete.
                other = addons / f".install-{manifest['id']}-other.20000101000000000"
                other.mkdir()
                # While the app removes this add-on it holds the remove mutex
                # (AddonRegistry::removeMutexName): Setup must not touch anything meanwhile, not
                # even the recovery of the interrupted update above.
                import ctypes
                kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
                kernel32.CreateMutexW.restype = ctypes.c_void_p
                mutex = kernel32.CreateMutexW(None, False, f"EcuDiagSimAddonRemove-{manifest['id']}")
                self.assertTrue(mutex)
                try:
                    self.assertNotEqual(subprocess.run(setup, env=env).returncode, 0)
                    self.assertFalse((addons / manifest["id"]).exists())
                    self.assertTrue(backup.is_dir())
                finally:
                    kernel32.CloseHandle(ctypes.c_void_p(mutex))
                subprocess.run(setup, env=env, check=True)
                self.assertEqual(json.loads((installed / "addon.json").read_text(encoding="utf-8"))["id"], manifest["id"])
                self.assertEqual(sorted(p.name for p in addons.iterdir()), sorted([manifest["id"], other.name]))
            else:
                result = pack.portable_installer(payload, manifest, out / "installer.run")
            self.assertTrue(result.is_file())


if __name__ == "__main__":
    unittest.main()
