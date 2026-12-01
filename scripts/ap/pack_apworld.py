"""Pack apworld/ship2ship into ship2ship.apworld, laid out like Archipelago's "Build APWorlds" component writes it.

The zip holds one folder, ship2ship/, named like the zip. Its archipelago.json is the world's manifest plus the two
container fields Archipelago's loader reads (version and compatible_version, APWorldContainer in worlds/Files.py).

  pack_apworld.py --out build/ship2ship.apworld
        the world alone: it generates only with a comborando_path set in host.yaml (what the unit tests pack)
  pack_apworld.py --out build/ship2ship.apworld --bin linux-x86_64=<folder> [--bin windows-x86_64=<folder> ...]
        with the generator for each named system, so generating needs nothing but the apworld

A generator folder holds comborando and the game libraries it loads, flat. The in-game UI library (comboui) is left
out. Systems: windows-x86_64, linux-x86_64, macos-arm64. The zip is byte-for-byte the same for the same inputs.
"""
import argparse
import json
import pathlib
import shutil
import sys
import zipfile

SCRIPTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))
from world_modules import load_module  # noqa: E402

WORLD_FOLDER = SCRIPTS.parent.parent / "apworld" / "ship2ship"
bundle = load_module("ship2ship_bundle", WORLD_FOLDER / "bundle.py")

MANIFEST = "archipelago.json"
CONTAINER_VERSION = 7
SKIPPED_FOLDERS = {"__pycache__"}
SKIPPED_SUFFIXES = {".pyc"}
FIXED_TIMESTAMP = (1980, 1, 1, 0, 0, 0)
COMPRESSION_LEVEL = 9
FILE_MODE = 0o644 << 16


def world_files(folder):
    for path in sorted(folder.rglob("*")):
        relative = path.relative_to(folder)
        if path.is_file() and not SKIPPED_FOLDERS & set(relative.parts) and path.suffix not in SKIPPED_SUFFIXES:
            yield path, relative


def manifest_for(folder):
    manifest = json.loads((folder / MANIFEST).read_text(encoding="utf-8"))
    manifest.update({"version": CONTAINER_VERSION, "compatible_version": CONTAINER_VERSION})
    return manifest


def generator_files(system, folder):
    """The files of a system's generator folder, sorted, without the in-game UI library."""
    if system not in bundle.SYSTEMS:
        raise SystemExit(f"unknown system '{system}'; the systems are {', '.join(bundle.SYSTEMS)}")
    if not folder.is_dir():
        raise SystemExit(f"{system}: '{folder}' is not a folder")
    nested = [path.name for path in folder.iterdir() if path.is_dir()]
    if nested:
        raise SystemExit(f"{system}: the generator folder must be flat, but '{folder}' holds folders: {nested}")
    files = sorted(path for path in folder.iterdir() if path.is_file() and not bundle.is_unused_module(path.name))
    if bundle.EXECUTABLE_NAMES[system] not in {path.name for path in files}:
        raise SystemExit(f"{system}: '{folder}' has no {bundle.EXECUTABLE_NAMES[system]}")
    return files


def generator_manifest(system, files, world_version):
    return bundle.make_manifest(system, world_version, {
        path.name: {"sha256": bundle.file_sha256(path), "size": path.stat().st_size} for path in files})


def write_member(archive, name, source):
    """One file, with a fixed time and mode so the same inputs always make the same zip."""
    info = zipfile.ZipInfo(name, FIXED_TIMESTAMP)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = FILE_MODE
    with archive.open(info, "w") as target:
        if isinstance(source, bytes):
            target.write(source)
        else:
            with open(source, "rb") as stream:
                shutil.copyfileobj(stream, target)


def pack(folder, out, generators=None):
    """Writes the apworld. `generators` maps a system name to the folder holding its comborando set."""
    manifest = manifest_for(folder)
    root = folder.name
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=COMPRESSION_LEVEL) as archive:
        for path, relative in world_files(folder):
            if relative.as_posix() != MANIFEST:
                write_member(archive, f"{root}/{relative.as_posix()}", path)
        write_member(archive, f"{root}/{MANIFEST}", json.dumps(manifest).encode("utf-8"))
        for system, generator_folder in sorted((generators or {}).items()):
            files = generator_files(system, generator_folder)
            prefix = f"{root}/{bundle.BIN_FOLDER}/{system}"
            generator = generator_manifest(system, files, manifest["world_version"])
            write_member(archive, f"{prefix}/{bundle.MANIFEST_NAME}", json.dumps(generator, indent=1).encode("utf-8"))
            for path in files:
                write_member(archive, f"{prefix}/{path.name}", path)
    return out


def parse_generators(specs):
    generators = {}
    for spec in specs:
        system, separator, folder = spec.partition("=")
        if not separator or not folder:
            raise SystemExit(f"--bin wants SYSTEM=FOLDER, not '{spec}'")
        if system in generators:
            raise SystemExit(f"--bin names {system} twice")
        generators[system] = pathlib.Path(folder)
    return generators


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("build") / "ship2ship.apworld")
    parser.add_argument("--bin", action="append", default=[], metavar="SYSTEM=FOLDER",
                        help="bundle the comborando set in FOLDER for SYSTEM; repeatable")
    args = parser.parse_args()
    out = pack(WORLD_FOLDER, args.out, parse_generators(args.bin))
    print(f"{out}: {out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
