#!/usr/bin/env python3
"""Stage a double-clickable native PS5 Harness for the host OS.

The bundle contains the native window executable and the harness backend it
starts. There is no browser launcher, WebView or Electron runtime.

- macOS: PS5 Harness.app, AppKit
- Windows: PS5 Harness folder, Win32
- Linux: ps5-harness folder, GTK3
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import stat
import sys
from typing import Optional


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT = REPO_ROOT / "build" / "desktop"


def host_platform() -> str:
    if sys.platform == "darwin":
        return "macos"
    if sys.platform.startswith("win"):
        return "windows"
    if sys.platform.startswith("linux"):
        return "linux"
    raise SystemExit(f"unsupported host platform: {sys.platform}")


def _find(explicit: Optional[str], names: list[str], label: str) -> Path:
    if explicit:
        path = Path(explicit).expanduser().resolve()
        if path.is_file():
            return path
        raise SystemExit(f"{label} not found: {path}")
    for relative in names:
        path = REPO_ROOT / relative
        if path.is_file():
            return path
    raise SystemExit(
        f"{label} not found. Build it first with `make host` and "
        "`make build/ps5h-desktop`."
    )


def find_backend(explicit: Optional[str]) -> Path:
    names = ["build/harness.exe", "build/harness", "build/ps5-harness.exe",
             "build/ps5-harness"]
    return _find(explicit, names, "harness backend")


def find_gui(explicit: Optional[str]) -> Path:
    names = ["build/ps5h-desktop.exe", "build/ps5h-desktop"]
    return _find(explicit, names, "native desktop executable")


def copy_binary(source: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)
    destination.chmod(destination.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def write_text(path: Path, text: str, executable: bool = False) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)
    if executable:
        path.chmod(0o755)


def stage_macos(backend: Path, gui: Path, output: Path) -> Path:
    app = output / "PS5 Harness.app"
    if app.exists():
        shutil.rmtree(app)
    contents = app / "Contents"
    macos = contents / "MacOS"
    resources = contents / "Resources"
    macos.mkdir(parents=True, exist_ok=True)
    resources.mkdir(parents=True, exist_ok=True)

    copy_binary(gui, macos / "PS5Harness")
    copy_binary(backend, macos / "ps5-harness")

    version = "0.1.0"
    version_file = REPO_ROOT / "VERSION"
    if version_file.is_file():
        value = version_file.read_text(encoding="utf-8").strip()
        if value:
            version = value
    write_text(
        contents / "Info.plist",
        f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key>
  <string>en</string>
  <key>CFBundleDisplayName</key>
  <string>PS5 Harness</string>
  <key>CFBundleExecutable</key>
  <string>PS5Harness</string>
  <key>CFBundleIdentifier</key>
  <string>dev.ps5h.harness</string>
  <key>CFBundleInfoDictionaryVersion</key>
  <string>6.0</string>
  <key>CFBundleName</key>
  <string>PS5 Harness</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleShortVersionString</key>
  <string>{version}</string>
  <key>CFBundleVersion</key>
  <string>{version}</string>
  <key>LSMinimumSystemVersion</key>
  <string>11.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
""",
    )
    write_text(contents / "PkgInfo", "APPL????\n")
    return app


WINDOWS_DLL_PATTERNS = (
    "libcurl-*.dll",
    "libssl-*.dll",
    "libcrypto-*.dll",
    "libgcc_s_*.dll",
    "libstdc++-*.dll",
    "libwinpthread-*.dll",
    "libbrotli*.dll",
    "libidn2-*.dll",
    "libpsl-*.dll",
    "libssh2-*.dll",
    "libz-*.dll",
    "libzstd.dll",
    "libunistring-*.dll",
    "libiconv-*.dll",
    "libintl-*.dll",
)


def windows_runtime_dirs(gui: Path) -> list[Path]:
    candidates: list[Path] = []
    for name in ("MSYSTEM_PREFIX", "MINGW_PREFIX"):
        value = os.environ.get(name)
        if value:
            candidates.append(Path(value) / "bin")
    for executable in ("g++", "x86_64-w64-mingw32-g++"):
        found = shutil.which(executable)
        if found:
            candidates.append(Path(found).parent)
    candidates.append(gui.parent)
    found_dirs: list[Path] = []
    for candidate in candidates:
        if candidate in found_dirs:
            continue
        if any(candidate.glob("*.dll")):
            found_dirs.append(candidate)
    return found_dirs


def stage_windows(backend: Path, gui: Path, output: Path) -> Path:
    folder = output / "PS5 Harness"
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    copy_binary(gui, folder / "PS5 Harness.exe")
    copy_binary(backend, folder / "ps5-harness.exe")

    copied_dlls: set[str] = set()
    for runtime in windows_runtime_dirs(gui):
        for pattern in WINDOWS_DLL_PATTERNS:
            for dll in runtime.glob(pattern):
                if dll.name not in copied_dlls and dll.is_file():
                    copy_binary(dll, folder / dll.name)
                    copied_dlls.add(dll.name)

    runtime_note = (
        "The MinGW runtime and curl/OpenSSL DLLs are copied beside the exe.\r\n"
        if copied_dlls
        else "Keep the MinGW runtime and curl/OpenSSL DLLs on PATH.\r\n"
    )
    write_text(
        folder / "README.txt",
        "PS5 Harness for Windows\r\n"
        "========================\r\n"
        "\r\n"
        "Double-click PS5 Harness.exe. It opens the native Win32 workspace and\r\n"
        "starts the local harness backend beside it.\r\n"
        "\r\n"
        "This is a native application. It does not use a browser, WebView or\r\n"
        "Electron. Pass extra harness options to PS5 Harness.exe on the command\r\n"
        "line if needed.\r\n"
        "\r\n"
        + runtime_note
        + "No PlayStation 5 is required.\r\n",
    )
    return folder


def stage_linux(backend: Path, gui: Path, output: Path) -> Path:
    folder = output / "ps5-harness"
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    copy_binary(gui, folder / "ps5-harness-desktop")
    copy_binary(backend, folder / "ps5-harness")
    write_text(
        folder / "launch.sh",
        "#!/bin/sh\n"
        "# Start the native GTK3 workspace. All arguments go to the desktop app.\n"
        "set -eu\n"
        'HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
        'exec "$HERE/ps5-harness-desktop" "$@"\n',
        executable=True,
    )
    write_text(
        folder / "ps5-harness.desktop",
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Version=1.0\n"
        "Name=PS5 Harness\n"
        "Comment=Native agent workspace and LAN compute mesh\n"
        "Terminal=false\n"
        "Categories=Development;Utility;\n"
        "StartupNotify=true\n"
        "Exec=sh -c 'd=$(dirname \"$0\"); d=${d#file://}; exec \"$d/launch.sh\"' %k\n",
        executable=True,
    )
    write_text(
        folder / "README.txt",
        "PS5 Harness for Linux\n"
        "=====================\n"
        "\n"
        "Run ./launch.sh, or open ps5-harness.desktop from your file manager.\n"
        "The window is GTK3; it does not use a browser, WebView or Electron.\n"
        "The harness backend runs in the background and stops with the window.\n"
        "\n"
        "The system needs GTK3, libcurl and OpenSSL runtime packages.\n"
        "No PlayStation 5 is required.\n",
    )
    return folder


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", help="harness backend executable")
    parser.add_argument("--gui", help="native desktop executable")
    parser.add_argument(
        "--output", default=str(DEFAULT_OUTPUT), help="staging directory"
    )
    parser.add_argument(
        "--platform",
        choices=("macos", "windows", "linux"),
        default=host_platform(),
        help="target folder layout (default: this host)",
    )
    args = parser.parse_args()

    backend = find_backend(args.backend)
    gui = find_gui(args.gui)
    output = Path(args.output).expanduser().resolve()
    if output.exists() and not output.is_dir():
        raise SystemExit(f"output path is not a directory: {output}")
    output.mkdir(parents=True, exist_ok=True)

    if args.platform == "macos":
        bundle = stage_macos(backend, gui, output)
        detail = "double-click it"
    elif args.platform == "windows":
        bundle = stage_windows(backend, gui, output)
        detail = "double-click PS5 Harness.exe"
    else:
        bundle = stage_linux(backend, gui, output)
        detail = "run launch.sh or open ps5-harness.desktop"
    print(f"staged: {bundle}")
    print(f"start:  {detail}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
