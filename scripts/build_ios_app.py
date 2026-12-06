#!/usr/bin/env python3
"""Cross-compile and package a Joyeer UI application for iOS / iPadOS.

Produces arm64 static artifacts and an .app bundle for iphonesimulator (ready
for `xcrun simctl install` / `launch`) or iphoneos (device Mach-O link check
or signed deployment).
"""

from __future__ import annotations

import argparse
import pathlib
import plistlib
import shutil
import subprocess
import sys


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

RUNTIME_CORE_FILES = [
    "lib/Runtime/core/utf8.joyeer",
    "lib/Runtime/core/strings.joyeer",
    "lib/Runtime/core/locks.joyeer",
    "lib/Runtime/core/panic.joyeer",
    "lib/Runtime/core/streams.joyeer",
    "lib/Runtime/core/allocator.joyeer",
    "lib/Runtime/core/text.joyeer",
    "lib/Runtime/core/print.joyeer",
    "lib/Runtime/core/arrays.joyeer",
    "lib/Runtime/core/dictionaries.joyeer",
    "lib/Runtime/core/floats.joyeer",
]

RUNTIME_UNITS = [
    ("runtime.core", RUNTIME_CORE_FILES),
    ("runtime.entry", ["lib/Runtime/core/entry.joyeer", "lib/Runtime/core/entry_start.joyeer"]),
    ("runtime.threads", ["lib/Runtime/core/threads.joyeer"]),
    ("runtime.channels", ["lib/Runtime/core/channels.joyeer"]),
]

UI_HAL_FILES = [
    "lib/UI/PlatformHAL/wire.joyeer",
    "lib/UI/PlatformHAL/window.joyeer",
    "lib/UI/PlatformHAL/scene.joyeer",
    "lib/UI/PlatformHAL/text.joyeer",
]

UI_FILES = [
    "lib/UI/primitives.joyeer",
    "lib/UI/scene.joyeer",
    "lib/UI/window.joyeer",
    "lib/UI/atlas.joyeer",
    "lib/UI/text.joyeer",
    "lib/UI/layout.joyeer",
    "lib/UI/style.joyeer",
    "lib/UI/element.joyeer",
    "lib/UI/retained.joyeer",
    "lib/UI/app.joyeer",
]

UI_NATIVE_IOS_SOURCES = [
    "lib/UI/PlatformHAL/native/ui_uikit.m",
    "lib/UI/PlatformHAL/native/ui_sokol_metal.m",
    "lib/UI/PlatformHAL/native/ui_coretext.m",
]


def run(cmd: list[str], cwd: pathlib.Path | None = None) -> str:
    result = subprocess.run(cmd, cwd=cwd, text=True, capture_output=True)
    if result.returncode != 0:
        sys.stderr.write(f"Command failed ({result.returncode}): {' '.join(cmd)}\n")
        if result.stdout:
            sys.stderr.write(result.stdout)
        if result.stderr:
            sys.stderr.write(result.stderr)
        sys.exit(result.returncode)
    return result.stdout.strip()


def find_sokol_dir(build_dir: pathlib.Path) -> pathlib.Path:
    candidate = build_dir / "_deps" / "joyeer_sokol-src"
    if (candidate / "sokol_gfx.h").is_file():
        return candidate
    sys.exit(
        f"sokol_gfx.h not found under {candidate}; configure CMake with -DJOYEER_BUILD_UI=ON first."
    )


def build_ios_runtime(
    joyeer: pathlib.Path,
    triple: str,
    opt_flag: str,
    debug_flag: str,
    work_dir: pathlib.Path,
) -> pathlib.Path:
    objs: list[str] = []
    for mod_name, rel_files in RUNTIME_UNITS:
        out_obj = work_dir / f"{mod_name}.o"
        files = [str(REPO_ROOT / f) for f in rel_files]
        run([
            str(joyeer),
            "--target", triple,
            "--module-name", mod_name,
            "--runtime-core-module", mod_name,
            opt_flag,
            debug_flag,
            "--emit-runtime-object", str(out_obj),
            "--",
            *files,
        ])
        objs.append(str(out_obj))
    archive = work_dir / "libJoyeerRuntime.a"
    archive.unlink(missing_ok=True)
    run(["ar", "rcs", str(archive), *objs])
    return archive


def build_ios_ui_native(
    sdk_name: str,
    sdk_path: str,
    min_version: str,
    sokol_dir: pathlib.Path,
    opt_flag: str,
    work_dir: pathlib.Path,
) -> pathlib.Path:
    min_flag = (
        f"-miphoneos-version-min={min_version}"
        if sdk_name == "iphoneos"
        else f"-mios-simulator-version-min={min_version}"
    )
    objs: list[str] = []
    for rel_src in UI_NATIVE_IOS_SOURCES:
        src = REPO_ROOT / rel_src
        out_obj = work_dir / f"{src.stem}.o"
        run([
            "xcrun", "--sdk", sdk_name, "clang",
            "-arch", "arm64",
            min_flag,
            "-isysroot", sdk_path,
            "-fmodules",
            "-fno-objc-arc",
            opt_flag,
            "-g",
            "-I", str(REPO_ROOT / "lib/Runtime/include"),
            "-I", str(REPO_ROOT / "lib/UI/PlatformHAL/native"),
            "-I", str(sokol_dir),
            "-c", str(src),
            "-o", str(out_obj),
        ])
        objs.append(str(out_obj))
    archive = work_dir / "libJoyeerUI.a"
    archive.unlink(missing_ok=True)
    run(["ar", "rcs", str(archive), *objs])
    return archive


def build_joyeer_app_object(
    joyeer: pathlib.Path,
    triple: str,
    module_name: str,
    sources: list[pathlib.Path],
    opt_flag: str,
    debug_flag: str,
    work_dir: pathlib.Path,
) -> pathlib.Path:
    out_obj = work_dir / "app.o"
    cmd = [
        str(joyeer),
        "--no-stdlib",
        "--target", triple,
        "--module-name", module_name,
        "--runtime-module", "System",
        "--runtime-module", "UI.PlatformHAL",
        opt_flag,
        debug_flag,
        "--emit-object", str(out_obj),
    ]
    for path in sorted((REPO_ROOT / "lib/Foundation").glob("*.joyeer")):
        cmd += ["--module-source", f"Foundation={path}"]
    for path in sorted((REPO_ROOT / "lib/System").glob("*.joyeer")):
        cmd += ["--module-source", f"System={path}"]
    for rel in UI_HAL_FILES:
        cmd += ["--module-source", f"UI.PlatformHAL={REPO_ROOT / rel}"]
    for rel in UI_FILES:
        cmd += ["--module-source", f"UI={REPO_ROOT / rel}"]
    cmd += ["--", *[str(s) for s in sources]]
    run(cmd)
    return out_obj


def main() -> int:
    parser = argparse.ArgumentParser(description="Build a Joyeer UI app for iOS / iPadOS.")
    parser.add_argument("--build-dir", type=pathlib.Path, default=REPO_ROOT / "out/build/macos-debug")
    parser.add_argument("--app-dir", type=pathlib.Path, required=True, help="Directory with src/main.joyeer and ios/")
    parser.add_argument("--sdk", choices=["iphonesimulator", "iphoneos"], default="iphonesimulator")
    parser.add_argument("--ios-version", default="17.0")
    parser.add_argument("--configuration", choices=["debug", "release"], default="debug")
    parser.add_argument("--out-dir", type=pathlib.Path, required=True)
    parser.add_argument("--app-name", default="JoyeerTodo")
    parser.add_argument("--bundle-id", default="org.joyeer.todo")
    args = parser.parse_args()

    joyeer = args.build_dir / "bin" / "joyeer"
    if not joyeer.is_file():
        sys.exit(f"joyeer compiler not found at {joyeer}")
    sokol_dir = find_sokol_dir(args.build_dir)

    triple = (
        f"arm64-apple-ios{args.ios_version}"
        if args.sdk == "iphoneos"
        else f"arm64-apple-ios{args.ios_version}-simulator"
    )
    opt_flag = "-O0" if args.configuration == "debug" else "-O2"
    debug_flag = "-gfull" if args.configuration == "debug" else "-g0"

    sdk_path = run(["xcrun", "--sdk", args.sdk, "--show-sdk-path"])
    work_dir = args.out_dir / f"work-{args.sdk}-{args.configuration}"
    work_dir.mkdir(parents=True, exist_ok=True)

    print(f"[1/4] Building JoyeerRuntime ({triple})...")
    runtime_lib = build_ios_runtime(joyeer, triple, opt_flag, debug_flag, work_dir)

    print(f"[2/4] Building JoyeerUI native HAL ({args.sdk} arm64)...")
    ui_lib = build_ios_ui_native(args.sdk, sdk_path, args.ios_version, sokol_dir, opt_flag, work_dir)

    joyeer_sources = sorted((args.app_dir / "src").glob("*.joyeer"))
    if not joyeer_sources:
        sys.exit(f"No .joyeer sources found under {args.app_dir / 'src'}")
    print(f"[3/4] Compiling Joyeer app ({triple})...")
    app_obj = build_joyeer_app_object(
        joyeer, triple, args.app_name, joyeer_sources, opt_flag, debug_flag, work_dir
    )

    print(f"[4/4] Linking {args.app_name}.app ({args.sdk} arm64)...")
    app_bundle = args.out_dir / f"{args.app_name}-{args.sdk}.app"
    if app_bundle.exists():
        shutil.rmtree(app_bundle)
    app_bundle.mkdir(parents=True)

    min_flag = (
        f"-miphoneos-version-min={args.ios_version}"
        if args.sdk == "iphoneos"
        else f"-mios-simulator-version-min={args.ios_version}"
    )
    host_main = args.app_dir / "ios" / "main.m"
    exe_path = app_bundle / args.app_name
    run([
        "xcrun", "--sdk", args.sdk, "clang",
        "-arch", "arm64",
        min_flag,
        "-isysroot", sdk_path,
        "-fmodules",
        "-fno-objc-arc",
        str(host_main),
        str(app_obj),
        str(ui_lib),
        str(runtime_lib),
        "-framework", "UIKit",
        "-framework", "Foundation",
        "-framework", "Metal",
        "-framework", "QuartzCore",
        "-framework", "CoreText",
        "-framework", "CoreGraphics",
        "-framework", "CoreFoundation",
        "-o", str(exe_path),
    ])

    src_plist = args.app_dir / "ios" / "Info.plist"
    dst_plist = app_bundle / "Info.plist"
    if src_plist.is_file():
        shutil.copy2(src_plist, dst_plist)
    else:
        plist_data = {
            "CFBundleDevelopmentRegion": "en",
            "CFBundleExecutable": args.app_name,
            "CFBundleIdentifier": args.bundle_id,
            "CFBundleInfoDictionaryVersion": "6.0",
            "CFBundleName": args.app_name,
            "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": "1.0",
            "CFBundleVersion": "1",
            "LSRequiresIPhoneOS": True,
            "UIDeviceFamily": [1, 2],
            "UILaunchScreen": {},
            "UISupportedInterfaceOrientations": [
                "UIInterfaceOrientationPortrait",
                "UIInterfaceOrientationLandscapeLeft",
                "UIInterfaceOrientationLandscapeRight",
            ],
            "UISupportedInterfaceOrientations~ipad": [
                "UIInterfaceOrientationPortrait",
                "UIInterfaceOrientationPortraitUpsideDown",
                "UIInterfaceOrientationLandscapeLeft",
                "UIInterfaceOrientationLandscapeRight",
            ],
        }
        with dst_plist.open("wb") as f:
            plistlib.dump(plist_data, f)

    if args.sdk == "iphonesimulator":
        run(["codesign", "--force", "--sign", "-", str(app_bundle)])

    print(f"Built iOS app bundle: {app_bundle}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
