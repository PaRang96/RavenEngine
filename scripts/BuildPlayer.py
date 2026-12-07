"""Build a relocatable RavenEngine player folder for a preset and content profile.

The package goes to out/player/<platform>/<profile>/ and its symbols (PDB files on Windows, dSYM bundles on
macOS, never shipped) to out/player/<platform>/<profile>.symbols/ (docs/PlayerBuild.md, docs/ReleaseDesign.md R6)."""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import tempfile
import uuid


MARKER = "RavenPlayer.ravenlaunch"
# The marker's first line. Version 2 adds the game and the window title, version 3 the data folder;
# the host reads them. Older markers still identify a generated folder that may be replaced.
MARKER_HEADER = "raven-player 3"
MARKER_HEADERS = (b"raven-player 1\n", b"raven-player 2\n", b"raven-player 3\n")
SYMBOLS_MARKER = "RavenSymbols.ravenlaunch"
PROFILE_FIELDS = {"scenes", "assets", "game", "title", "executable", "cppRuntime", "dataFolder"}
# Where players get the Visual C++ runtime (docs/ReleaseDesign.md, C8): installed by the player, a
# store or an installer (the default, which Windows Update patches), or bundled beside the game.
CPP_RUNTIME_CHOICES = ("prerequisite", "bundled")


def name(value):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]*", value):
        raise argparse.ArgumentTypeError("Use letters, digits, hyphens, or underscores.")
    return value


def title(value):
    # One line of printable text, so the marker stays one field per line.
    if not isinstance(value, str) or not value.strip() or len(value) > 200 or any(ord(c) < 32 for c in value):
        raise ValueError("A player title is one line of text, at most 200 characters.")
    return value.strip()


# Windows refuses these as file or folder names, with or without an extension.
RESERVED_NAMES = {"con", "prn", "aux", "nul", *(f"com{n}" for n in range(1, 10)), *(f"lpt{n}" for n in range(1, 10))}


def data_folder(value):
    """The player's data folder under the OS per-user folder (owner decision C9, docs/ReleaseDesign.md):
    one to three names, such as "MyStudio/MyGame". Settings, saves, logs and crash reports go there, and
    it must not change after a release, or players lose them."""
    parts = re.split(r"[\\/]", value) if isinstance(value, str) else []
    if not 1 <= len(parts) <= 3:
        raise ValueError("dataFolder is one to three folder names, such as \"MyStudio/MyGame\".")
    for part in parts:
        if not 1 <= len(part) <= 64 or part != part.strip(" .") or \
                not all(c.isalnum() or c in " -_." for c in part) or part.split(".")[0].lower() in RESERVED_NAMES:
            raise ValueError(f"dataFolder names use letters, digits, spaces, hyphens, underscores and periods, "
                             f"at most 64 each, with no space or period at either end: {part!r}")
    return "/".join(parts)


def profile(path):
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or data.keys() - PROFILE_FIELDS:
        raise ValueError(f"Player profile fields are {', '.join(sorted(PROFILE_FIELDS))}.")
    scenes, assets = data.get("scenes"), data.get("assets", [])
    if not isinstance(scenes, list) or not scenes or not isinstance(assets, list):
        raise ValueError("Player profiles need a nonempty scene list and may include an asset list.")
    ids = []
    for kind, values in (("--scene", scenes), ("--asset", assets)):
        canonical = [str(uuid.UUID(value)) for value in values if isinstance(value, str)]
        if len(canonical) != len(values) or len(set(canonical)) != len(canonical):
            raise ValueError(f"{kind} requires unique UUID strings.")
        for value in canonical:
            ids.extend((kind, value))
    game = name(data["game"]) if "game" in data else None
    executable = name(data["executable"]) if "executable" in data else None
    cpp_runtime = data.get("cppRuntime", "prerequisite")
    if cpp_runtime not in CPP_RUNTIME_CHOICES:
        raise ValueError(f"cppRuntime is one of {', '.join(CPP_RUNTIME_CHOICES)}.")
    folder = data_folder(data["dataFolder"]) if "dataFolder" in data else None
    return ids, game, title(data["title"]) if "title" in data else None, executable, cpp_runtime, folder


def direct_child(parent, child):
    if child.parent != parent or child.resolve() != child:
        raise ValueError(f"Expected a direct, non-linked path under {parent}: {child}")
    return child


@contextmanager
def exclusive(path):
    with path.open("a+b") as lock:
        lock.seek(0)
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise RuntimeError(f"Another player build holds {path.name}.") from error
        yield


def read_inputs(path):
    platform = tool = default_game = host = None
    copies, symbols, games, runtime = {}, [], {}, {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) == 2 and parts[0] == "unavailable":
            raise ValueError(parts[1])
        if len(parts) == 2 and parts[0] == "platform" and platform is None:
            platform = name(parts[1])
        elif len(parts) == 2 and parts[0] == "tool" and tool is None:
            tool = Path(parts[1])
        elif len(parts) == 2 and parts[0] == "default-game" and default_game is None:
            default_game = name(parts[1])
        elif len(parts) == 3 and parts[0] == "host" and host is None:
            host = (Path(parts[1]), Path(parts[2]))
        elif len(parts) == 2 and parts[0] == "runtime":
            runtime[Path(parts[1]).name.lower()] = Path(parts[1])
        elif len(parts) == 2 and parts[0] == "symbol":
            symbols.append(Path(parts[1]))
        elif len(parts) == 4 and parts[0] == "game" and parts[1] not in games:
            games[name(parts[1])] = (Path(parts[2]), Path(parts[3]))
        elif len(parts) == 3 and parts[0] == "copy":
            source, destination = map(Path, parts[1:])
            if destination.anchor or ".." in destination.parts or not destination.parts or destination in copies:
                raise ValueError(f"Invalid player input destination: {destination}")
            copies[destination] = source
        else:
            raise ValueError(f"Malformed player inputs: {line}")
    if not platform or not tool or not tool.is_absolute() or not default_game or not host or default_game not in games \
            or not copies:
        raise ValueError(f"Incomplete player inputs: {path}")
    return platform, tool, default_game, host, games, copies, symbols, runtime


def is_generated(folder, marker, headers):
    path = folder / marker
    if not folder.is_dir() or not path.is_file():
        return False
    first = path.read_bytes().split(b"\n", 1)[0] + b"\n"
    return first in headers


def publish(staging, destination, marker, headers):
    parent = destination.parent
    direct_child(parent, staging)
    direct_child(parent, destination)
    previous = None
    if destination.exists():
        if not is_generated(destination, marker, headers):
            raise ValueError(f"Will only replace a generated folder: {destination}")
        previous = direct_child(parent, parent / f".previous-{uuid.uuid4().hex}")
        os.replace(destination, previous)
    try:
        os.replace(staging, destination)
    except OSError:
        if previous is not None:
            os.replace(previous, destination)
        raise
    if previous is not None:
        try:
            shutil.rmtree(direct_child(parent, previous))
        except OSError as error:
            print(f"Published. The previous generated folder remains at {previous}: {error}")


# Windows ships every System32 DLL a player may import, except the C++ runtime: it sits in System32
# on most machines only because an installer put it there, so it is a prerequisite that the player
# README names, like the Vulkan loader. Debug runtimes never ship.
VULKAN_LOADER = "vulkan-1.dll"
CPP_RUNTIME = re.compile(r"^(vcruntime|msvcp|concrt|vccorlib|vcomp)140(_[a-z0-9_]+)?\.dll$")
DEBUG_RUNTIME = re.compile(r"^((vcruntime|msvcp|concrt|vccorlib|vcomp)140(_[a-z0-9_]+)?d|ucrtbased)\.dll$")


def pe_imports(path):
    """The DLL names a PE image imports, directly or delay-loaded."""
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"Not a PE image: {path}")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"Not a PE image: {path}")
    sections_count = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    directories = optional + (112 if magic == 0x20B else 96)
    sections = []
    for index in range(sections_count):
        entry = optional + optional_size + index * 40
        size, address, raw_size, raw = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((address, max(size, raw_size), raw))

    def offset(rva):
        for address, size, raw in sections:
            if address <= rva < address + size:
                return raw + rva - address
        raise ValueError(f"Bad import table in {path}")

    def text(rva):
        start = offset(rva)
        return data[start:data.index(b"\0", start)].decode("ascii").lower()

    names = set()
    # Directory 1 is the import table (20-byte entries, name at +12); 13 the delay-load table (32-byte
    # entries, name at +4).
    for index, stride, field in ((1, 20, 12), (13, 32, 4)):
        rva, size = struct.unpack_from("<II", data, directories + index * 8)
        if not rva:
            continue
        entry = offset(rva)
        while True:
            name_rva = struct.unpack_from("<I", data, entry + field)[0]
            if not name_rva:
                break
            names.add(text(name_rva))
            entry += stride
    return names


# Mach-O magic numbers: 64-bit images, and universal files holding several.
MACH_O_MAGIC = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")


def is_mach_o(path):
    with path.open("rb") as file:
        return file.read(4) in MACH_O_MAGIC


def images(folder):
    """The package's executables and libraries: by extension on Windows; on macOS, where executables have
    none, by their Mach-O header."""
    files = sorted(path for path in folder.rglob("*") if path.is_file() and not path.is_symlink())
    if any(path.suffix.lower() in (".dll", ".exe") for path in files):
        return [path for path in files if path.suffix.lower() in (".dll", ".exe")]
    return [path for path in files if is_mach_o(path)]


def bundle_runtime(staging, runtime):
    """Copies the C++ runtime DLLs the package imports, and those they import, from the toolset that
    built it, so they are at least as new as the code needs (docs/ReleaseDesign.md, C8). Windows finds
    them in the game's folder first. Returns their names."""
    if not runtime:
        raise ValueError("This toolset names no redistributable C++ runtime to bundle.")
    bundled, pending = set(), images(staging)
    while pending:
        for dll in pe_imports(pending.pop()):
            if dll in runtime and dll not in bundled:
                target = staging / runtime[dll].name
                shutil.copy2(runtime[dll], target)
                bundled.add(dll)
                pending.append(target)
    print(f"Bundled the C++ runtime from {next(iter(runtime.values())).parent}: {', '.join(sorted(bundled))}")
    return bundled


def check_dependencies(staging):
    """Every DLL the package's images import is in the package, part of Windows, or a named
    prerequisite (owner decision O4: the clean-machine run is partial, so this check covers what a
    fresh machine would lack)."""
    system = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
    shipped = {path.name.lower() for path in images(staging)}
    missing, prerequisites = [], set()
    for image in images(staging):
        for dll in sorted(pe_imports(image)):
            if dll in shipped or dll.startswith(("api-ms-win-", "ext-ms-win-")):
                continue
            if DEBUG_RUNTIME.match(dll):
                missing.append(f"{image.name} imports the debug runtime {dll}")
            elif dll == VULKAN_LOADER:
                prerequisites.add("the Vulkan loader, installed with the graphics driver")
            elif CPP_RUNTIME.match(dll):
                prerequisites.add("the Microsoft Visual C++ Redistributable (x64)")
            elif not (system / dll).is_file():
                missing.append(f"{image.name} imports {dll}")
    if missing:
        raise ValueError("The package needs DLLs that a clean Windows machine lacks: " + "; ".join(missing))
    for prerequisite in sorted(prerequisites):
        print(f"Prerequisite: {prerequisite}")


def otool(arch, *arguments):
    """otool's report on the `arch` slice, the one a player runs (a universal library holds several)."""
    return subprocess.run(["otool", "-arch", arch, *arguments], check=True, capture_output=True,
                          text=True).stdout.splitlines()


def mach_o_dependencies(image, arch):
    """The libraries a Mach-O image loads, without its own install name."""
    lines = otool(arch, "-L", str(image))[1:]
    names = [line.strip().split(" (compatibility")[0] for line in lines if line.strip()]
    own = otool(arch, "-D", str(image))[1:]
    return [name for name in names if not own or name != own[0].strip()]


def mach_o_rpaths(image, arch):
    lines = otool(arch, "-l", str(image))
    return [lines[index + 2].split()[1] for index, line in enumerate(lines)
            if line.strip() == "cmd LC_RPATH" and index + 2 < len(lines)]


def relocate_mach_o(staging, arch):
    """Builds name the build tree and the Vulkan SDK in their runpaths. A player looks only beside each image
    (the host for RavenCore, RavenCore for the Vulkan loader), so the builder's folders are replaced and
    the images, whose ad-hoc signatures that edit breaks, are signed again ad hoc (Apple silicon runs only
    signed code; --sign-command replaces it with the developer's signature)."""
    for image in images(staging):
        rpaths = mach_o_rpaths(image, arch)
        changes = [argument for rpath in rpaths if not rpath.startswith("@")
                   for argument in ("-delete_rpath", rpath)]
        kept = [rpath for rpath in rpaths if rpath.startswith("@")]
        if not kept and any(library.startswith("@rpath/") for library in mach_o_dependencies(image, arch)):
            changes += ["-add_rpath", "@loader_path"]
        if changes:
            subprocess.run(["install_name_tool", *changes, str(image)], check=True, capture_output=True)
            subprocess.run(["codesign", "--force", "--sign", "-", str(image)], check=True, capture_output=True)


def check_mach_o_dependencies(staging, arch):
    """Every library the package's images load is part of macOS or in the package, and no runpath names a
    folder outside it (owner decision O4, the macOS counterpart of check_dependencies)."""
    shipped = {path.name for path in images(staging)}
    missing = []
    for image in images(staging):
        for rpath in mach_o_rpaths(image, arch):
            if not rpath.startswith(("@loader_path", "@executable_path")):
                missing.append(f"{image.name} searches {rpath}")
        for library in mach_o_dependencies(image, arch):
            if library.startswith(("/usr/lib/", "/System/Library/")):
                continue
            if library.startswith(("@rpath/", "@loader_path/", "@executable_path/")) and \
                    library.split("/", 1)[1] in shipped:
                continue
            missing.append(f"{image.name} loads {library}")
    if missing:
        raise ValueError("The package needs libraries that a clean Mac lacks: " + "; ".join(missing))


def keep_symbols(source, folder, platform, image_name=None):
    """Keeps the symbols of one binary: its PDB on Windows; on macOS a dSYM made from the binary's debug map,
    named after the packaged image, which `atos` and debuggers match to it by UUID."""
    if not platform.startswith("macos-"):
        shutil.copy2(source, folder / source.name)
        return
    target = folder / f"{image_name or source.name}.dSYM"
    subprocess.run(["dsymutil", str(source), "-o", str(target)], check=True)


def sign(staging, command, skipped):
    """Signs every executable and DLL with the game developer's command (owner decision O3); `{file}`
    in it is the file. A failed signature fails the build like any other check. A bundled runtime keeps
    Microsoft's own signature."""
    # Windows commands keep their backslashes; POSIX ones lose the quotes around a name with spaces.
    template = shlex.split(command, posix=os.name != "nt")
    if not any("{file}" in part for part in template):
        raise ValueError("The signing command needs {file} where the file to sign goes.")
    for image in (path for path in images(staging) if path.name.lower() not in skipped):
        # The command may hold a certificate password, so a failure names only the file.
        result = subprocess.run([part.replace("{file}", str(image)) for part in template])
        if result.returncode != 0:
            raise RuntimeError(f"Signing {image.relative_to(staging)} failed with exit code {result.returncode}.")
        print(f"Signed {image.relative_to(staging)}")


def name_data_folder(readme, folder, platform):
    """The player README names the package's real data folder in place of the pattern it is written
    with, so players are sent to the right place."""
    separator = "\\" if platform.startswith("windows-") else "/"
    pattern = f"RavenEngine{separator}<game>"
    text = readme.read_bytes().decode("utf-8")
    if pattern not in text:
        raise ValueError(f"The player README no longer names its data folder as {pattern}.")
    readme.write_bytes(text.replace(pattern, folder.replace("/", separator)).encode("utf-8"))


def build_player(repo, preset, profile_name, sign_command=None):
    selection, chosen_game, chosen_title, chosen_executable, cpp_runtime, chosen_folder = profile(repo / "BuildProfiles" / f"{profile_name}.json")
    out = direct_child(repo, repo / "out")
    out.mkdir(exist_ok=True)
    with exclusive(out / f".player-{preset}.lock"):
        subprocess.run(["cmake", "--preset", preset], cwd=repo, check=True)
        build = out / "build" / preset
        read_inputs(build / "RavenEngine" / "PlayerInputs.txt")
        subprocess.run(["cmake", "--build", str(build), "--target", "RavenPlayerInputs"], cwd=repo, check=True)
        # The build may have regenerated the target graph.
        platform, tool, default_game, host, games, copies, symbols, runtime = read_inputs(build / "RavenEngine" / "PlayerInputs.txt")
        if cpp_runtime == "bundled" and not platform.startswith("windows-"):
            raise ValueError("Only Windows packages bundle the C++ runtime.")
        game = chosen_game or default_game
        if game not in games:
            raise ValueError(f"Unknown game '{game}': the games are {', '.join(sorted(games))}.")
        executable = (chosen_executable or game) + host[0].suffix
        folder = chosen_folder or f"RavenEngine/{game}"
        module, module_symbols = games[game]
        players = direct_child(out, out / "player")
        players.mkdir(exist_ok=True)
        parent = direct_child(players, players / platform)
        parent.mkdir(exist_ok=True)
        destination = direct_child(parent, parent / profile_name)
        symbols_destination = direct_child(parent, parent / f"{profile_name}.symbols")
        staging = direct_child(parent, Path(tempfile.mkdtemp(prefix=".stage-", dir=parent)))
        symbols_staging = direct_child(parent, Path(tempfile.mkdtemp(prefix=".stage-", dir=parent)))
        try:
            subprocess.run([str(tool), str(repo / "Games" / game / "Content"), "stage-player", str(staging / "Content"),
                            *selection],
                           cwd=repo, check=True)
            files = dict(copies)
            files[Path(executable)] = host[0]
            files[Path(module.name)] = module
            for relative, source in files.items():
                target = staging / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
            # The symbols match these exact binaries; a debugger finds them by the GUID (Windows) or UUID (macOS)
            # in each image.
            keep_symbols(host[1], symbols_staging, platform, executable)
            for source in (module_symbols, *symbols):
                keep_symbols(source, symbols_staging, platform)
            (staging / MARKER).write_text(f"{MARKER_HEADER}\ngame {game}\ntitle {chosen_title or game}\ndata {folder}\n",
                                          encoding="utf-8", newline="\n")
            name_data_folder(staging / "README.txt", folder, platform)
            (symbols_staging / SYMBOLS_MARKER).write_text(f"raven-symbols 1\nplayer {profile_name}\n",
                                                          encoding="utf-8", newline="\n")
            bundled = bundle_runtime(staging, runtime) if cpp_runtime == "bundled" else set()
            if platform.startswith("windows-"):
                check_dependencies(staging)
            elif platform.startswith("macos-"):
                # The platform names the architecture, as in macos-arm64.
                arch = platform.split("-", 1)[1]
                relocate_mach_o(staging, arch)
                check_mach_o_dependencies(staging, arch)
            if sign_command:
                sign(staging, sign_command, bundled)
            with exclusive(parent / f".{profile_name}.lock"):
                publish(staging, destination, MARKER, MARKER_HEADERS)
                publish(symbols_staging, symbols_destination, SYMBOLS_MARKER, (b"raven-symbols 1\n",))
        finally:
            for folder in (staging, symbols_staging):
                if folder.exists():
                    shutil.rmtree(direct_child(parent, folder))
    return destination, symbols_destination


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preset", required=True, type=name, help="native CMake configure preset")
    parser.add_argument("--profile", required=True, type=name, help="profile from BuildProfiles/")
    parser.add_argument("--sign-command", help="signs each executable and library; {file} is the file "
                        "(for example: signtool sign /fd SHA256 /f MyCert.pfx /p <password> {file}, or on macOS "
                        "codesign --force --options runtime --timestamp --sign \"Developer ID Application: ...\" {file})")
    args = parser.parse_args()
    repo = Path(__file__).resolve().parent.parent
    try:
        result, symbols = build_player(repo, args.preset, args.profile, args.sign_command)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Player build failed: {error}\n")
    print(f"Player folder: {result}")
    print(f"Symbols (keep with this build, do not ship): {symbols}")


if __name__ == "__main__":
    main()
