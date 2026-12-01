"""The generator files the apworld carries, and how generation finds a comborando to run.

`ship2ship/bin/<system>/` inside the apworld holds the minimum `comborando` needs at run time on that system: the
executable and the game libraries it loads, never a ROM or game data. The first generation on a machine extracts the set
into a per-version cache folder, checks every file against the hashes the packer wrote into `generator.json`, and runs
comborando from there. A `comborando_path` set in host.yaml wins over the bundled set, and is the way to generate on a
system that has none.
"""
import hashlib
import importlib.resources
import json
import os
import platform
import shutil
import stat
import sys
import uuid
from dataclasses import dataclass
from typing import Any, Dict, Mapping, Optional

BIN_FOLDER = "bin"
MANIFEST_NAME = "generator.json"
HASH_CHUNK_BYTES = 1 << 20
DIGEST_CHARS = 16
LIBRARY_PATH_VARIABLE = "LD_LIBRARY_PATH"
EXECUTABLE_MODE = stat.S_IRWXU | stat.S_IRGRP | stat.S_IXGRP | stat.S_IROTH | stat.S_IXOTH

WINDOWS_X64 = "windows-x86_64"
LINUX_X64 = "linux-x86_64"
MACOS_ARM64 = "macos-arm64"
SYSTEMS = (WINDOWS_X64, LINUX_X64, MACOS_ARM64)
EXECUTABLE_NAMES = {WINDOWS_X64: "comborando.exe", LINUX_X64: "comborando", MACOS_ARM64: "comborando"}

# comborando loads soh, 2ship and libultraship (and what those link). The in-game UI library is the launcher's alone.
UNUSED_MODULE_PREFIX = "comboui"

_MACHINE_NAMES = {"amd64": "x86_64", "x86_64": "x86_64", "x64": "x86_64", "arm64": "arm64", "aarch64": "arm64"}
_PLATFORM_NAMES = {"win32": "windows", "linux": "linux", "darwin": "macos"}


class GeneratorUnavailable(FileNotFoundError):
    """No comborando to run. A FileNotFoundError, as a missing comborando_path always was."""


@dataclass(frozen=True)
class GeneratorLaunch:
    """What to start: the executable, the folder to run it in and the environment to give it (None: inherit)."""
    executable: str
    directory: str
    environment: Optional[Mapping[str, str]]
    bundled: bool


def current_system(platform_name: str = "", machine: str = "") -> str:
    """The name of this system as the bin/ folders use it, such as `windows-x86_64`. Unknown systems keep their
    raw names, which is what the error message then shows."""
    platform_name = platform_name or sys.platform
    machine = machine or platform.machine()
    system = _PLATFORM_NAMES.get(platform_name, platform_name.rstrip("0123456789"))
    return f"{system}-{_MACHINE_NAMES.get(machine.lower(), machine.lower())}"


def is_unused_module(name: str) -> bool:
    return name.lower().startswith(UNUSED_MODULE_PREFIX)


def file_sha256(path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(HASH_CHUNK_BYTES), b""):
            digest.update(chunk)
    return digest.hexdigest()


def files_of(manifest: Mapping[str, Any]) -> Dict[str, Dict[str, Any]]:
    return manifest["files"]


def set_digest(manifest: Mapping[str, Any]) -> str:
    """One hash for the whole set, from the file names and their hashes, so a changed file means a new cache folder."""
    digest = hashlib.sha256()
    for name, entry in sorted(files_of(manifest).items()):
        digest.update(f"{name}\0{entry['sha256']}\n".encode("utf-8"))
    return digest.hexdigest()


def make_manifest(system: str, version: str, hashes: Mapping[str, Mapping[str, Any]]) -> Dict[str, Any]:
    """The `generator.json` for a set. `hashes` maps each file name to {"sha256", "size"}."""
    executable = EXECUTABLE_NAMES[system]
    if executable not in hashes:
        raise ValueError(f"the {system} set has no {executable}")
    return {"system": system, "version": version, "executable": executable,
            "files": {name: dict(entry) for name, entry in sorted(hashes.items())}}


def bundled_systems(world_root) -> list:
    """The systems this apworld carries a set for. `world_root` is a Traversable: the package folder or the zip's."""
    bin_root = world_root / BIN_FOLDER
    if not bin_root.is_dir():
        return []
    return sorted(entry.name for entry in bin_root.iterdir()
                  if entry.is_dir() and (entry / MANIFEST_NAME).is_file())


def read_manifest(world_root, system: str) -> Dict[str, Any]:
    return json.loads((world_root / BIN_FOLDER / system / MANIFEST_NAME).read_text(encoding="utf-8"))


def verify_folder(folder: str, manifest: Mapping[str, Any]) -> bool:
    """Whether `folder` holds every file of the set, byte for byte."""
    for name, entry in files_of(manifest).items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path) or os.path.getsize(path) != entry["size"] or file_sha256(path) != entry["sha256"]:
            return False
    return True


def _extract_set(world_root, system: str, manifest: Mapping[str, Any], destination: str) -> None:
    """Copies the set into `destination`, checking each file against its hash as it is written."""
    os.makedirs(destination)
    source_root = world_root / BIN_FOLDER / system
    for name, entry in files_of(manifest).items():
        target = os.path.join(destination, name)
        digest = hashlib.sha256()
        with (source_root / name).open("rb") as source, open(target, "wb") as sink:
            for chunk in iter(lambda: source.read(HASH_CHUNK_BYTES), b""):
                digest.update(chunk)
                sink.write(chunk)
        if digest.hexdigest() != entry["sha256"]:
            raise GeneratorUnavailable(f"{name} in the apworld does not match its recorded hash. "
                                       "The apworld file is damaged: download it again")
    os.chmod(os.path.join(destination, manifest["executable"]), EXECUTABLE_MODE)


def extract_cached(world_root, system: str, cache_root: str) -> str:
    """The folder holding the set for `system`, extracted on first use and checked on every use.

    The folder is `<cache_root>/<version>-<digest>/<system>`. A set is extracted into a temporary sibling and renamed
    into place, so a generation that starts while another is extracting never sees half a set, and two extractions
    at once end with one folder."""
    manifest = read_manifest(world_root, system)
    version_folder = os.path.join(cache_root, f"{manifest['version']}-{set_digest(manifest)[:DIGEST_CHARS]}")
    final = os.path.join(version_folder, system)
    if verify_folder(final, manifest):
        return final
    os.makedirs(version_folder, exist_ok=True)
    temporary = os.path.join(version_folder, f"{system}.partial-{os.getpid()}-{uuid.uuid4().hex[:8]}")
    try:
        _extract_set(world_root, system, manifest, temporary)
        if os.path.exists(final) and not verify_folder(final, manifest):
            shutil.rmtree(final)
        try:
            os.rename(temporary, final)
        except OSError:
            if not verify_folder(final, manifest):
                raise
    finally:
        shutil.rmtree(temporary, ignore_errors=True)
    return final


def launch_environment(system: str, folder: str, inherited: Mapping[str, str]) -> Optional[Dict[str, str]]:
    """Linux finds the set's libraries (the game libraries and what they link) through LD_LIBRARY_PATH: the .so files
    carry the runner's build folder as their search path. Windows searches the executable's folder and macOS names
    the set's folder in the images themselves, so those two inherit the environment."""
    if system != LINUX_X64:
        return None
    existing = inherited.get(LIBRARY_PATH_VARIABLE, "")
    return {**inherited, LIBRARY_PATH_VARIABLE: folder + (os.pathsep + existing if existing else "")}


def no_generator_message(system: str, available) -> str:
    where = (f"This apworld carries a generator for {', '.join(available)}, not for {system}."
             if available else f"This apworld was packed without generator files, so it has none for {system}.")
    return (f"{where} Set ship2ship_options: comborando_path in host.yaml to the comborando executable of a "
            "Ship2Ship install (a Windows, Linux or macOS build) to generate here.")


def is_configured(path: str, unset_path: str) -> bool:
    """Whether host.yaml names a comborando. Archipelago resolves an empty path to a place of its own (a folder, or
    `<folder>/.exe` on Windows), which the caller passes as `unset_path`; that and the empty string mean unset."""
    if not path:
        return False
    return not unset_path or os.path.normcase(os.path.abspath(path)) != os.path.normcase(os.path.abspath(unset_path))


def resolve_generator(configured_path: str, world_root, cache_root: str, system: str = "",
                      inherited_environment: Optional[Mapping[str, str]] = None,
                      unset_path: str = "") -> GeneratorLaunch:
    """The comborando to run. A path set in host.yaml wins; without one, the set bundled for this system."""
    if is_configured(configured_path, unset_path):
        if not os.path.isfile(configured_path):
            raise GeneratorUnavailable(f"ship2ship_options: comborando_path in host.yaml points at '{configured_path}', "
                                       "which is not a file. Fix the path, or remove it to use the generator "
                                       "bundled in the apworld.")
        executable = os.path.abspath(configured_path)
        return GeneratorLaunch(executable, os.path.dirname(executable), None, bundled=False)
    system = system or current_system()
    available = bundled_systems(world_root)
    if system not in available:
        raise GeneratorUnavailable(no_generator_message(system, available))
    folder = extract_cached(world_root, system, cache_root)
    environment = launch_environment(system, folder, os.environ if inherited_environment is None
                                     else inherited_environment)
    return GeneratorLaunch(os.path.join(folder, EXECUTABLE_NAMES[system]), folder, environment, bundled=True)


def world_resources():
    """The apworld's own folder as a Traversable, whether it is a zip on the path or a plain folder."""
    return importlib.resources.files(__package__)
