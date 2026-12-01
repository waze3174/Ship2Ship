"""Unit tests for the generator bundled in the apworld: packing, system selection, extraction into the cache, the
override, and the staging helpers CI uses. No Archipelago, no comborando: the "executables" are small stand-in files.

  python -I scripts/ap/test_bundle.py
"""
import io
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
WORLD = ROOT / "apworld" / "ship2ship"
SCRIPTS = pathlib.Path(__file__).resolve().parent

sys.path.insert(0, str(SCRIPTS))
from world_modules import load_module, load_world_package  # noqa: E402

load_world_package()
from ship2ship import bundle  # noqa: E402

pack_apworld = load_module("pack_apworld", SCRIPTS / "pack_apworld.py")
pack_release_apworld = load_module("pack_release_apworld", SCRIPTS / "pack_release_apworld.py")
stage_generator = load_module("stage_generator", SCRIPTS / "stage_generator.py")

WINDOWS_FILES = {"comborando.exe": b"MZ exe", "soh.dll": b"soh" * 1000, "2ship.dll": b"2ship" * 1000,
                 "libultraship.dll": b"lus" * 1000, "comboui.dll": b"ui"}
LINUX_FILES = {"comborando": b"\x7fELF exe", "libsoh.so": b"soh" * 1000, "libSDL2-2.0.so.0": b"sdl"}


def write_files(folder, files):
    folder.mkdir(parents=True, exist_ok=True)
    for name, content in files.items():
        (folder / name).write_bytes(content)
    return folder


def in_memory(apworld):
    """The apworld's world folder as a Traversable over a copy in memory, so no file stays open."""
    return zipfile.Path(zipfile.ZipFile(io.BytesIO(apworld.read_bytes())), "ship2ship/")


def packed(directory, sets, name="ship2ship.apworld"):
    """An apworld holding the given {system: {file: bytes}} generators, and its world folder as a Traversable."""
    generators = {system: write_files(directory / f"src-{system}", files) for system, files in sets.items()}
    out = pack_apworld.pack(WORLD, directory / name, generators)
    return out, in_memory(out)


class SystemNameTest(unittest.TestCase):
    def test_the_platform_and_machine_become_the_bin_folder_names(self):
        cases = {("win32", "AMD64"): "windows-x86_64", ("linux", "x86_64"): "linux-x86_64",
                 ("darwin", "arm64"): "macos-arm64", ("linux", "aarch64"): "linux-arm64",
                 ("darwin", "x86_64"): "macos-x86_64", ("freebsd14", "amd64"): "freebsd-x86_64"}
        for (platform_name, machine), expected in cases.items():
            self.assertEqual(bundle.current_system(platform_name, machine), expected)

    def test_the_three_shipped_systems_have_an_executable_name(self):
        self.assertEqual(set(bundle.SYSTEMS), set(bundle.EXECUTABLE_NAMES))


class PackingTest(unittest.TestCase):
    def test_a_set_is_packed_with_hashes_and_without_the_ui_library(self):
        with tempfile.TemporaryDirectory() as folder:
            out, root = packed(pathlib.Path(folder), {bundle.WINDOWS_X64: WINDOWS_FILES})
            with zipfile.ZipFile(out) as archive:
                names = set(archive.namelist())
            prefix = "ship2ship/bin/windows-x86_64/"
            self.assertIn(prefix + "comborando.exe", names)
            self.assertIn(prefix + "generator.json", names)
            self.assertNotIn(prefix + "comboui.dll", names)
            manifest = bundle.read_manifest(root, bundle.WINDOWS_X64)
            self.assertEqual(manifest["executable"], "comborando.exe")
            self.assertEqual(sorted(manifest["files"]), ["2ship.dll", "comborando.exe", "libultraship.dll", "soh.dll"])
            entry = manifest["files"]["soh.dll"]
            self.assertEqual((entry["size"], len(entry["sha256"])), (3000, 64))
            self.assertEqual(manifest["version"], json.loads((WORLD / "archipelago.json").read_text())["world_version"])

    def test_the_same_inputs_give_the_same_bytes(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = pathlib.Path(folder)
            first, _ = packed(directory, {bundle.LINUX_X64: LINUX_FILES}, "one.apworld")
            second, _ = packed(directory, {bundle.LINUX_X64: LINUX_FILES}, "two.apworld")
            self.assertEqual(first.read_bytes(), second.read_bytes())

    def test_a_bad_folder_is_refused_with_the_reason(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = pathlib.Path(folder)
            no_executable = write_files(directory / "a", {"soh.dll": b"x"})
            nested = write_files(directory / "b", WINDOWS_FILES)
            (nested / "inner").mkdir()
            cases = ((bundle.WINDOWS_X64, no_executable, "no comborando.exe"), (bundle.WINDOWS_X64, nested, "flat"),
                     ("plan9-mips", no_executable, "unknown system"), (bundle.WINDOWS_X64, directory / "none", "not a folder"))
            for system, source, message in cases:
                with self.assertRaisesRegex(SystemExit, message):
                    pack_apworld.generator_files(system, source)

    def test_the_world_alone_has_no_generator(self):
        with tempfile.TemporaryDirectory() as folder:
            out = pack_apworld.pack(WORLD, pathlib.Path(folder) / "ship2ship.apworld")
            self.assertEqual(bundle.bundled_systems(in_memory(out)), [])

    def test_bin_arguments_are_parsed_and_checked(self):
        self.assertEqual(pack_apworld.parse_generators(["linux-x86_64=a/b"]), {"linux-x86_64": pathlib.Path("a/b")})
        for bad in (["linux-x86_64"], ["linux-x86_64="], ["linux-x86_64=a", "linux-x86_64=b"]):
            with self.assertRaises(SystemExit):
                pack_apworld.parse_generators(bad)


class ResolveTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.directory = pathlib.Path(self.temp.name)
        self.cache = str(self.directory / "cache")
        _, self.root = packed(self.directory, {bundle.WINDOWS_X64: WINDOWS_FILES, bundle.LINUX_X64: LINUX_FILES})

    def tearDown(self):
        self.temp.cleanup()

    def resolve(self, configured="", system=bundle.WINDOWS_X64, environment=None, unset=""):
        return bundle.resolve_generator(configured, self.root, self.cache, system, environment or {}, unset)

    def test_an_unset_path_uses_the_bundled_set_for_this_system(self):
        launch = self.resolve()
        self.assertTrue(launch.bundled)
        self.assertEqual(os.path.basename(launch.executable), "comborando.exe")
        self.assertEqual(launch.directory, os.path.dirname(launch.executable))
        self.assertEqual(sorted(os.listdir(launch.directory)),
                         ["2ship.dll", "comborando.exe", "libultraship.dll", "soh.dll"])
        self.assertEqual(os.path.basename(launch.directory), bundle.WINDOWS_X64)
        self.assertEqual(os.path.dirname(os.path.dirname(launch.directory)), self.cache)

    def test_what_archipelago_resolves_an_empty_path_to_counts_as_unset(self):
        for unset in (str(self.directory), str(self.directory / ".exe")):
            self.assertTrue(self.resolve(configured=unset, unset=unset).bundled, unset)
        self.assertTrue(self.resolve(configured=str(self.directory / ".." / self.directory.name), unset=str(self.directory)).bundled)

    def test_a_folder_that_is_not_the_unset_value_is_a_mistake_not_unset(self):
        with self.assertRaisesRegex(bundle.GeneratorUnavailable, "not a file"):
            self.resolve(configured=str(self.directory), unset=str(self.directory / ".exe"))

    def test_a_path_in_host_yaml_wins_over_the_bundle(self):
        own = write_files(self.directory / "own", {"comborando.exe": b"mine"})
        launch = self.resolve(configured=str(own / "comborando.exe"))
        self.assertFalse(launch.bundled)
        self.assertEqual((launch.executable, launch.directory), (str(own / "comborando.exe"), str(own)))
        self.assertFalse(os.path.exists(self.cache), "nothing is extracted when the override is used")

    def test_a_path_that_is_not_a_file_is_an_error_naming_the_path(self):
        with self.assertRaisesRegex(bundle.GeneratorUnavailable, "typo.exe.*not a file"):
            self.resolve(configured=str(self.directory / "typo.exe"))

    def test_a_system_without_a_set_says_which_and_names_the_override(self):
        with self.assertRaises(bundle.GeneratorUnavailable) as caught:
            self.resolve(system="macos-arm64")
        message = str(caught.exception)
        self.assertIn("macos-arm64", message)
        self.assertIn("comborando_path", message)
        self.assertIn("windows-x86_64", message)

    def test_an_override_still_works_on_a_system_without_a_set(self):
        own = write_files(self.directory / "mac", {"comborando": b"mine"})
        self.assertFalse(self.resolve(configured=str(own / "comborando"), system="macos-arm64").bundled)

    def test_an_apworld_packed_without_generators_says_so(self):
        out = pack_apworld.pack(WORLD, self.directory / "bare.apworld")
        with self.assertRaisesRegex(bundle.GeneratorUnavailable, "without generator files"):
            bundle.resolve_generator("", in_memory(out), self.cache, bundle.LINUX_X64, {})

    def test_linux_gets_its_folder_on_the_library_path_and_the_others_inherit(self):
        linux = self.resolve(system=bundle.LINUX_X64, environment={"PATH": "/bin", "LD_LIBRARY_PATH": "/old"})
        self.assertEqual(linux.environment["LD_LIBRARY_PATH"], linux.directory + os.pathsep + "/old")
        self.assertEqual(linux.environment["PATH"], "/bin")
        self.assertEqual(self.resolve(system=bundle.LINUX_X64).environment["LD_LIBRARY_PATH"],
                         self.resolve(system=bundle.LINUX_X64).directory)
        self.assertIsNone(self.resolve().environment)


class ExtractionTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.directory = pathlib.Path(self.temp.name)
        self.cache = str(self.directory / "cache")
        self.out, self.root = packed(self.directory, {bundle.LINUX_X64: LINUX_FILES})

    def tearDown(self):
        self.temp.cleanup()

    def extract(self):
        return bundle.extract_cached(self.root, bundle.LINUX_X64, self.cache)

    def test_the_cache_folder_carries_the_version_and_the_set_hash(self):
        folder = pathlib.Path(self.extract())
        manifest = bundle.read_manifest(self.root, bundle.LINUX_X64)
        self.assertEqual(folder.parent.name, f"{manifest['version']}-{bundle.set_digest(manifest)[:16]}")

    @unittest.skipIf(os.name == "nt", "Windows has no executable bit")
    def test_the_executable_gets_its_bit_and_the_libraries_do_not(self):
        folder = pathlib.Path(self.extract())
        self.assertTrue(os.access(folder / "comborando", os.X_OK))
        self.assertFalse(os.access(folder / "libsoh.so", os.X_OK))

    def test_a_set_that_is_already_there_is_reused_not_extracted_again(self):
        folder = pathlib.Path(self.extract())
        marker = folder / "comborando"
        before = marker.stat().st_mtime_ns
        self.assertEqual(self.extract(), str(folder))
        self.assertEqual(marker.stat().st_mtime_ns, before)

    def test_a_damaged_cached_file_is_replaced(self):
        folder = pathlib.Path(self.extract())
        (folder / "libsoh.so").write_bytes(b"truncated")
        self.assertEqual(self.extract(), str(folder))
        self.assertEqual((folder / "libsoh.so").read_bytes(), LINUX_FILES["libsoh.so"])

    def test_a_missing_cached_file_is_replaced(self):
        folder = pathlib.Path(self.extract())
        os.remove(folder / "libSDL2-2.0.so.0")
        self.extract()
        self.assertTrue((folder / "libSDL2-2.0.so.0").is_file())

    def test_a_file_that_differs_from_its_recorded_hash_in_the_apworld_is_refused(self):
        damaged = self.directory / "damaged.apworld"
        with zipfile.ZipFile(self.out) as source, zipfile.ZipFile(damaged, "w") as target:
            for info in source.infolist():
                data = source.read(info)
                target.writestr(info, b"tampered!" if info.filename.endswith("libsoh.so") else data)
        with self.assertRaisesRegex(bundle.GeneratorUnavailable, "damaged"):
            bundle.extract_cached(in_memory(damaged), bundle.LINUX_X64, self.cache)
        leftovers = [name for _, _, names in os.walk(self.cache) for name in names]
        self.assertEqual(leftovers, [], "a failed extraction leaves nothing behind")

    def test_a_new_set_gets_its_own_folder_and_leaves_the_old_one(self):
        first = pathlib.Path(self.extract())
        changed = {**LINUX_FILES, "libsoh.so": b"new"}
        _, root = packed(self.directory / "second", {bundle.LINUX_X64: changed}, "second.apworld")
        second = pathlib.Path(bundle.extract_cached(root, bundle.LINUX_X64, self.cache))
        self.assertNotEqual(first.parent, second.parent)
        self.assertTrue((first / "comborando").is_file())

    def test_threads_extracting_at_once_end_with_one_valid_folder(self):
        results, errors = [], []
        barrier = threading.Barrier(8)

        def worker():
            try:
                barrier.wait()
                results.append(self.extract())
            except Exception as error:  # noqa: BLE001 - reported below
                errors.append(error)

        threads = [threading.Thread(target=worker) for _ in range(8)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(errors, [])
        self.assertEqual(len(set(results)), 1)
        self.assertTrue(bundle.verify_folder(results[0], bundle.read_manifest(self.root, bundle.LINUX_X64)))
        self.assertEqual([name for name in os.listdir(pathlib.Path(results[0]).parent) if ".partial-" in name], [])

    def test_processes_extracting_at_once_end_with_one_valid_folder(self):
        command = [sys.executable, "-I", "-c",
                   "import sys; sys.path.insert(0, %r)\n" % str(SCRIPTS) +
                   "import zipfile\n"
                   "from world_modules import load_world_package\n"
                   "load_world_package()\n"
                   "from ship2ship import bundle\n"
                   "print(bundle.extract_cached(zipfile.Path(sys.argv[1], 'ship2ship/'), 'linux-x86_64', sys.argv[2]))\n",
                   str(self.out), self.cache]
        processes = [subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                     for _ in range(4)]
        outputs = [process.communicate() for process in processes]
        for process, (_, error) in zip(processes, outputs):
            self.assertEqual(process.returncode, 0, error)
        self.assertEqual(len({out.strip() for out, _ in outputs}), 1)
        self.assertTrue(bundle.verify_folder(outputs[0][0].strip(), bundle.read_manifest(self.root, bundle.LINUX_X64)))


class ZipImportTest(unittest.TestCase):
    def test_a_zip_imported_world_finds_its_own_bin_folder(self):
        """Archipelago imports worlds straight from the zip; `world_resources()` has to read members, not paths."""
        with tempfile.TemporaryDirectory() as folder:
            directory = pathlib.Path(folder)
            archive = directory / "world.apworld"
            generator = write_files(directory / "gen", LINUX_FILES)
            manifest = pack_apworld.generator_manifest(bundle.LINUX_X64, pack_apworld.generator_files(
                bundle.LINUX_X64, generator), "9.9.9")
            with zipfile.ZipFile(archive, "w") as target:
                target.writestr("ship2ship/__init__.py", "")
                target.write(WORLD / "bundle.py", "ship2ship/bundle.py")
                target.writestr("ship2ship/bin/linux-x86_64/generator.json", json.dumps(manifest))
                for name, content in LINUX_FILES.items():
                    target.writestr(f"ship2ship/bin/linux-x86_64/{name}", content)
            code = ("import sys\nsys.path.insert(0, sys.argv[1])\n"
                    "from ship2ship import bundle\n"
                    "root = bundle.world_resources()\n"
                    "print(bundle.bundled_systems(root))\n"
                    "print(bundle.extract_cached(root, 'linux-x86_64', sys.argv[2]))\n")
            result = subprocess.run([sys.executable, "-I", "-c", code, str(archive), str(directory / "cache")],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            systems, extracted = result.stdout.splitlines()
            self.assertEqual(systems, "['linux-x86_64']")
            self.assertEqual((pathlib.Path(extracted) / "libsoh.so").read_bytes(), LINUX_FILES["libsoh.so"])


def macho(references, filetype=6, cpu=0x0100000C):
    """A thin arm64 Mach-O whose only load commands are LC_LOAD_DYLIB for `references`."""
    commands = b""
    for name in references:
        raw = name.encode() + b"\0"
        raw += b"\0" * (-len(raw) % 8)
        size = 24 + len(raw)
        commands += struct.pack("<6I", 0xC, size, 24, 2, 0, 0) + raw
    return struct.pack("<8I", 0xFEEDFACF, cpu, 0, filetype, len(references), len(commands), 0, 0) + commands


class StageGeneratorTest(unittest.TestCase):
    def test_load_commands_are_read_from_thin_and_fat_files(self):
        names = ["/usr/lib/libc++.1.dylib", "@executable_path/libultraship.dylib"]
        thin = macho(names)
        self.assertEqual(stage_generator.dylib_references(io.BytesIO(thin)), names)
        fat = struct.pack(">2I", 0xCAFEBABE, 2) + struct.pack(">5I", 0x01000007, 3, 80, len(thin), 4) \
            + struct.pack(">5I", 0x0100000C, 0, 80 + 8, len(thin), 4)
        fat = fat.ljust(88, b"\0") + thin
        self.assertEqual(stage_generator.dylib_references(io.BytesIO(fat)), names)

    def test_a_file_that_is_not_a_macho_is_refused(self):
        with self.assertRaises(ValueError):
            stage_generator.dylib_references(io.BytesIO(b"\x7fELF" + b"\0" * 60))

    def test_references_outside_the_set_are_refused_and_system_libraries_are_not_part_of_it(self):
        self.assertIsNone(stage_generator.set_reference_name("/usr/lib/libSystem.B.dylib"))
        self.assertIsNone(stage_generator.set_reference_name("/System/Library/Frameworks/Foundation.framework/F"))
        self.assertEqual(stage_generator.set_reference_name("@executable_path/libsoh.dylib"), "libsoh.dylib")
        self.assertEqual(stage_generator.set_reference_name("@rpath/libfmt.12.dylib"), "libfmt.12.dylib")
        with self.assertRaisesRegex(SystemExit, "/opt/homebrew"):
            stage_generator.set_reference_name("/opt/homebrew/lib/libfmt.dylib")

    def test_the_macos_set_is_what_the_roots_reach_and_nothing_more(self):
        with tempfile.TemporaryDirectory() as folder:
            app = pathlib.Path(folder) / "MacOS"
            files = {"libsoh.dylib": macho(["@executable_path/libultraship.dylib", "/usr/lib/libc++.1.dylib"]),
                     "lib2ship.dylib": macho(["@executable_path/libultraship.dylib"]),
                     "libultraship.dylib": macho(["@executable_path/libfmt.12.dylib"]),
                     "libfmt.12.dylib": macho([]), "comboui.dylib": macho(["@executable_path/libultraship.dylib"]),
                     "libunrelated.dylib": macho([]), "Ship2Ship": macho(["@executable_path/libunrelated.dylib"])}
            for name, content in files.items():
                (write_files(app, {}) / name).write_bytes(content)
            comborando = pathlib.Path(folder) / "comborando"
            comborando.write_bytes(macho(["/usr/lib/libc++.1.dylib"]))
            staged = stage_generator.stage_macos(app, comborando, pathlib.Path(folder) / "out")
            self.assertEqual(sorted(path.name for path in staged.iterdir()),
                             ["comborando", "lib2ship.dylib", "libfmt.12.dylib", "libsoh.dylib", "libultraship.dylib"])

    def test_a_dylib_that_loads_a_file_missing_from_the_set_fails_the_check(self):
        with tempfile.TemporaryDirectory() as folder:
            staged = write_files(pathlib.Path(folder), {"comborando": macho([]),
                                                        "libsoh.dylib": macho(["@executable_path/libgone.dylib"])})
            with self.assertRaisesRegex(SystemExit, "libsoh.dylib loads libgone.dylib"):
                stage_generator.check_macos(staged)

    def test_ldd_output_gives_needed_names_and_paths_and_fails_on_a_missing_library(self):
        output = ("\tlinux-vdso.so.1 (0x00007ffd)\n\tlibSDL2-2.0.so.0 => /lib/x86_64-linux-gnu/libSDL2-2.0.so.0 (0x00007f1)\n"
                  "\tlibc.so.6 => /lib/x86_64-linux-gnu/libc.so.6 (0x00007f2)\n\t/lib64/ld-linux-x86-64.so.2 (0x00007f3)\n")
        self.assertEqual(stage_generator.parse_ldd(output), [
            ("libSDL2-2.0.so.0", "/lib/x86_64-linux-gnu/libSDL2-2.0.so.0"), ("libc.so.6", "/lib/x86_64-linux-gnu/libc.so.6")])
        with self.assertRaisesRegex(SystemExit, "libgone.so.1"):
            stage_generator.parse_ldd("\tlibgone.so.1 => not found\n")


class ReleasePackingTest(unittest.TestCase):
    def artifacts(self, directory, systems):
        sets = {bundle.WINDOWS_X64: WINDOWS_FILES, bundle.LINUX_X64: LINUX_FILES,
                bundle.MACOS_ARM64: {"comborando": b"mach-o", "libsoh.dylib": b"dylib"}}
        for system in systems:
            with zipfile.ZipFile(directory / pack_release_apworld.ARTIFACT_ZIPS[system], "w") as archive:
                for name, content in sets[system].items():
                    archive.writestr(name, content)
        return directory

    def test_a_release_holds_every_system_and_a_missing_artifact_is_an_error(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = pathlib.Path(folder)
            self.artifacts(directory, [bundle.WINDOWS_X64, bundle.LINUX_X64])
            with tempfile.TemporaryDirectory() as scratch:
                with self.assertRaisesRegex(SystemExit, "macos-arm64.*--skip macos-arm64"):
                    pack_release_apworld.extract_generators(directory, set(), pathlib.Path(scratch))
            self.artifacts(directory, [bundle.MACOS_ARM64])
            with tempfile.TemporaryDirectory() as scratch:
                generators = pack_release_apworld.extract_generators(directory, set(), pathlib.Path(scratch))
                out = pack_apworld.pack(WORLD, directory / "release.apworld", generators)
            root = in_memory(out)
            self.assertEqual(bundle.bundled_systems(root), sorted(bundle.SYSTEMS))
            self.assertEqual(sorted(pack_release_apworld.compressed_sizes(out)), ["linux-x86_64", "macos-arm64",
                                                                                  "windows-x86_64", "world"])

    def test_a_skipped_system_is_left_out_on_purpose(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = self.artifacts(pathlib.Path(folder), [bundle.WINDOWS_X64, bundle.LINUX_X64])
            with tempfile.TemporaryDirectory() as scratch:
                generators = pack_release_apworld.extract_generators(directory, {bundle.MACOS_ARM64}, pathlib.Path(scratch))
            self.assertEqual(sorted(generators), [bundle.LINUX_X64, bundle.WINDOWS_X64])


if __name__ == "__main__":
    unittest.main(verbosity=2)
