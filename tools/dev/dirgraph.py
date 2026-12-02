#!/usr/bin/env python3
"""Check wui_tk source and public header include edges against the module DAG."""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
from pathlib import Path

RANKS = {
    "base": 1,
    "scene": 2,
    "font": 3,
    "render": 4,
    "ui": 4,
    "host": 5,
    "host/sdl3": 6,
    "host/yasl": 6,
    "app": 7,
}

ALLOWED_DEPENDENCIES = {
    "base": set(),
    "scene": {"base"},
    "font": {"scene", "base"},
    "render": {"font", "scene", "base"},
    "ui": {"font", "scene", "base"},
    "host": {"ui", "render", "scene", "base"},
    "host/sdl3": {"host", "ui", "render", "font", "scene", "base"},
    "host/yasl": {"host", "ui", "render", "font", "scene", "base"},
    "app": {"host/sdl3", "host/yasl", "host", "ui", "render", "font", "scene", "base"},
}

PUBLIC_HEADER_MODULES = {
    "wui_tk/version.h": "base",
    "wui_tk/types.h": "base",
    "wui_tk/str.h": "base",
    "wui_tk/color.h": "base",
    "wui_tk/geom.h": "base",
    "wui_tk/arena.h": "base",
    "wui_tk/handle.h": "base",
    "wui_tk/damage.h": "base",
    "wui_tk/png.h": "base",
    "wui_tk/unicode.h": "base",
    "wui_tk/platform.h": "base",
    "wui_tk/file_dialog.h": "base",
    "wui_tk/input.h": "base",
    "wui_tk/palette.h": "scene",
    "wui_tk/anim.h": "scene",
    "wui_tk/scene.h": "scene",
    "wui_tk/font.h": "font",
    "wui_tk/icons.h": "font",
    "wui_tk/gpu.h": "render",
    "wui_tk/render.h": "render",
    "wui_tk/grid.h": "render",
    "wui_tk/ui.h": "ui",
    "wui_tk/imm.h": "ui",
    "wui_tk/css.h": "ui",
    "wui_tk/look.h": "ui",
    "wui_tk/view.h": "ui",
    "wui_tk/widgets.h": "ui",
    "wui_tk/accessibility.h": "ui",
    "wui_tk/chrome.h": "ui",
    "wui_tk/audit.h": "ui",
    "wui_tk/script.h": "ui",
    "wui_tk/host_sdl3.h": "host/sdl3",
    "wui_tk/dialog.h": "host/sdl3",
    "wui_tk/host_yasl.h": "host/yasl",
    "wui_tk/host_yasl_inspector.h": "host/yasl",
    "wui_tk/host_yasl_testing.h": "host/yasl",
    "wui_tk/app.h": "app",
}

PRIVATE_HEADER_SUFFIXES = ("internal.h",)
PRIVATE_EXACT = {
    "font/font5x7.h",
    "render/cpu/blend.h",
    "render/cpu/cell_cache.h",
    "render/cpu/decor.h",
    "render/cpu/isa.h",
    "render/cpu/kernels.h",
    "render/cpu/pair_lut.h",
    "render/cpu/pool.h",
    "render/cpu/raster.h",
    "render/gpu/grid_build.h",
    "render/gpu/metal/metal_shader_source.h",
    "render/gpu/vulkan/vulkan_grid_shaders_spv.h",
    "render/gpu/vulkan/vulkan_shaders_spv.h",
}

YASL_LIBRARIES = {"host/yasl"}
YASL_PREFIX = "yasl/"
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*["<]([^">]+)[">]')
SOURCE_SUFFIXES = {".c", ".h", ".hpp", ".m", ".mm"}


def module_for_src(path: str) -> str | None:
    for mod in sorted(RANKS.keys(), key=len, reverse=True):
        if path == mod or path.startswith(mod + "/"):
            return mod
    return None


def resolve_src_include(
    source: Path, included: str, src: Path, src_files: set[str]
) -> str | None:
    for candidate in (source.parent / included, src / included):
        try:
            rel = candidate.resolve().relative_to(src.resolve()).as_posix()
        except ValueError:
            continue
        if rel in src_files:
            return rel
    return None


def resolve_public_include(
    included: str, include_dir: Path | None, inc_files: set[str]
) -> str | None:
    if included in PUBLIC_HEADER_MODULES:
        return included
    if include_dir is not None and included in inc_files:
        return included
    return None


def is_private_src_header(target: str) -> bool:
    name = Path(target).name
    parts = Path(target).parts
    if name in PRIVATE_HEADER_SUFFIXES or name.endswith("_internal.h"):
        return True
    if "internal" in parts:
        return True
    if target in PRIVATE_EXACT:
        return True
    return False


def is_private_violation(source: str, target: str) -> bool:
    if not is_private_src_header(target):
        return False
    parts = Path(target).parts
    if "internal" in parts:
        owner = "/".join(parts[: parts.index("internal")])
    elif target in PRIVATE_EXACT:
        owner = module_for_src(target) or Path(target).parent.as_posix()
    else:
        owner = Path(target).parent.as_posix()
    return not (source == owner or source.startswith(owner + "/"))


def scan(src: Path, include_dir: Path | None = None) -> list[str]:
    errors: list[str] = []
    src_files = {p.relative_to(src).as_posix() for p in src.rglob("*") if p.is_file()}
    inc_files: set[str] = set()
    if include_dir is not None and include_dir.is_dir():
        inc_files = {
            p.relative_to(include_dir).as_posix()
            for p in include_dir.rglob("*")
            if p.is_file()
        }

    for source in sorted(
        p for p in src.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES
    ):
        rel = source.relative_to(src).as_posix()
        source_mod = module_for_src(rel)
        if source_mod is None:
            continue
        source_rank = RANKS[source_mod]
        for number, line in enumerate(
            source.read_text(errors="replace").splitlines(), 1
        ):
            match = INCLUDE_RE.match(line)
            if not match:
                continue
            inc_name = match.group(1)
            if inc_name.startswith(YASL_PREFIX) and source_mod not in YASL_LIBRARIES:
                errors.append(f"{rel}:{number}: {source_mod} may not include yasl: {inc_name}")

            target_src = resolve_src_include(source, inc_name, src, src_files)
            if target_src is not None:
                target_mod = module_for_src(target_src)
                if target_mod is not None:
                    target_rank = RANKS[target_mod]
                    if target_rank > source_rank:
                        errors.append(
                            f"{rel}:{number}: rank {source_rank} ({source_mod}) includes "
                            f"rank {target_rank} ({target_mod}): {target_src}"
                        )
                    if (
                        source_mod != target_mod
                        and target_mod not in ALLOWED_DEPENDENCIES[source_mod]
                    ):
                        errors.append(
                            f"{rel}:{number}: {source_mod} may not use {target_mod}: {target_src}"
                        )
                if is_private_violation(rel, target_src):
                    errors.append(f"{rel}:{number}: includes private header {target_src}")
                continue

            target_pub = resolve_public_include(inc_name, include_dir, inc_files)
            if target_pub is not None and target_pub in PUBLIC_HEADER_MODULES:
                target_mod = PUBLIC_HEADER_MODULES[target_pub]
                if (
                    source_mod != target_mod
                    and target_mod not in ALLOWED_DEPENDENCIES[source_mod]
                ):
                    errors.append(
                        f"{rel}:{number}: {source_mod} may not use {target_mod} header: {target_pub}"
                    )

    if include_dir is not None and include_dir.is_dir():
        for header in sorted(
            p for p in include_dir.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES
        ):
            rel = header.relative_to(include_dir).as_posix()
            source_mod = PUBLIC_HEADER_MODULES.get(rel)
            for number, line in enumerate(
                header.read_text(errors="replace").splitlines(), 1
            ):
                match = INCLUDE_RE.match(line)
                if not match:
                    continue
                inc_name = match.group(1)
                if inc_name.startswith(YASL_PREFIX):
                    errors.append(
                        f"include/{rel}:{number}: public header may not include yasl: {inc_name}"
                    )
                if inc_name in src_files:
                    errors.append(
                        f"include/{rel}:{number}: public header may not include internal src header: {inc_name}"
                    )
                if source_mod is not None and inc_name in PUBLIC_HEADER_MODULES:
                    target_mod = PUBLIC_HEADER_MODULES[inc_name]
                    if (
                        source_mod != target_mod
                        and target_mod not in ALLOWED_DEPENDENCIES[source_mod]
                    ):
                        errors.append(
                            f"include/{rel}:{number}: {source_mod} header may not use "
                            f"{target_mod} header: {inc_name}"
                        )
    return errors


def find_cycles(src: Path) -> list[str]:
    src_files = {p.relative_to(src).as_posix() for p in src.rglob("*") if p.is_file()}
    graph: dict[str, set[str]] = {}
    for source in sorted(
        p for p in src.rglob("*") if p.is_file() and p.suffix in SOURCE_SUFFIXES
    ):
        rel = source.relative_to(src).as_posix()
        source_mod = module_for_src(rel)
        if source_mod is None:
            continue
        for line in source.read_text(errors="replace").splitlines():
            match = INCLUDE_RE.match(line)
            if not match:
                continue
            inc_name = match.group(1)
            target_src = resolve_src_include(source, inc_name, src, src_files)
            target_mod = module_for_src(target_src) if target_src else None
            if target_mod is None and inc_name in PUBLIC_HEADER_MODULES:
                target_mod = PUBLIC_HEADER_MODULES[inc_name]
            if target_mod and target_mod != source_mod:
                graph.setdefault(source_mod, set()).add(target_mod)

    found: set[tuple[str, ...]] = set()
    active: list[str] = []
    visited: set[str] = set()

    def visit(node: str) -> None:
        if node in active:
            cycle = active[active.index(node) :]
            rotations = [tuple(cycle[i:] + cycle[:i]) for i in range(len(cycle))]
            found.add(min(rotations))
            return
        if node in visited:
            return
        active.append(node)
        for next_node in sorted(graph.get(node, ())):
            visit(next_node)
        active.pop()
        visited.add(node)

    for node in sorted(graph):
        visit(node)
    return [" -> ".join(cycle + (cycle[0],)) for cycle in sorted(found)]


def self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="wui_tk-dirgraph-") as temp:
        root = Path(temp)
        src = root / "src"
        inc = root / "include" / "wui_tk"
        for d in ("base", "scene", "font", "render", "ui", "host/sdl3", "host/yasl"):
            (src / d).mkdir(parents=True)
        inc.mkdir(parents=True)

        (src / "font" / "internal.h").write_text("\n")
        (src / "ui" / "leak.c").write_text('#include "font/internal.h"\n')
        (src / "base" / "bad.c").write_text('#include "scene/shadow.h"\n')
        (src / "scene" / "shadow.h").write_text('#include "base/bad.h"\n')
        (src / "base" / "bad.h").write_text("\n")
        (src / "render" / "cross.c").write_text('#include "wui_tk/ui.h"\n')
        (src / "ui" / "yasl_leak.c").write_text('#include <yasl/yasl.h>\n')
        (src / "host" / "yasl" / "ok.c").write_text('#include <yasl/yasl.h>\n')
        (src / "host" / "sdl3" / "bad_yasl.c").write_text('#include "yasl/yasl.h"\n')

        errors = scan(src, root / "include")
        cycles = find_cycles(src)
        checks = [
            "private header font/internal.h",
            "base may not use scene: scene/shadow.h",
            "render may not use ui header: wui_tk/ui.h",
            "ui may not include yasl: yasl/yasl.h",
            "host/sdl3 may not include yasl: yasl/yasl.h",
        ]
        for expected in checks:
            if not any(expected in err for err in errors):
                print(f"self-test failed: missing expected error {expected!r}", file=sys.stderr)
                return 1
        if any("host/yasl/ok.c" in err for err in errors):
            print("self-test failed: host/yasl should allow yasl includes", file=sys.stderr)
            return 1
        if not cycles:
            print("self-test failed: cycle was not detected", file=sys.stderr)
            return 1

    print("self-test passed: DAG edges, private headers, cycles, and yasl boundaries enforced")
    return 0


def source_root(path: Path) -> Path | None:
    """Resolve the repository root from a source path or Meson build directory."""
    info = path / "meson-info" / "meson-info.json"
    if (path / "build.ninja").is_file() and info.is_file():
        try:
            directories = json.loads(info.read_text()).get("directories", {})
        except (OSError, ValueError):
            directories = {}
        source = directories.get("source")
        if source:
            candidate = Path(source)
            if (candidate / "src").is_dir():
                return candidate
    if (path / "src").is_dir():
        return path
    if (path.parent / "src").is_dir():
        return path.parent
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "path",
        nargs="?",
        default=str(Path(__file__).resolve().parents[2]),
        help="wui_tk source root or Meson build directory",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="verify DAG, cycle, private-header, and yasl checks on synthetic trees",
    )
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    root = source_root(Path(args.path).resolve())
    if root is None:
        print(f"dirgraph: no src directory under {args.path}", file=sys.stderr)
        return 2
    src = root / "src"
    include_dir = root / "include"
    errors = scan(src, include_dir if include_dir.is_dir() else None)
    cycles = find_cycles(src)
    if errors:
        print("Layer violations:")
        print("\n".join(errors))
    else:
        print("Layer violations: 0")
    print(f"Cycles: {len(cycles)}")
    for cycle in cycles:
        print(f"Cycle: {cycle}")
    return 1 if errors or cycles else 0


if __name__ == "__main__":
    raise SystemExit(main())
