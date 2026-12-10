#!/usr/bin/env python3
"""Stage the personal CU2 package using a local GLB. Never downloads or publishes assets."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model", type=Path, required=True, help="Local Honda GLB")
    parser.add_argument("--output", type=Path, default=ROOT / "build/honda-addons")
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location("package_addon", ROOT / "scripts/package-addon.py")
    pack = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pack)
    try:
        if not args.model.is_file() or not pack.valid_glb(args.model):
            raise pack.PackageError("--model must be a complete local binary glTF 2.0 file")
        with tempfile.TemporaryDirectory(prefix="ecusim-honda-") as temporary:
            source = Path(temporary) / "honda-accord-cu2"
            shutil.copytree(ROOT / "addons/honda-accord-cu2", source)
            (source / "models").mkdir()
            shutil.copyfile(args.model, source / "models/accord.glb")
            destination, _ = pack.stage(source, args.output)
        print(f"Staged verified package: {destination}")
        print(f"Set ECUSIM_ADDONS_DIR={destination.parent}")
        print("Run EcuDiagSim --vehicle honda-accord-cu2-2009")
    except (OSError, pack.PackageError) as error:
        parser.exit(1, f"Cannot prepare Honda add-on: {error}\n")


if __name__ == "__main__":
    main()
