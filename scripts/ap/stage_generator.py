"""Stage the generator set for one system: comborando, the game libraries it loads and what they link, in one flat folder.
CI runs this on Linux and macOS after the build, and uploads the folder for the release's apworld
(scripts/ap/pack_release_apworld.py). Windows needs no staging: its set is the `comborando-windows` artifact.

  stage_generator.py linux  --build-dir build-cmake/combo --out ap-generator-linux
        comborando + libsoh.so + lib2ship.so, and every library `ldd` finds for them (libultraship.so, SDL2, ...)
        except glibc, which the host provides. It then checks, with LD_LIBRARY_PATH set to the folder as the apworld
        does, that nothing but glibc is loaded from outside the folder.
  stage_generator.py macos  --app-macos <App>.app/Contents/MacOS --comborando build-cmake/combo/comborando --out ap-generator-macos
        comborando + libsoh.dylib + lib2ship.dylib and the dylibs reachable from them through their load commands, with
        symlinks resolved. Fails on a load command that names a file outside the set, other than macOS's own libraries.
  stage_generator.py check-linux <folder> | check-macos <folder>
        the same checks on a staged folder.

The in-game UI library (comboui) is not part of the set: comborando never loads it.
"""
import argparse
import os
import pathlib
import re
import shutil
import struct
import subprocess

LINUX_MODULES = ("libsoh.so", "lib2ship.so")
MACOS_ROOTS = ("libsoh.dylib", "lib2ship.dylib")
COMBORANDO = "comborando"

# glibc and the loader come from the host; everything else the game libraries link travels with them.
GLIBC_LIBRARIES = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "librt.so.1", "libresolv.so.2",
                   "libutil.so.1", "libanl.so.1", "libnsl.so.1", "libthread_db.so.1", "libcrypt.so.1"}
LDD_RESOLVED = re.compile(r"^\s*(\S+) => (\S+) \(0x[0-9a-f]+\)\s*$")
LDD_MISSING = re.compile(r"^\s*(\S+) => not found\s*$")

MACHO_MAGIC_64 = 0xFEEDFACF
FAT_MAGIC = 0xCAFEBABE
CPU_TYPE_ARM64 = 0x0100000C
MACHO_HEADER_BYTES = 32
LOAD_COMMAND_HEAD_BYTES = 8
DYLIB_COMMANDS = {0xC, 0x20, 0x80000018, 0x8000001F, 0x80000023}  # load, lazy, weak, re-export, upward
SYSTEM_PREFIXES = ("/usr/lib/", "/System/")
SET_RELATIVE_PREFIXES = ("@executable_path/", "@loader_path/", "@rpath/")


def copy_resolved(source, destination):
    shutil.copyfile(os.path.realpath(source), destination)
    shutil.copymode(os.path.realpath(source), destination)


def fresh_folder(path):
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True)
    return path


# ---- Linux ----

def parse_ldd(output):
    """(needed name, resolved path) for each library ldd names; a library ldd cannot find raises."""
    libraries = []
    for line in output.splitlines():
        missing = LDD_MISSING.match(line)
        if missing:
            raise SystemExit(f"ldd cannot find {missing.group(1)}")
        resolved = LDD_RESOLVED.match(line)
        if resolved:
            libraries.append((resolved.group(1), resolved.group(2)))
    return libraries


def ldd(path, library_path):
    result = subprocess.run(["ldd", str(path)], capture_output=True, text=True,
                            env={**os.environ, "LD_LIBRARY_PATH": str(library_path)})
    if result.returncode != 0:
        raise SystemExit(f"ldd {path} failed: {result.stderr.strip()}")
    return parse_ldd(result.stdout)


def stage_linux(build_dir, out):
    executables = [build_dir / COMBORANDO] + [build_dir / name for name in LINUX_MODULES]
    for path in executables:
        if not path.exists():
            raise SystemExit(f"{path} is missing: build comborando, soh and 2ship first")
    out = fresh_folder(out)
    for path in executables:
        copy_resolved(path, out / path.name)
    for path in executables:
        for needed, resolved in ldd(path, build_dir):
            if needed in GLIBC_LIBRARIES or (out / needed).exists():
                continue
            copy_resolved(resolved, out / needed)
    check_linux(out)
    return out


def check_linux(folder):
    """Every library of the set must load from the folder itself, glibc aside."""
    problems = []
    for path in sorted(folder.iterdir()):
        for needed, resolved in ldd(path, folder):
            if needed not in GLIBC_LIBRARIES and pathlib.Path(resolved).parent.resolve() != folder.resolve():
                problems.append(f"{path.name} loads {needed} from {resolved}, outside the set")
    if problems:
        raise SystemExit("\n".join(problems))


# ---- macOS ----

def macho_slice(stream):
    """The bytes of the arm64 Mach-O at the start of `stream` (or in its fat wrapper), header and load commands only."""
    head = stream.read(8)
    if len(head) < 8:
        raise ValueError("too short to be a Mach-O file")
    magic = struct.unpack(">I", head[:4])[0]
    base = 0
    if magic == FAT_MAGIC:
        count = struct.unpack(">I", head[4:])[0]
        for _ in range(count):
            cpu, _sub, offset, _size, _align = struct.unpack(">5I", stream.read(20))
            if cpu == CPU_TYPE_ARM64:
                base = offset
                break
        else:
            raise ValueError("no arm64 slice")
    stream.seek(base)
    header = stream.read(MACHO_HEADER_BYTES)
    magic, _cpu, _sub, _type, command_count, commands_size, _flags, _reserved = struct.unpack("<8I", header)
    if magic != MACHO_MAGIC_64:
        raise ValueError(f"not a 64-bit little-endian Mach-O (magic {magic:#x})")
    return header + stream.read(commands_size), command_count


def dylib_references(stream):
    """The library names a Mach-O's load commands ask for (LC_LOAD_DYLIB and kin), in file order."""
    data, command_count = macho_slice(stream)
    names, position = [], MACHO_HEADER_BYTES
    for _ in range(command_count):
        command, size = struct.unpack_from("<II", data, position)
        if command in DYLIB_COMMANDS:
            (name_offset,) = struct.unpack_from("<I", data, position + LOAD_COMMAND_HEAD_BYTES)
            raw = data[position + name_offset:position + size]
            names.append(raw.split(b"\0", 1)[0].decode("utf-8"))
        position += size
    return names


def set_reference_name(reference):
    """The file a reference names inside the flat set, or None for a macOS system library. Anything else raises."""
    if reference.startswith(SYSTEM_PREFIXES):
        return None
    for prefix in SET_RELATIVE_PREFIXES:
        if reference.startswith(prefix):
            return reference[len(prefix):]
    raise SystemExit(f"a load command names '{reference}', which is neither a macOS library nor inside the set")


def references_in(path):
    with open(path, "rb") as stream:
        return [name for name in map(set_reference_name, dylib_references(stream)) if name]


def macos_closure(app_macos, roots):
    """The dylib names reachable from `roots` through load commands that stay in `app_macos`."""
    wanted, pending = [], list(roots)
    while pending:
        name = pending.pop()
        if name in wanted:
            continue
        path = app_macos / name
        if not path.exists():
            raise SystemExit(f"{name} is needed but is not in {app_macos}")
        wanted.append(name)
        pending.extend(references_in(path))
    return sorted(wanted)


def stage_macos(app_macos, comborando, out):
    names = macos_closure(app_macos, MACOS_ROOTS)
    out = fresh_folder(out)
    for name in names:
        copy_resolved(app_macos / name, out / name)
    copy_resolved(comborando, out / COMBORANDO)
    check_macos(out)
    return out


def check_macos(folder):
    """Every Mach-O in the set: comborando and the dylibs it loads must find all their libraries inside the folder."""
    problems = []
    for path in sorted(folder.iterdir()):
        for name in references_in(path):
            if not (folder / name).is_file():
                problems.append(f"{path.name} loads {name}, which is not in the set")
    if problems:
        raise SystemExit("\n".join(problems))
    if not (folder / COMBORANDO).is_file():
        raise SystemExit(f"{folder} has no {COMBORANDO}")


def describe(folder):
    total = sum(path.stat().st_size for path in folder.iterdir())
    names = sorted(path.name for path in folder.iterdir())
    print(f"{folder}: {len(names)} files, {total / (1 << 20):.1f} MB")
    for name in names:
        print(f"  {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    linux = commands.add_parser("linux")
    linux.add_argument("--build-dir", type=pathlib.Path, required=True)
    linux.add_argument("--out", type=pathlib.Path, required=True)
    macos = commands.add_parser("macos")
    macos.add_argument("--app-macos", type=pathlib.Path, required=True)
    macos.add_argument("--comborando", type=pathlib.Path, required=True)
    macos.add_argument("--out", type=pathlib.Path, required=True)
    check_linux_command = commands.add_parser("check-linux")
    check_linux_command.add_argument("folder", type=pathlib.Path)
    check = commands.add_parser("check-macos")
    check.add_argument("folder", type=pathlib.Path)
    args = parser.parse_args()
    if args.command == "linux":
        describe(stage_linux(args.build_dir, args.out))
    elif args.command == "macos":
        describe(stage_macos(args.app_macos, args.comborando, args.out))
    elif args.command == "check-linux":
        check_linux(args.folder)
        print(f"{args.folder}: every library loads from the set")
    else:
        check_macos(args.folder)
        print(f"{args.folder}: every load command resolves inside the set")


if __name__ == "__main__":
    main()
