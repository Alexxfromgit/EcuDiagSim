import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

SPEC = importlib.util.spec_from_file_location('package_addon', Path(__file__).resolve().parents[1] / 'scripts/package-addon.py')
pack = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pack)


class AddonPackaging(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='ecusim-addon-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / 'private source'
        self.source.mkdir()
        data = b'{"asset":{"version":"2.0"},"scenes":[{}],"scene":0}'
        data += b' ' * (-len(data) % 4)
        (self.source / 'model.glb').write_bytes(struct.pack('<4sIIII', b'glTF', 2, 20 + len(data), len(data), 0x4e4f534a) + data)
        (self.source / 'LICENSE.txt').write_text('Synthetic packaging fixture.\n')
        self.manifest = {'schemaVersion': 1, 'id': 'test-bike', 'name': 'Example Motorcycle', 'version': '1.0.0',
                         'minAppVersion': '0.4.0', 'publisher': 'EcuDiagSim tests', 'license': 'Test fixture',
                         'licenseFile': 'LICENSE.txt', 'vehicles': [{'id': 'example-bike', 'name': 'Example bike',
                         'simulation': 'motorcycle', 'model': 'model.glb', 'equipmentOptions': ['engine_obd'],
                         'defaultEquipment': [], 'lessons': []}]}
        self.write_manifest()

    def write_manifest(self):
        (self.source / 'addon.json').write_text(json.dumps(self.manifest))

    def test_inventory_and_data_only_policy(self):
        payload, manifest = pack.stage(self.source, self.root / 'stage')
        for file in manifest['files']:
            data = (payload / file['path']).read_bytes()
            self.assertEqual(len(data), file['size'])
            self.assertEqual(hashlib.sha256(data).hexdigest(), file['sha256'])
        (self.source / 'plugin.py').write_text('print("must never run")')
        with self.assertRaisesRegex(ValueError, 'Unsupported'):
            pack.stage(self.source, self.root / 'other stage')

    def test_rejects_links_and_nonportable_names(self):
        (self.source / 'CON.txt').write_text('reserved on Windows')
        with self.assertRaisesRegex(ValueError, 'Non-portable'):
            pack.stage(self.source, self.root / 'stage')
        (self.source / 'CON.txt').unlink()
        if os.name != 'nt':
            (self.source / 'linked.glb').symlink_to(self.source / 'model.glb')
            with self.assertRaisesRegex(ValueError, 'Linked'):
                pack.stage(self.source, self.root / 'stage')

    @unittest.skipIf(os.name == 'nt', 'POSIX installer is exercised on macOS/Linux')
    def test_installer_update_integrity_and_removal(self):
        payload, manifest = pack.stage(self.source, self.root / 'stage')
        installer = pack.portable_installer(payload, manifest, self.root / 'install.run')
        install_root = self.root / 'user data' / 'addons'
        env = dict(os.environ, ECUSIM_ADDONS_DIR=str(install_root))
        def run(path, *args):
            return subprocess.run([str(path), *args], env=env, capture_output=True, text=True)
        self.assertEqual(run(installer).returncode, 0)
        installed = install_root / 'test-bike'
        self.assertEqual((installed / 'model.glb').read_bytes(), (payload / 'model.glb').read_bytes())
        # An update replaces the complete directory; obsolete payloads do not survive.
        (installed / 'obsolete.txt').write_text('old package file')
        self.assertEqual(run(installer).returncode, 0)
        self.assertFalse((installed / 'obsolete.txt').exists())
        corrupt = self.root / 'corrupt.run'
        raw = installer.read_bytes()
        corrupt.write_bytes(raw[:-1] + bytes([raw[-1] ^ 0xff]))
        corrupt.chmod(0o755)
        result = run(corrupt)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('integrity', result.stderr)
        self.assertTrue((installed / 'model.glb').is_file())
        self.assertEqual(run(installer, '--uninstall').returncode, 0)
        self.assertFalse(installed.exists())
        self.assertTrue(install_root.is_dir())

    def test_windows_recipe_uses_per_user_atomic_install(self):
        payload, manifest = pack.stage(self.source, self.root / 'stage')
        out = self.root / 'windows'; out.mkdir()
        recipe = pack.windows_installer(payload, manifest, out, compile_installer=False)
        content = recipe.read_text(encoding='utf-8-sig')
        self.assertIn('PrivilegesRequired=lowest', content)
        self.assertIn('RenameFile(Stage, Target)', content)
        self.assertIn('Uninstallable=no', content)  # removal belongs to the main app's Settings
        self.assertNotIn('@ID@', content)

    @unittest.skipUnless(os.environ.get('ECUSIM_TEST_NATIVE_INSTALLERS') == '1', 'native installer builds are opt-in')
    def test_native_installer_build(self):
        payload, manifest = pack.stage(self.source, self.root / 'stage')
        out = self.root / 'native'; out.mkdir()
        if sys.platform == 'darwin':
            result = pack.macos_installer(payload, manifest, out)
        elif os.name == 'nt':
            result = pack.windows_installer(payload, manifest, out)
            env = dict(os.environ, ECUSIM_ADDONS_DIR=str(self.root / 'native installed'))
            subprocess.run([str(result), '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'], env=env, check=True)
            self.assertTrue((Path(env['ECUSIM_ADDONS_DIR']) / 'test-bike/addon.json').is_file())
        else:
            result = pack.portable_installer(payload, manifest, out / 'installer.run')
        self.assertTrue(result.is_file())


if __name__ == '__main__':
    unittest.main()
