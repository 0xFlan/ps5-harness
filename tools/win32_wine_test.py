#!/usr/bin/env python3
"""Cross-build the Windows harness, desktop app and every Windows test from this
tree with MinGW-w64, then run the full Wine-capable test set under Wine.

Every object and binary is compiled into a fresh temporary directory, so the
proof never reuses a stale binary. The set matches the Windows `make test`
executables (including the Windows-only Win32 history and controls tests) plus
the native app's `--text-roundtrip` and `--smoke` checks. Tests run from a
staged `build/` directory layout because the desktop and history tests resolve
the backend and helper binaries from there.

Environment overrides:
  PS5H_WIN_CXX     MinGW-w64 C++ compiler (default x86_64-w64-mingw32-g++)
  PS5H_WIN_PREFIX  MinGW prefix with curl and OpenSSL static libraries
  WINE             Wine executable
  WINEPREFIX       Wine prefix (default ~/.cache/ps5h-win32-wineprefix)
  PS5H_KEEP_WIN_BUILD  keep the temporary build directory when non-empty/1
"""

from __future__ import annotations

import concurrent.futures
import hashlib
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

ROOT = Path(__file__).resolve().parent.parent

BUILD_FLAGS = [
    "-std=c++20",
    "-O2",
    "-g",
    "-Wall",
    "-Wextra",
    "-D_WIN32_WINNT=0x0602",
    "-DWIN32_LEAN_AND_MEAN",
    "-DNOMINMAX",
    "-DCURL_STATICLIB",
    "-include",
    "include/ps5h/platform.h",
    "-Werror",
    "-pthread",
]

GUI_LIBS = ["-mwindows", "-lcomctl32", "-lgdi32", "-luser32", "-lole32",
            "-lshell32"]

# Tests built from tests/<name>.cpp and linked with the production library
# objects. The order follows the Windows branch of `make test`.
SIMPLE_TESTS: List[Tuple[str, Optional[str]]] = [
    ("policy_surface_test", None),
    ("core_test", "core tests passed"),
    ("resources_test", "resources: all checks passed"),
    ("runtime_test", "runtime: all checks passed"),
    ("hardening_test", "hardening tests passed"),
    ("agents_test", "local agent tests passed"),
    ("skills_test", "skills tests passed"),
    ("memory_test", "memory_test: ok"),
    ("context_test", None),
    ("hooks_test", None),
    ("recall_test", None),
    ("subagent_test", None),
    ("acp_test", None),
    ("permissions_test", "permissions_test: ok"),
    ("recon_test", "recon tests passed"),
    ("mission_test", "mission tests passed"),
    ("session_test", "session_test: ok"),
    ("power_tools_test", "power_tools_test: ok"),
    ("stream_test", "stream_test: ok"),
    ("checkpoint_test", "checkpoint_test: ok"),
    ("web_tools_test", "web_tools_test: ok"),
    ("media_tools_test", "media_tools_test: ok"),
    ("console_ui_test", "console_ui_test: ok"),
    ("desktop_sessions_test", "desktop sessions: ok"),
    ("desktop_model_test", "desktop model: ok"),
    ("win32_history_test", "win32 history: ok"),
    ("federation_test", "federation_test: ok"),
    ("garlic_test", "garlic_test: ok"),
    ("compute_agent_test", "compute_agent_test: ok"),
    ("home_tile_test", "home_tile_test: ok"),
]

SPECIAL_TEST_SOURCES = [
    "server_test",
    "mcp_test",
    "mcp_fixture",
    "e2e_agent_test",
]


@dataclass
class TestCase:
    name: str
    executable: str
    args: Tuple[str, ...] = ()
    expect: Optional[str] = None
    timeout: int = 90
    check_smoke_log: bool = False


class ProofError(Exception):
    pass


def find_compiler() -> str:
    compiler = os.environ.get("PS5H_WIN_CXX", "x86_64-w64-mingw32-g++")
    resolved = shutil.which(compiler) if os.sep not in compiler else compiler
    if not resolved or not Path(resolved).is_file():
        raise ProofError(
            "cannot find the MinGW-w64 C++ compiler '" + compiler +
            "'; set PS5H_WIN_CXX")
    return str(resolved)


def find_win_prefix() -> Path:
    override = os.environ.get("PS5H_WIN_PREFIX")
    if override:
        candidates = [Path(override).expanduser()]
    else:
        candidates = [Path.home() / ".cache" / "ps5h-winbuild" / "prefix"]
    details = []
    for prefix in candidates:
        missing = []
        if not (prefix / "include" / "curl" / "curl.h").is_file():
            missing.append("include/curl/curl.h")
        lib_dirs = [d for d in (prefix / "lib", prefix / "lib64") if d.is_dir()]
        for library in ("libcurl.a", "libssl.a", "libcrypto.a"):
            if not any((directory / library).is_file()
                       for directory in lib_dirs):
                missing.append(library)
        if not missing:
            return prefix
        details.append(str(prefix) + " (missing " + ", ".join(missing) + ")")
    raise ProofError(
        "cannot find a MinGW-w64 prefix with curl and OpenSSL static "
        "libraries: " + "; ".join(details) +
        "; set PS5H_WIN_PREFIX to that prefix")


def write_failure(output: str, label: str) -> None:
    if output:
        sys.stderr.write(label + ":\n" + output)
        if not output.endswith("\n"):
            sys.stderr.write("\n")


def compile_one(compiler: str, flags: Sequence[str], source: str,
                object_path: Path, extra: Sequence[str]) -> None:
    command = [compiler] + list(flags) + list(extra) + [
        "-c", source, "-o", str(object_path)
    ]
    result = subprocess.run(command, cwd=str(ROOT), stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    if result.returncode != 0:
        raise ProofError(
            "compile failed: " + " ".join(command) + "\n" +
            (result.stdout or "") + (result.stderr or ""))


def link_binary(compiler: str, flags: Sequence[str],
                objects: Sequence[Path], output: Path,
                gui_flags: Sequence[str], libs: Sequence[str],
                extra: Sequence[str]) -> None:
    command = ([compiler] + list(flags) + [str(path) for path in objects] +
               ["-o", str(output)] + list(gui_flags) + list(libs) +
               list(extra))
    result = subprocess.run(command, cwd=str(ROOT), stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    if result.returncode != 0:
        raise ProofError(
            "link failed: " + " ".join(command) + "\n" +
            (result.stdout or "") + (result.stderr or ""))


@dataclass
class BuiltTree:
    binaries: Dict[str, Path] = field(default_factory=dict)
    object_count: int = 0


def build_tree(work: Path, compiler: str, prefix: Path) -> BuiltTree:
    obj_dir = work / "obj"
    bin_dir = work / "bin"
    prod_dir = obj_dir / "prod"
    e2e_dir = obj_dir / "e2e"
    test_dir = obj_dir / "tests"
    for directory in (prod_dir, e2e_dir, test_dir, bin_dir):
        directory.mkdir(parents=True)

    flags = list(BUILD_FLAGS) + [
        "-I" + str(ROOT / "include"),
        "-I" + str(prefix / "include"),
    ]
    lib_dirs = [d for d in (prefix / "lib", prefix / "lib64") if d.is_dir()]
    libs = ["-L" + str(directory) for directory in lib_dirs] + [
        "-lcurl", "-lssl", "-lcrypto", "-lbcrypt", "-lws2_32", "-liphlpapi",
        "-lcrypt32", "-pthread", "-static", "-static-libgcc",
        "-static-libstdc++",
    ]
    hooks = ["-DPS5H_TEST_HOOKS"]

    excluded = {"src/main.cpp", "src/local_model.cpp",
                "src/desktop_client.cpp"}
    lib_sources = sorted(
        path.relative_to(ROOT).as_posix()
        for path in (ROOT / "src").glob("*.cpp")
        if path.relative_to(ROOT).as_posix() not in excluded)

    jobs: List[Tuple[str, Path, List[str]]] = []
    for source in lib_sources:
        stem = Path(source).stem
        jobs.append((source, prod_dir / (stem + ".o"), []))
        jobs.append((source, e2e_dir / (stem + ".o"), hooks))
    jobs.extend([
        ("src/main.cpp", prod_dir / "main.o", []),
        ("src/main.cpp", e2e_dir / "main.o", hooks),
        ("src/desktop_client.cpp", prod_dir / "desktop_client.o", []),
        ("desktop/windows/main.cpp", prod_dir / "win32_desktop_prod.o", []),
        ("desktop/windows/main.cpp", test_dir / "win32_desktop_controls.o",
         hooks),
        ("desktop/windows/history_panel.cpp",
         prod_dir / "win32_history_panel.o", []),
        ("desktop/windows/history_flow.cpp",
         prod_dir / "win32_history_flow.o", []),
    ])
    for name, _ in SIMPLE_TESTS:
        jobs.append(("tests/" + name + ".cpp", test_dir / (name + ".o"), []))
    for name in SPECIAL_TEST_SOURCES:
        extra = hooks if name in ("server_test", "e2e_agent_test") else []
        jobs.append(("tests/" + name + ".cpp", test_dir / (name + ".o"),
                     extra))

    print("building Windows tests from source (" + str(len(jobs)) +
          " objects)...", flush=True)
    failures: List[ProofError] = []
    workers = min(8, os.cpu_count() or 4)
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        pending = [
            pool.submit(compile_one, compiler, flags, source, object_path,
                        extra)
            for source, object_path, extra in jobs
        ]
        for future in concurrent.futures.as_completed(pending):
            try:
                future.result()
            except ProofError as failure:
                failures.append(failure)
    if failures:
        failures.sort(key=lambda failure: str(failure))
        raise ProofError(
            str(len(failures)) + " compile job(s) failed; first failure:\n" +
            str(failures[0]))

    prod_lib = [prod_dir / (Path(source).stem + ".o")
                for source in lib_sources]
    prod_no_server = [
        prod_dir / (Path(source).stem + ".o")
        for source in lib_sources if Path(source).stem != "server"
    ]
    e2e_lib = [e2e_dir / (Path(source).stem + ".o")
               for source in lib_sources]
    test_obj = {name: test_dir / (name + ".o") for name, _ in SIMPLE_TESTS}
    test_obj.update(
        {name: test_dir / (name + ".o") for name in SPECIAL_TEST_SOURCES})
    desktop_common = [
        prod_dir / "desktop_client.o",
        prod_dir / "win32_history_panel.o",
        prod_dir / "win32_history_flow.o",
        prod_dir / "desktop_sessions.o",
        prod_dir / "desktop_model.o",
        prod_dir / "desktop_access.o",
        prod_dir / "json.o",
        prod_dir / "net.o",
        prod_dir / "paths.o",
        prod_dir / "platform.o",
    ]

    link_jobs: List[Tuple[str, List[Path], List[str], List[str], Path]] = []
    binaries: Dict[str, Path] = {}

    def add_link(name: str, objects: Sequence[Path],
                 gui: Sequence[str] = (), extra_libs: Sequence[str] = (),
                 output_name: Optional[str] = None) -> None:
        output = bin_dir / (output_name or (name + ".exe"))
        binaries[name] = output
        link_jobs.append((name, list(objects), list(gui),
                          list(extra_libs), output))

    add_link("harness", prod_lib + [prod_dir / "main.o"],
             output_name="harness.exe")
    add_link("harness_e2e", e2e_lib + [e2e_dir / "main.o"],
             output_name="harness_e2e.exe")
    add_link("ps5h-desktop",
             desktop_common + [prod_dir / "win32_desktop_prod.o"],
             gui=GUI_LIBS, output_name="ps5h-desktop.exe")
    add_link("ps5h-desktop-controls",
             desktop_common + [test_dir / "win32_desktop_controls.o"],
             gui=GUI_LIBS, output_name="ps5h-desktop-controls.exe")
    add_link("mcp_fixture",
             [test_obj["mcp_fixture"], prod_dir / "json.o"],
             output_name="mcp_fixture.exe")

    for name, _ in SIMPLE_TESTS:
        if name == "policy_surface_test":
            objects = [test_obj[name], prod_dir / "policy.o",
                       prod_dir / "net.o"]
        elif name == "win32_history_test":
            objects = (prod_lib + [prod_dir / "desktop_client.o",
                                   prod_dir / "win32_history_panel.o",
                                   prod_dir / "win32_history_flow.o",
                                   test_obj[name]])
        elif name in ("desktop_sessions_test", "desktop_model_test"):
            objects = prod_lib + [prod_dir / "desktop_client.o",
                                  test_obj[name]]
        else:
            objects = prod_lib + [test_obj[name]]
        extra = ["-lgdi32", "-luser32"] if name == "win32_history_test" else []
        add_link(name, objects, extra_libs=extra)

    add_link("server_test",
             prod_no_server + [e2e_dir / "server.o",
                               test_obj["server_test"]])
    add_link("mcp_test", prod_lib + [test_obj["mcp_test"]])
    add_link("e2e_agent_test", e2e_lib + [test_obj["e2e_agent_test"]])

    print("linking " + str(len(link_jobs)) + " Windows binaries...",
          flush=True)
    link_failures: List[ProofError] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        pending = [
            pool.submit(link_binary, compiler, flags, objects, output, gui,
                        libs, extra)
            for _, objects, gui, extra, output in link_jobs
        ]
        for future in concurrent.futures.as_completed(pending):
            try:
                future.result()
            except ProofError as failure:
                link_failures.append(failure)
    if link_failures:
        link_failures.sort(key=lambda failure: str(failure))
        raise ProofError(
            str(len(link_failures)) + " link job(s) failed; first failure:\n" +
            str(link_failures[0]))

    return BuiltTree(binaries=binaries, object_count=len(jobs))


def wine_env(wine: str) -> Dict[str, str]:
    env = os.environ.copy()
    env["WINEDEBUG"] = "-all"
    env["WINEDLLOVERRIDES"] = "mscoree,mshtml="
    path = Path(wine)
    root = path.parent.parent.parent
    frameworks = root / "frameworks"
    if frameworks.is_dir():
        libraries = [
            str(frameworks),
            str(frameworks / "GStreamer.framework" / "Versions" / "1.0" / "lib"),
            str(root / "engine" / "lib"),
        ]
        existing = env.get("DYLD_FALLBACK_LIBRARY_PATH")
        if existing:
            libraries.append(existing)
        env["DYLD_FALLBACK_LIBRARY_PATH"] = ":".join(libraries)
        framework_paths = [str(frameworks)]
        existing_frameworks = env.get("DYLD_FALLBACK_FRAMEWORK_PATH")
        if existing_frameworks:
            framework_paths.append(existing_frameworks)
        env["DYLD_FALLBACK_FRAMEWORK_PATH"] = ":".join(framework_paths)
    return env


def wine_candidates() -> List[str]:
    override = os.environ.get("WINE")
    if override:
        resolved = shutil.which(override) if os.sep not in override else override
        if not resolved or not Path(resolved).is_file():
            raise ProofError(
                "WINE points to an executable that does not exist: " + override)
        return [str(resolved)]
    found: List[str] = []
    for name in ("wine", "wine64"):
        resolved = shutil.which(name)
        if resolved:
            found.append(resolved)
    if sys.platform == "darwin":
        highball = (Path.home() / "Library" / "Application Support" /
                    "Highball" / "engines")
        if highball.is_dir():
            for root in sorted(highball.iterdir(),
                               key=lambda path: path.name, reverse=True):
                wine = root / "engine" / "bin" / "wine"
                if wine.is_file():
                    found.append(str(wine))
        crossover = Path(
            "/Applications/CrossOver.app/Contents/SharedSupport/CrossOver")
        wine = crossover / "bin" / "wine"
        if wine.is_file():
            found.append(str(wine))
    unique: List[str] = []
    for candidate in found:
        if candidate not in unique:
            unique.append(candidate)
    return unique


def wine_version_key(version: str) -> Tuple[int, ...]:
    match = re.search(r"wine-([0-9]+(?:\.[0-9]+)*)", version, re.IGNORECASE)
    if match is None:
        return ()
    return tuple(int(part) for part in match.group(1).split("."))


def find_wine() -> Tuple[str, str, Dict[str, str]]:
    working = []
    for candidate in wine_candidates():
        env = wine_env(candidate)
        try:
            result = subprocess.run([candidate, "--version"], env=env,
                                    stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, text=True,
                                    timeout=30)
        except (OSError, subprocess.TimeoutExpired):
            continue
        version = (result.stdout or result.stderr).strip()
        if result.returncode == 0 and "wine" in version.lower():
            working.append((wine_version_key(version), candidate, version, env))
    if not working:
        raise ProofError(
            "no working Wine executable found; set WINE to a Wine binary")
    working.sort(key=lambda item: (item[0], item[1]), reverse=True)
    _, candidate, version, env = working[0]
    return candidate, version, env


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def windows_path(path: Path) -> str:
    # Wine maps drive Z: to the host filesystem root. Use a drive-absolute
    # Windows path for environment values so Windows code does not depend on
    # its current drive or on unix path syntax.
    return "Z:" + path.resolve().as_posix()


def test_cases() -> List[TestCase]:
    cases: List[TestCase] = []
    for name, expect in SIMPLE_TESTS:
        timeout = 120 if name in (
            "desktop_sessions_test", "desktop_model_test",
            "win32_history_test") else 90
        cases.append(TestCase(name, "build/" + name + ".exe",
                              expect=expect, timeout=timeout))
    cases.extend([
        TestCase("mcp_test", "build/mcp_test.exe",
                 args=("build\\mcp_fixture.exe",), expect="mcp_test: ok",
                 timeout=120),
        TestCase("server_test", "build/server_test.exe",
                 expect="server_test: ok", timeout=120),
        TestCase("ps5h-desktop-controls --controls-test",
                 "build/ps5h-desktop-controls.exe",
                 args=("--controls-test",),
                 expect="windows controls: ok", timeout=180),
        TestCase("ps5h-desktop --text-roundtrip",
                 "build/ps5h-desktop.exe",
                 args=("--text-roundtrip",),
                 expect="windows text roundtrip: ok", timeout=60),
        TestCase("ps5h-desktop --smoke", "build/ps5h-desktop.exe",
                 args=("--smoke",), expect="desktop smoke: ok",
                 timeout=120, check_smoke_log=True),
        TestCase("e2e_agent_test", "build/e2e_agent_test.exe",
                 expect="e2e provider tests passed", timeout=180),
    ])
    return cases


def run_process(command: Sequence[str], cwd: Path, env: Dict[str, str],
                timeout: int) -> Tuple[int, str, str, bool]:
    with tempfile.TemporaryFile() as stdout_file, \
            tempfile.TemporaryFile() as stderr_file:
        process = subprocess.Popen(
            list(command), cwd=str(cwd), env=env, stdout=stdout_file,
            stderr=stderr_file, start_new_session=True)
        timed_out = False
        try:
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            timed_out = True
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError, OSError):
                process.kill()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        stdout_file.seek(0)
        stderr_file.seek(0)
        stdout = stdout_file.read().decode("utf-8", "replace")
        stderr = stderr_file.read().decode("utf-8", "replace")
        return process.returncode, stdout, stderr, timed_out


def stage_tree(work: Path, tree: BuiltTree) -> Path:
    run_dir = work / "run"
    binary_dir = run_dir / "build"
    binary_dir.mkdir(parents=True)
    for binary in tree.binaries.values():
        destination = binary_dir / binary.name
        try:
            # Hard links avoid a second copy of every statically linked test
            # binary in the temporary build tree.
            os.link(binary, destination)
        except OSError:
            shutil.copy2(binary, destination)
    return run_dir


def resolve_wineprefix() -> Path:
    prefix = os.environ.get("WINEPREFIX")
    if not prefix:
        cache = Path(os.environ.get(
            "XDG_CACHE_HOME", str(Path.home() / ".cache")))
        prefix = str(cache / "ps5h-win32-wineprefix")
    return Path(prefix).expanduser()


def c_drive_path(prefix: Path) -> Optional[Path]:
    drive = prefix / "drive_c"
    link = prefix / "dosdevices" / "c:"
    if link.exists():
        return link.resolve()
    return drive if drive.is_dir() else None


def temp_state_dirs(prefix: Path) -> List[Path]:
    drive = c_drive_path(prefix)
    if drive is None:
        return []
    dirs = [drive / "ps5h"]
    users = drive / "users"
    if users.is_dir():
        for temp in users.glob("*/AppData/Local/Temp"):
            if temp.is_dir():
                dirs.append(temp)
    return dirs


def snapshot_temp_state(prefix: Path) -> Dict[Path, Optional[set]]:
    snapshot: Dict[Path, Optional[set]] = {}
    drive = c_drive_path(prefix)
    if drive is None:
        return snapshot
    root = drive / "ps5h"
    snapshot[root] = ({p.name for p in root.iterdir()}
                      if root.is_dir() else None)
    for temp in temp_state_dirs(prefix):
        if temp.name == "Temp" and temp.is_dir():
            snapshot[temp] = {p.name for p in temp.iterdir()
                              if p.name.startswith("ps5h")}
    return snapshot


def cleanup_temp_state(prefix: Path,
                       snapshot: Dict[Path, Optional[set]]) -> None:
    # Remove only test state created by this run: entries under the shared
    # helper root C:/ps5h and ps5h-* entries in the Wine user Temp folders.
    # Existing files from earlier runs or other apps stay untouched.
    drive = c_drive_path(prefix)
    if drive is None:
        return
    root = drive / "ps5h"
    if root not in snapshot:
        snapshot[root] = None
    for temp in temp_state_dirs(prefix):
        if temp.name == "Temp" and temp not in snapshot:
            snapshot[temp] = set()
    for directory, existing in snapshot.items():
        if not directory.is_dir():
            continue
        try:
            entries = list(directory.iterdir())
        except OSError:
            continue
        is_temp = directory.name == "Temp"
        for entry in entries:
            if is_temp and not entry.name.startswith("ps5h"):
                continue
            if existing is not None and entry.name in existing:
                continue
            try:
                if entry.is_dir() and not entry.is_symlink():
                    shutil.rmtree(entry, ignore_errors=True)
                else:
                    entry.unlink()
            except OSError:
                pass
        if directory == root and existing is None:
            try:
                directory.rmdir()
            except OSError:
                pass


def run_tests(work: Path, run_dir: Path, wine: str, version: str,
              env: Dict[str, str]) -> None:
    prefix = str(resolve_wineprefix())
    Path(prefix).parent.mkdir(parents=True, exist_ok=True)
    env["WINEPREFIX"] = prefix

    print("wine: " + wine + " (" + version + ")")
    print("prefix: " + prefix)
    cases = test_cases()
    passed: List[Tuple[str, str]] = []
    failed: List[str] = []
    for index, case in enumerate(cases, 1):
        slug = re.sub(r"[^A-Za-z0-9_.-]+", "-", case.name).strip("-")
        home = work / "homes" / (str(index) + "-" + slug)
        home.mkdir(parents=True)
        case_env = {
            key: value for key, value in env.items()
            if not key.startswith("PS5H_")
        }
        case_env["PS5H_HOME"] = windows_path(home)
        command = [wine, case.executable] + list(case.args)
        print("[%d/%d] %s" % (index, len(cases), case.name), flush=True)
        returncode, stdout, stderr, timed_out = run_process(
            command, run_dir, case_env, case.timeout)
        if stdout:
            sys.stdout.write(stdout)
            if not stdout.endswith("\n"):
                sys.stdout.write("\n")
            sys.stdout.flush()
        if stderr:
            sys.stderr.write(stderr)
            if not stderr.endswith("\n"):
                sys.stderr.write("\n")
            sys.stderr.flush()

        problems: List[str] = []
        if timed_out:
            problems.append("timed out after " + str(case.timeout) +
                            " seconds")
        elif returncode != 0:
            problems.append("exited with code " + str(returncode))
        if case.expect is not None and case.expect not in stdout:
            problems.append("missing pass line containing '" + case.expect +
                            "'")
        if case.check_smoke_log and not problems:
            log_path = home / ".ps5h" / "desktop.log"
            if not log_path.is_file():
                problems.append("backend did not write " + str(log_path))
            else:
                log_text = log_path.read_text(encoding="utf-8",
                                              errors="replace")
                if "desktop API listening on 127.0.0.1" not in log_text:
                    problems.append(
                        "backend log has no loopback listener line")
        if problems:
            failed.append(case.name)
            message = "FAIL " + case.name + ": " + "; ".join(problems)
            sys.stderr.write(message + "\n")
            sys.stderr.flush()
            if not stdout and not stderr:
                sys.stderr.write("no console output from " +
                                 " ".join(command) + "\n")
        else:
            lines = [line.strip() for line in stdout.splitlines()
                     if line.strip()]
            result_line = lines[-1] if lines else "(no console output)"
            passed.append((case.name, result_line))

    print("results (" + str(len(passed)) + " passed, " + str(len(failed)) +
          " failed):")
    for name, line in passed:
        print("  PASS " + name + ": " + line)
    for name in failed:
        print("  FAIL " + name)
    if failed:
        raise ProofError(
            str(len(failed)) + " of " + str(len(cases)) +
            " Wine tests failed: " + ", ".join(failed))


def main() -> int:
    work = Path(tempfile.mkdtemp(prefix="ps5h-win32-wine-"))
    keep = os.environ.get("PS5H_KEEP_WIN_BUILD") not in (None, "", "0")
    try:
        compiler = find_compiler()
        prefix = find_win_prefix()
        print("compiler: " + compiler)
        print("win prefix: " + str(prefix))
        tree = build_tree(work, compiler, prefix)
        print("objects compiled: " + str(tree.object_count))
        for name in sorted(tree.binaries):
            binary = tree.binaries[name]
            print("sha256 " + sha256(binary) + "  " + binary.name)
        wine, version, env = find_wine()
        prefix = resolve_wineprefix()
        snapshot = snapshot_temp_state(prefix)
        run_dir = stage_tree(work, tree)
        try:
            run_tests(work, run_dir, wine, version, env)
        finally:
            cleanup_temp_state(prefix, snapshot)
        print("win32 wine test: ok")
        return 0
    except ProofError as failure:
        sys.stderr.write("win32 wine test: " + str(failure) + "\n")
        return 1
    finally:
        if keep and work.exists():
            print("kept build directory: " + str(work))
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
