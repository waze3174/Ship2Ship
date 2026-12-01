"""Build the release ship2ship.apworld, with the generator for every system, from the CI's downloaded artifacts.

  pack_release_apworld.py --artifacts <folder> --out <ship2ship.apworld> [--skip macos-arm64]

<folder> holds the artifact zips as `gh run download` or the Actions page leaves them:
  comborando-windows.zip     windows-x86_64: comborando.exe, soh.dll, 2ship.dll, libultraship.dll (build.yml)
  ap-generator-linux.zip     linux-x86_64: comborando, the game libraries and the libraries they link (build-linux.yml)
  ap-generator-macos.zip     macos-arm64: comborando and the dylibs it loads (build-macos.yml)

Every system must be there, or named with --skip: a release that silently lacks one would make generating on it fail.
The same artifacts always give the same apworld.
"""
import argparse
import pathlib
import sys
import tempfile
import zipfile

SCRIPTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))
import pack_apworld  # noqa: E402

ARTIFACT_ZIPS = {
    "windows-x86_64": "comborando-windows.zip",
    "linux-x86_64": "ap-generator-linux.zip",
    "macos-arm64": "ap-generator-macos.zip",
}
MEGABYTE = 1 << 20


def extract_generators(artifacts, skipped, scratch):
    """System -> the folder its artifact zip was extracted into."""
    generators = {}
    for system, zip_name in ARTIFACT_ZIPS.items():
        if system in skipped:
            continue
        archive_path = artifacts / zip_name
        if not archive_path.is_file():
            raise SystemExit(f"{system}: {archive_path} is missing (use --skip {system} to leave it out on purpose)")
        generators[system] = scratch / system
        with zipfile.ZipFile(archive_path) as archive:
            archive.extractall(generators[system])
    return generators


def compressed_sizes(apworld):
    """Compressed bytes in the apworld per bundled system, and the rest (the world itself)."""
    sizes = {}
    with zipfile.ZipFile(apworld) as archive:
        for info in archive.infolist():
            parts = info.filename.split("/")
            key = parts[2] if len(parts) > 3 and parts[1] == pack_apworld.bundle.BIN_FOLDER else "world"
            sizes[key] = sizes.get(key, 0) + info.compress_size
    return sizes


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--artifacts", type=pathlib.Path, required=True)
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("build") / "ship2ship.apworld")
    parser.add_argument("--skip", action="append", default=[], choices=sorted(ARTIFACT_ZIPS))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ship2ship-release-") as scratch:
        generators = extract_generators(args.artifacts, set(args.skip), pathlib.Path(scratch))
        out = pack_apworld.pack(pack_apworld.WORLD_FOLDER, args.out, generators)
    for key, size in sorted(compressed_sizes(out).items()):
        print(f"  {key}: {size / MEGABYTE:.1f} MB")
    print(f"{out}: {out.stat().st_size} bytes ({out.stat().st_size / MEGABYTE:.1f} MB)")


if __name__ == "__main__":
    main()
