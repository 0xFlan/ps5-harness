#!/usr/bin/env python3
"""Stage a double-clickable PS5 Harness folder for the host OS.

The harness itself is a single executable. This script only adds a launcher
that starts it with --desktop, plus the small metadata each desktop expects.
It does not bundle Homebrew, MSYS2 or system libraries.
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


def find_binary(explicit: Optional[str]) -> Path:
    if explicit:
        path = Path(explicit).expanduser().resolve()
        if path.is_file():
            return path
        raise SystemExit(f"harness binary not found: {path}")
    if sys.platform.startswith("win"):
        candidates = ["build/harness.exe", "build/ps5-harness.exe",
                      "build/harness", "build/ps5-harness"]
    else:
        candidates = ["build/harness", "build/ps5-harness",
                      "build/harness.exe", "build/ps5-harness.exe"]
    for relative in candidates:
        path = REPO_ROOT / relative
        if path.is_file():
            return path
    raise SystemExit(
        "harness binary not found. Build it first with `make host` "
        "(expected build/harness or build/harness.exe)."
    )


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


def stage_macos(binary: Path, output: Path) -> Path:
    app = output / "PS5 Harness.app"
    if app.exists():
        shutil.rmtree(app)
    contents = app / "Contents"
    macos = contents / "MacOS"
    resources = contents / "Resources"
    macos.mkdir(parents=True, exist_ok=True)
    resources.mkdir(parents=True, exist_ok=True)

    copy_binary(binary, macos / "ps5-harness")
    launcher = macos / "PS5Harness"
    write_text(
        launcher,
        "#!/bin/sh\n"
        "# Start the harness in desktop mode. All arguments go to the harness.\n"
        "set -eu\n"
        'HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
        'if [ ! -x "$HERE/ps5-harness" ]; then\n'
        '  echo "PS5 Harness: the harness binary is missing from the app bundle." >&2\n'
        '  echo "Rebuild the bundle with: python3 tools/build_desktop.py" >&2\n'
        "  exit 1\n"
        "fi\n"
        'exec "$HERE/ps5-harness" --desktop "$@"\n',
        executable=True,
    )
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
  <key>NSPrincipalClass</key>
  <string>NSApplication</string>
</dict>
</plist>
""",
    )
    write_text(contents / "PkgInfo", "APPL????\n")
    return app


def stage_windows(binary: Path, output: Path) -> Path:
    folder = output / "PS5 Harness"
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    destination = folder / "ps5-harness.exe"
    shutil.copy2(binary, destination)
    write_text(
        folder / "Launch.cmd",
        "@echo off\r\n"
        "setlocal\r\n"
        'set "HERE=%~dp0"\r\n'
        'if not exist "%HERE%ps5-harness.exe" (\r\n'
        "  echo PS5 Harness: the harness binary is missing from this folder.\r\n"
        "  echo Rebuild it from the repo with: python tools\\build_desktop.py\r\n"
        "  pause\r\n"
        "  exit /b 1\r\n"
        ")\r\n"
        '"%HERE%ps5-harness.exe" --desktop %*\r\n'
        "if errorlevel 1 pause\r\n",
    )
    write_text(
        folder / "README.txt",
        "PS5 Harness for Windows\r\n"
        "========================\r\n"
        "\r\n"
        "Double-click Launch.cmd. It starts the local workspace in a browser\r\n"
        "app window and passes any extra arguments to ps5-harness.exe.\r\n"
        "\r\n"
        "This folder contains only the harness executable. It still needs the\r\n"
        "same system DLLs as the host build, normally libcurl and OpenSSL from\r\n"
        "MSYS2 MinGW-w64. Keep their bin directory on PATH.\r\n"
        "\r\n"
        "No PlayStation 5 is required.\r\n",
    )
    return folder


def stage_linux(binary: Path, output: Path) -> Path:
    folder = output / "ps5-harness"
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    destination = folder / "ps5-harness"
    copy_binary(binary, destination)
    launcher = folder / "launch.sh"
    write_text(
        launcher,
        "#!/bin/sh\n"
        "# Start the harness in desktop mode. All arguments go to the harness.\n"
        "set -eu\n"
        'HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
        'if [ ! -x "$HERE/ps5-harness" ]; then\n'
        '  echo "PS5 Harness: the harness binary is missing from this folder." >&2\n'
        "  exit 1\n"
        "fi\n"
        'exec "$HERE/ps5-harness" --desktop "$@"\n',
        executable=True,
    )
    write_text(
        folder / "ps5-harness.desktop",
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Version=1.0\n"
        "Name=PS5 Harness\n"
        "Comment=Local agent workspace and LAN compute mesh\n"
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
        "Mark the desktop file as trusted if your desktop asks.\n"
        "\n"
        "This folder contains only the harness executable. It still needs the\n"
        "same system libraries as the host build, normally libcurl and OpenSSL\n"
        "(for example libcurl4 and libssl3).\n"
        "\n"
        "No PlayStation 5 is required.\n",
    )
    return folder


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--binary",
        help="harness executable to stage (default: build/harness or build/harness.exe)",
    )
    parser.add_argument(
        "--output",
        default=str(DEFAULT_OUTPUT),
        help=f"staging directory (default: {DEFAULT_OUTPUT})",
    )
    parser.add_argument(
        "--platform",
        choices=("macos", "windows", "linux"),
        default=host_platform(),
        help="target folder layout (default: this host)",
    )
    args = parser.parse_args()

    binary = find_binary(args.binary)
    output = Path(args.output).expanduser().resolve()
    if output.exists() and not output.is_dir():
        raise SystemExit(f"output path is not a directory: {output}")
    output.mkdir(parents=True, exist_ok=True)

    if args.platform == "macos":
        bundle = stage_macos(binary, output)
        detail = "drag it to Applications or double-click it"
    elif args.platform == "windows":
        bundle = stage_windows(binary, output)
        detail = "double-click Launch.cmd"
    else:
        bundle = stage_linux(binary, output)
        detail = "run launch.sh or open ps5-harness.desktop"

    print(f"staged: {bundle}")
    print(f"start:  {detail}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
