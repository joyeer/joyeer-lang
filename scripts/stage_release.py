#!/usr/bin/env python3
"""Stage an existing Joyeer Release build with audited dependency notices."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import sys


class InstallError(Exception):
    pass


def build_options(build: Path, source: Path) -> dict[str, str]:
    cache_path = build / "CMakeCache.txt"
    if not cache_path.is_file() or not (build / "cmake_install.cmake").is_file():
        raise InstallError(f"Configure and build Joyeer Release before staging: {build}")
    cache = {}
    for line in cache_path.read_text(encoding="utf-8").splitlines():
        if line.startswith(("#", "//")):
            continue
        key_and_type, separator, value = line.partition("=")
        key, colon, _ = key_and_type.partition(":")
        if separator and colon:
            cache[key] = value
    home = cache.get("CMAKE_HOME_DIRECTORY")
    if cache.get("CMAKE_PROJECT_NAME") != "joyeer" or not home or Path(home).resolve() != source:
        raise InstallError("The Release build must belong to this Joyeer checkout.")
    generator = cache.get("CMAKE_GENERATOR", "")
    if generator in {"Ninja Multi-Config", "Xcode"} or generator.startswith("Visual Studio "):
        release = "Release" in cache.get("CMAKE_CONFIGURATION_TYPES", "").split(";")
    else:
        release = cache.get("CMAKE_BUILD_TYPE") == "Release"
    if not release:
        raise InstallError("Use a Release configuration.")
    if any(enabled(cache, flag) for flag in (
            "JOYEER_BACKEND_TEST_HOOKS", "JOYEER_SANITIZE_HOST", "JOYEER_SANITIZE_RUNTIME")):
        raise InstallError("Release staging requires backend test hooks and sanitizers to be off.")
    return cache


def enabled(cache: dict[str, str], key: str) -> bool:
    value = cache.get(key, "").upper()
    if value in {"1", "ON", "YES", "TRUE", "Y"}:
        return True
    if value in {"", "0", "OFF", "NO", "FALSE", "N", "IGNORE", "NOTFOUND"} or value.endswith("-NOTFOUND"):
        return False
    raise InstallError(f"Use a canonical ON/OFF CMake BOOL for {key}, not {cache[key]!r}.")


def notice_files(directory: Path, system: str) -> list[Path]:
    required = {"LLVM.txt", "LLD.txt", "Platform.txt"}
    if system == "Windows":
        required.add("LibXml2.txt")
    elif system == "Linux":
        required.add("Clang.txt")
    paths = sorted(directory.iterdir()) if directory.is_dir() else []
    present = {path.name for path in paths}
    if missing := sorted(required - present):
        raise InstallError(f"Missing dependency notices in {directory}: {', '.join(missing)}")
    names = set()
    for path in paths:
        name = path.name.casefold()
        if path.suffix.lower() != ".txt" or name in names:
            raise InstallError(f"Invalid or duplicate notice filename: {path.name}")
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or is_reparse_point(info) or not info.st_size:
            raise InstallError(f"Notice must be a nonempty regular file: {path}")
        names.add(name)
    return paths


def is_reparse_point(info: os.stat_result) -> bool:
    return bool(getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def file_metadata(path: Path) -> dict[str, int | str]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
            size += len(block)
    if size == 0:
        raise InstallError(f"Empty release file: {path}")
    return {"sha256": digest.hexdigest(), "size": size}


def inventory(directory: Path) -> dict[str, dict[str, int | str]]:
    files = {}
    pending = [directory]
    while pending:
        for path in sorted(pending.pop().iterdir()):
            info = path.lstat()
            if is_reparse_point(info):
                raise InstallError(f"Nonregular release entry: {path}")
            if stat.S_ISDIR(info.st_mode):
                pending.append(path)
                continue
            if not stat.S_ISREG(info.st_mode):
                raise InstallError(f"Nonregular release entry: {path}")
            files[path.relative_to(directory).as_posix()] = file_metadata(path)
    return files


def macos_dylibs(manifest: Path, notices: list[Path]) -> dict[Path, str]:
    try:
        entries = json.loads(manifest.read_text(encoding="utf-8"))
    except ValueError as error:
        raise InstallError(f"Invalid macOS dependency manifest {manifest}: {error}") from error
    if not isinstance(entries, list):
        raise InstallError("The macOS dependency manifest must be a JSON array.")
    libraries = {}
    names = set()
    notice_names = {notice.name for notice in notices}
    for entry in entries:
        if not isinstance(entry, dict) or set(entry) != {"path", "sha256", "notice"} or not all(
                isinstance(value, str) for value in entry.values()):
            raise InstallError("Each macOS dependency must specify path, sha256, and notice strings.")
        if entry["notice"] not in notice_names:
            raise InstallError(f"Missing audited macOS dependency notice: {entry['notice']}")
        source = Path(entry["path"])
        if not source.is_absolute() or not re.fullmatch(r"[a-f0-9]{64}", entry["sha256"]):
            raise InstallError(f"Expected an absolute path and SHA-256 for macOS dependency: {source}")
        source = source.resolve(strict=True)
        if not source.is_file() or source.suffix != ".dylib" or source.name.casefold() in names:
            raise InstallError(f"Invalid or duplicate audited macOS library: {source}")
        if file_metadata(source)["sha256"] != entry["sha256"]:
            raise InstallError(f"Audited macOS library digest mismatch: {source}")
        libraries[source] = entry["sha256"]
        names.add(source.name.casefold())
    return libraries


def macho_tool(*command: str) -> str:
    try:
        return subprocess.run(command, check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, env={**os.environ, "LC_ALL": "C"}).stdout
    except subprocess.CalledProcessError as error:
        raise InstallError(f"{command[0]} failed for {command[-1]}:\n{error.stdout.strip()}") from error


def macho_links(image: Path) -> tuple[str | None, list[str], list[str]]:
    if macho_tool("lipo", "-archs", str(image)).split() != ["arm64"]:
        raise InstallError(f"Expected a native arm64 Mach-O image: {image}")
    output = macho_tool("otool", "-l", str(image))
    blocks = re.split(r"^Load command \d+$", output, flags=re.MULTILINE)[1:]
    if not blocks:
        raise InstallError(f"No Mach-O load commands in {image}")
    dependencies, rpaths, ids = [], [], []
    for block in blocks:
        kind = re.search(r"^[ \t]*cmd (LC_\w+)$", block, re.MULTILINE)
        if kind is None:
            raise InstallError(f"Unrecognized Mach-O load command in {image}")
        command = kind[1]
        if command == "LC_DYLD_ENVIRONMENT":
            raise InstallError(f"Unexpected embedded dyld environment in {image}")
        if command not in {"LC_ID_DYLIB", "LC_RPATH", "LC_LOAD_DYLINKER", "LC_LOAD_DYLIB",
                           "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB",
                           "LC_LAZY_LOAD_DYLIB"}:
            continue
        field = "path" if command == "LC_RPATH" else "name"
        value = re.search(rf"^[ \t]*{field} (.+) \(offset \d+\)$", block, re.MULTILINE)
        if value is None:
            raise InstallError(f"Missing Mach-O {field} for {command} in {image}")
        if command == "LC_RPATH":
            rpaths.append(value[1])
        elif command == "LC_ID_DYLIB":
            ids.append(value[1])
        elif command != "LC_LOAD_DYLINKER":
            dependencies.append(value[1])
        elif value[1] != "/usr/lib/dyld":
            raise InstallError(f"Unexpected Mach-O loader in {image}: {value[1]}")
    if len(ids) > 1:
        raise InstallError(f"Multiple Mach-O library IDs in {image}")
    return ids[0] if ids else None, dependencies, rpaths


def system_macho_dependency(name: str) -> bool:
    return name.startswith(("/usr/lib/", "/System/Library/")) and ".." not in Path(name).parts


def resolve_macho_dependency(name: str, owner: Path, rpaths: list[str]) -> Path:
    def expand(path: str) -> Path:
        if path == "@loader_path" or path.startswith("@loader_path/"):
            return owner.parent / path.removeprefix("@loader_path").lstrip("/")
        if Path(path).is_absolute():
            return Path(path)
        raise InstallError(f"Unsupported Mach-O search path {path} in {owner}")

    choices = ([expand(path) / name.removeprefix("@rpath/") for path in rpaths]
               if name.startswith("@rpath/") else [expand(name)])
    found = {path.resolve() for path in choices if path.is_file()}
    if len(found) > 1:
        raise InstallError(f"Ambiguous Mach-O dependency {name} in {owner}")
    if not found:
        raise InstallError(f"Unresolved Mach-O dependency {name} in {owner}")
    return found.pop()


def relocate_macos_images(destination: Path, products: list[str], libraries: dict[Path, str]) -> set[str]:
    staged = {image: destination / "lib" / image.name for image in libraries}
    product_images = [destination / name for name in products]
    staged.update((image, image) for image in product_images)
    pending = list(product_images)
    plans = {}
    while pending:
        image = pending.pop()
        if image in plans:
            continue
        identifier, dependencies, rpaths = macho_links(image)
        if (identifier is not None) != (image.suffix == ".dylib"):
            raise InstallError(f"Unexpected Mach-O image type: {image}")
        changes = {}
        for name in dependencies:
            if system_macho_dependency(name):
                continue
            provider = resolve_macho_dependency(name, image, rpaths)
            if provider not in staged:
                raise InstallError(f"Unreviewed Mach-O dependency {name} in {image}: {provider}")
            relative = os.path.relpath(staged[provider], staged[image].parent)
            changes[name] = "@loader_path/" + Path(relative).as_posix()
            pending.append(provider)
        plans[image] = (identifier, dependencies, rpaths, changes)
    if unused := sorted(str(path) for path in libraries.keys() - plans.keys()):
        raise InstallError(f"Unused macOS dependency manifest entries: {', '.join(unused)}")

    for image, digest in libraries.items():
        target = staged[image]
        with image.open("rb") as original, target.open("xb") as copy:
            shutil.copyfileobj(original, copy)
        if file_metadata(target)["sha256"] != digest:
            raise InstallError(f"Copied macOS library digest mismatch: {image}")

    for image, (identifier, dependencies, rpaths, changes) in plans.items():
        target = staged[image]
        edits = []
        expected_id = "@rpath/" + target.name if identifier is not None else None
        if expected_id is not None and expected_id != identifier:
            edits.extend(["-id", expected_id])
        for name, reference in changes.items():
            if name != reference:
                edits.extend(["-change", name, reference])
        for path in dict.fromkeys(rpaths):
            edits.extend(["-delete_rpath", path])
        if edits:
            macho_tool("install_name_tool", *edits, str(target))
            macho_tool("codesign", "--force", "--sign", "-", "--timestamp=none",
                       "--identifier", target.name, str(target))
        expected = [changes.get(name, name) for name in dependencies]
        if macho_links(target) != (expected_id, expected, []):
            raise InstallError(f"Staged Mach-O load commands did not match the reviewed closure: {target}")
        macho_tool("codesign", "--verify", "--strict", str(target))
    return {staged[image].relative_to(destination).as_posix() for image in libraries}


def stage_release(build: Path, destination: Path, notices: Path, source: Path, system: str,
                  macos_manifest: Path | None = None) -> None:
    if system not in {"Windows", "Darwin", "Linux"}:
        raise InstallError(f"Unsupported operating system: {system}")
    cache = build_options(build, source)
    destination = destination.parent.resolve(strict=True) / destination.name
    if destination == build or build in destination.parents:
        raise InstallError("Stage outside the build tree.")
    notice_paths = notice_files(notices, system)
    if macos_manifest is not None and system != "Darwin":
        raise InstallError("--macos-dylibs applies only to native macOS staging.")
    libraries = macos_dylibs(macos_manifest, notice_paths) if macos_manifest is not None else {}
    if destination.exists() or destination.is_symlink():
        raise InstallError(f"Release destination already exists: {destination}")
    cmake = shutil.which("cmake")
    if cmake is None:
        raise InstallError("CMake is not on PATH.")
    components = ["JoyeerRuntime", "StandardLibrary"]
    suffix = ".exe" if system == "Windows" else ""
    backend = {
        "Windows": "joyeer-backend.dll",
        "Darwin": "libjoyeer-backend.dylib",
        "Linux": "libjoyeer-backend.so",
    }[system]
    archive = "JoyeerRuntime.lib" if system == "Windows" else "libJoyeerRuntime.a"
    required = {f"joyeer{suffix}", backend, f"lib/{archive}", "licenses/LICENSE",
                "lib/index.toml", "lib/Foundation/project.toml", "lib/System/project.toml",
                "lib/Benchmark/project.toml"}
    for module in ("Foundation", "System"):
        source_files = list((source / "lib" / module).glob("*.joyeer"))
        if not source_files:
            raise InstallError(f"No {module} sources in the Joyeer checkout.")
        required.update(path.relative_to(source).as_posix() for path in source_files)
    benchmark_files = list((source / "benchmark" / "Benchmark").glob("*.joyeer"))
    if not benchmark_files:
        raise InstallError("No Benchmark sources in the Joyeer checkout.")
    required.update(f"lib/Benchmark/{path.name}" for path in benchmark_files)
    compression = enabled(cache, "JOYEER_BUILD_COMPRESSION")
    moss = enabled(cache, "JOYEER_BUILD_MOSS")
    if compression:
        compression_archive = "JoyeerCompression.lib" if system == "Windows" else "libJoyeerCompression.a"
        required.update({"lib/Compression/project.toml", "lib/Compression/compression.joyeer",
                         "lib/Compression/licenses/Joyeer-LICENSE", "lib/Compression/licenses/miniz-LICENSE",
                         f"lib/Compression/native/{compression_archive}"})
    if enabled(cache, "JOYEER_BUILD_UI"):
        ui_archive = "JoyeerUI.lib" if system == "Windows" else "libJoyeerUI.a"
        required.update({
            "lib/UI.PlatformHAL/project.toml",
            "lib/UI.PlatformHAL/wire.joyeer",
            "lib/UI.PlatformHAL/window.joyeer",
            "lib/UI.PlatformHAL/scene.joyeer",
            "lib/UI.PlatformHAL/licenses/Joyeer-LICENSE",
            "lib/UI.PlatformHAL/licenses/sokol-LICENSE",
            f"lib/UI.PlatformHAL/native/{ui_archive}",
            "lib/UI/project.toml",
            "lib/UI/primitives.joyeer",
            "lib/UI/scene.joyeer",
            "lib/UI/window.joyeer",
        })
    if enabled(cache, "JOYEER_BUILD_FERN"):
        components.append("PRODUCT")
        required.update({f"fern{suffix}", f"fern-package-transport{suffix}"})
        if compression and moss:
            components.append("Moss")
            required.add(f"moss{suffix}")

    try:
        destination.mkdir()
    except FileExistsError as error:
        raise InstallError(f"Release destination already exists: {destination}") from error
    environment = dict(os.environ)
    environment.pop("DESTDIR", None)
    if system == "Darwin":
        environment["ZERO_AR_DATE"] = "1"  # CMake reindexes installed static archives.
    for component in components:
        try:
            subprocess.run([cmake, "--install", str(build), "--config", "Release",
                            "--component", component, "--prefix", str(destination)],
                           check=True, env=environment)
        except subprocess.CalledProcessError as error:
            raise InstallError(f"{component} installation failed ({error.returncode}). "
                               f"Incomplete stage retained at {destination}") from error
    for path in notice_paths:
        target = destination / "licenses" / path.name
        with path.open("rb") as original, target.open("xb") as copy:
            shutil.copyfileobj(original, copy)
        required.add(f"licenses/{path.name}")
    if system == "Darwin":
        images = [name for name in ("joyeer", backend, "fern", "fern-package-transport", "moss")
                  if name in required]
        for name in images:
            image = destination / name
            if image.is_symlink() or not image.is_file():
                raise InstallError(f"Missing or nonregular release image: {image}")
        required.update(relocate_macos_images(destination, images, libraries))
    files = inventory(destination)
    if missing := sorted(required - files.keys()):
        raise InstallError(f"Missing release products: {', '.join(missing)}")
    if extra := sorted(files.keys() - required):
        raise InstallError(f"Unexpected release files: {', '.join(extra)}")
    report = {"schema": 1, "configuration": "Release", "platform": system, "files": files}
    with (destination / "release-inventory.json").open("x", encoding="utf-8", newline="\n") as output:
        json.dump(report, output, indent=2, sort_keys=True)
        output.write("\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--build-dir", required=True, type=Path, help="existing native Release build")
    parser.add_argument("--notice-dir", required=True, type=Path, help="audited SDK and dependency notice files")
    parser.add_argument("--output-dir", required=True, type=Path, help="new directory for product staging")
    parser.add_argument("--macos-dylibs", type=Path, help="reviewed macOS dylib path, SHA-256, and notice manifest")
    args = parser.parse_args()
    try:
        destination = args.output_dir.absolute()
        stage_release(args.build_dir.resolve(), destination, args.notice_dir.resolve(),
                      Path(__file__).resolve().parents[1], platform.system(), args.macos_dylibs)
    except (InstallError, OSError, UnicodeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    print(f"Staged Release at {destination}. Verify dependency and relocation gates before distribution.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
