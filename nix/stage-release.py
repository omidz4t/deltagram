#!/usr/bin/env python3
"""Stage the current GUI/Core release and its Nix runtime for single-file packaging."""
import argparse
import importlib.util
import os
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = Path(os.environ.get("DELTA_TEL_DATA", ROOT / "data"))
RELEASE = Path(os.environ.get("RELEASE_DIR", DATA / "tdesktop-release"))
TARGET = Path(os.environ.get("CARGO_TARGET_DIR", DATA / "cargo-target"))
DEST = DATA / "release-stage"
FILE_PICKER_PLUGIN = Path("telegram-plugins/platformthemes/libqxdgdesktopportal.so")
_HELPER = importlib.util.spec_from_file_location(
    "build_provenance", Path(__file__).with_name("build-provenance.py"))
PROVENANCE = importlib.util.module_from_spec(_HELPER)
_HELPER.loader.exec_module(PROVENANCE)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target, follow_symlinks=True)
    target.chmod(target.stat().st_mode | 0o200)


def writable_tree(root):
    """Make disposable copies writable without changing immutable Nix inputs."""
    for path in [root, *root.rglob('*')]:
        if not path.is_symlink():
            path.chmod(path.stat().st_mode | (0o700 if path.is_dir() else 0o200))


def dependencies(binary, destination):
    listing = output("ldd", str(binary))
    if "not found" in listing:
        raise RuntimeError(f"Unresolved runtime dependency of {binary}:\n{listing}")
    for library in re.findall(r"(?:=>\s+|^\s*)(/\S+)\s+\(", listing, re.MULTILINE):
        path = Path(library)
        copy(path, destination / path.name)


def finalize_staged_elf(binary, lib):
    subprocess.run(["strip", "--strip-unneeded", str(binary)], check=True)
    if binary.name.startswith("ld-linux"):
        return
    for needed in output("patchelf", "--print-needed", str(binary)).splitlines():
        if needed.startswith("/"):
            subprocess.run(["patchelf", "--replace-needed", needed,
                            Path(needed).name, str(binary)], check=True)
    relative = os.path.relpath(lib, binary.parent)
    subprocess.run(["patchelf", "--set-rpath", "$ORIGIN/" + relative, str(binary)], check=True)


def stage(allow_test_api=False, fast=False):
    # Bind packaging to the GUI that was actually stripped in this mode. A
    # CMake cache flipped to OFF is not evidence that the binary is production.
    PROVENANCE.verify_stage_release(RELEASE, allow_test_api=allow_test_api)
    gui = RELEASE / "bin/deltagram.stripped"
    core_rpc = TARGET / "debug/deltachat-rpc-server"
    sidecar = RELEASE / "bin" / PROVENANCE.SIDECAR_NAME
    for required in (gui, core_rpc, RELEASE / "bin/deltagram.version", sidecar):
        if not required.is_file():
            raise SystemExit(f"Missing release input: {required}. Build the release first.")
    lib = DEST / "telegram-lib"
    if (fast and (DEST / ".staged-ready").is_file() and lib.is_dir()
            and (DEST / FILE_PICKER_PLUGIN).is_file()
            and (DEST / "deltachat-rpc-server").is_file() and not (lib / "rpc-rt").exists()):
        copy(gui, DEST / "Telegram")
        copy(RELEASE / "bin/deltagram.version", DEST / "deltagram.version")
        copy(sidecar, DEST / PROVENANCE.SIDECAR_NAME)
        copy(core_rpc, DEST / "deltachat-rpc-server")
        (DEST / "deltachat-rpc-server").chmod(0o755)
        stickers_src = ROOT / "assets/built-in-stickers"
        stickers_dst = DEST / "built-in-stickers"
        if stickers_src.is_dir() and not stickers_dst.is_dir():
            shutil.copytree(stickers_src, stickers_dst, symlinks=False)
        finalize_staged_elf(DEST / "Telegram", lib)
        print(f"Fast-staged current release in {DEST}")
        return
    # This directory is disposable packaging output, never an incremental tree.
    if DEST.exists():
        writable_tree(DEST)
        shutil.rmtree(DEST)
    lib.mkdir(parents=True)
    copy(gui, DEST / "Telegram")
    copy(RELEASE / "bin/deltagram.version", DEST / "deltagram.version")
    copy(sidecar, DEST / PROVENANCE.SIDECAR_NAME)
    stickers_src = ROOT / "assets/built-in-stickers"
    if stickers_src.is_dir():
        shutil.copytree(stickers_src, DEST / "built-in-stickers", symlinks=False)
    dependencies(gui, lib)
    loader = Path(output("patchelf", "--print-interpreter", str(gui)))
    copy(loader, lib / "ld-linux-x86-64.so.2.real")
    copy(core_rpc, DEST / "deltachat-rpc-server")
    (DEST / "deltachat-rpc-server").chmod(0o755)
    subprocess.run(["cc", "-shared", "-fPIC", "-Os", str(ROOT / "nix/spawnfix.c"),
                    "-ldl", "-o", str(lib / "libspawnfix.so")], check=True)
    dependencies(lib / "libspawnfix.so", lib)
    subprocess.run(["cc", "-shared", "-fPIC", "-Os", str(ROOT / "nix/webkitfix.c"),
                    "-ldl", "-o", str(lib / "libwebkitfix.so")], check=True)
    dependencies(lib / "libwebkitfix.so", lib)
    plugins = Path(output("pkg-config", "--variable=libdir", "Qt6Core")) / "qt-6/plugins"
    plugin_roots = [plugins] + [Path(p) for p in os.environ.get(
        "DELTA_TEL_EXTRA_QT_PLUGIN_ROOTS", "").split(":") if p]
    for plugin_root in plugin_roots:
        for category in ("platforms", "platformthemes", "platforminputcontexts", "xcbglintegrations",
                         "wayland-shell-integration", "wayland-decoration-client",
                         "wayland-graphics-integration-client",
                         "imageformats", "iconengines", "styles", "multimedia", "tls"):
            for plugin in sorted((plugin_root / category).glob("*.so")):
                # Use one camera backend rather than bundling a second media stack.
                if category == "multimedia" and plugin.name != "libffmpegmediaplugin.so":
                    continue
                if category == "platformthemes" and plugin.name != FILE_PICKER_PLUGIN.name:
                    continue
                copy(plugin, DEST / "telegram-plugins" / category / plugin.name)
                dependencies(plugin, lib)
    if not (DEST / FILE_PICKER_PLUGIN).is_file():
        raise SystemExit("Required Qt desktop portal plugin missing")
    if not (DEST / "telegram-plugins/multimedia/libffmpegmediaplugin.so").is_file():
        raise SystemExit("Required Qt camera backend missing")
    if not (DEST / "telegram-plugins/tls/libqopensslbackend.so").is_file():
        raise SystemExit("Required Qt TLS backend missing")
    for name in ("jpeg", "webp", "svg"):
        if not (DEST / f"telegram-plugins/imageformats/libq{name}.so").is_file():
            raise SystemExit(f"Required Qt image codec missing: {name}")
    pipewire = Path(output("pkg-config", "--variable=libdir", "libpipewire-0.3"))
    for source, name in ((pipewire / "spa-0.2", "spa-0.2"),
                         (pipewire / "pipewire-0.3", "pipewire-0.3"),
                         (pipewire.parent / "share/pipewire", "pipewire-conf")):
        if not source.is_dir():
            raise SystemExit(f"Missing PipeWire runtime: {source}")
        shutil.copytree(source, lib / name, symlinks=False)
        writable_tree(lib / name)
        for plugin in (lib / name).rglob("*.so"):
            dependencies(plugin, lib)
    # Keep license notices alongside the embedded components.
    copy(ROOT / "tdesktop/LICENSE", DEST / "licenses/Telegram-LICENSE")
    copy(ROOT / "tdesktop/LEGAL", DEST / "licenses/Telegram-LEGAL")
    core_license = ROOT / "licenses/Core-LICENSE"
    if not core_license.is_file():
        core_license = ROOT / "context/core/LICENSE"
    copy(core_license, DEST / "licenses/Core-LICENSE")
    copy(ROOT / "licenses/ZXing-LICENSE", DEST / "licenses/ZXing-LICENSE")
    copy(ROOT / "licenses/TDLib-LICENSE", DEST / "licenses/TDLib-LICENSE")
    elf_binaries = []
    for binary in DEST.rglob("*"):
        if not binary.is_file() or binary.name == "deltachat-rpc-server":
            continue
        with binary.open("rb") as stream:
            if stream.read(4) == b"\x7fELF":
                elf_binaries.append(binary)
    import concurrent.futures
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        list(pool.map(lambda p: finalize_staged_elf(p, lib), elf_binaries))
    (DEST / ".staged-ready").write_text("ok\n")
    print(f"Staged current release in {DEST}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--allow-test-api",
        action="store_true",
        help="Stage a test-API validation package. Publish paths must not set this.",
    )
    parser.add_argument(
        "--fast",
        action="store_true",
        help="Reuse cached runtime libraries in release-stage and only refresh app binaries.",
    )
    args = parser.parse_args()
    stage(allow_test_api=args.allow_test_api, fast=args.fast)
