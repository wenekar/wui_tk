#!/usr/bin/env python3
"""Check wui_tk source and public header include edges against the hybrid module DAG."""

from __future__ import annotations

import argparse
import json
import os
import posixpath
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

CORE_MODULES = {"base", "scene", "font", "render", "ui"}
PUBLIC_ONLY_MODULES = {"host", "host/sdl3", "host/yasl", "app"}
HOST_BACKEND_RANK = 6
HOST_BACKEND_ALLOWED_DEPS = {"host", "ui", "render", "font", "scene", "base"}

ALLOWED_DEPENDENCIES = {
    "base": set(),
    "scene": {"base"},
    "font": {"scene", "base"},
    "render": {"font", "scene", "base"},
    "ui": {"font", "scene", "base"},
    "host": {"ui", "render", "font", "scene", "base"},
    "host/sdl3": set(HOST_BACKEND_ALLOWED_DEPS),
    "host/yasl": set(HOST_BACKEND_ALLOWED_DEPS),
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
    "wui_tk/session.h": "base",
    "wui_tk/session_spi.h": "base",
    "wui_tk/file_dialog.h": "base",
    "wui_tk/input.h": "base",
    "wui_tk/palette.h": "scene",
    "wui_tk/anim.h": "scene",
    "wui_tk/scene.h": "scene",
    "wui_tk/font.h": "font",
    "wui_tk/cell_font.h": "font",
    "wui_tk/icons.h": "font",
    "wui_tk/gpu.h": "render",
    "wui_tk/render.h": "render",
    "wui_tk/grid.h": "render",
    "wui_tk/ui.h": "ui",
    "wui_tk/css.h": "ui",
    "wui_tk/desktop.h": "ui",
    "wui_tk/look.h": "ui",
    "wui_tk/custom.h": "ui",
    "wui_tk/dpi.h": "ui",
    "wui_tk/view.h": "ui",
    "wui_tk/widget_text.h": "ui",
    "wui_tk/widgets.h": "ui",
    "wui_tk/accessibility.h": "ui",
    "wui_tk/chrome.h": "ui",
    "wui_tk/audit.h": "ui",
    "wui_tk/script.h": "ui",
    "wui_tk/host_spi.h": "host",
    "wui_tk/host_sdl3.h": "host/sdl3",
    "wui_tk/host_yasl.h": "host/yasl",
    "wui_tk/host_yasl_inspector.h": "host/yasl",
    "wui_tk/host_yasl_testing.h": "host/yasl",
    "wui_tk/app.h": "app",
}

IGNORED_PUBLIC_HEADERS = {
    "wui_tk/wui_tk.h",
    "wui_tk/version.h.in",
    "wui_tk/cxx.hpp",
}

YASL_LIBRARIES = {"host/yasl"}
YASL_PREFIX = "yasl/"
INCLUDE_RE = re.compile(r'^\s*#\s*(?:include|import)\s*["<]([^">]+)[">]')
SOURCE_SUFFIXES = {".c", ".h", ".hpp", ".m", ".mm", ".metal"}


def is_host_backend(mod: str) -> bool:
    return mod.startswith("host/")


def rank_of(mod: str) -> int:
    if mod in RANKS:
        return RANKS[mod]
    if is_host_backend(mod):
        return HOST_BACKEND_RANK
    raise KeyError(f"unknown module: {mod}")


def is_public_only(mod: str) -> bool:
    return mod in PUBLIC_ONLY_MODULES or is_host_backend(mod)


def is_allowed_dep(source_mod: str, target_mod: str) -> bool:
    if source_mod == target_mod:
        return True
    if source_mod == "app" and is_host_backend(target_mod):
        return True
    if is_host_backend(source_mod):
        return target_mod in HOST_BACKEND_ALLOWED_DEPS
    return target_mod in ALLOWED_DEPENDENCIES[source_mod]


def is_spi_header(target_mod: str, target_src: str) -> bool:
    return target_src == f"{target_mod}/spi.h" or target_src.startswith(f"{target_mod}/spi/")


def is_ignored_public_header(rel: str) -> bool:
    if rel in IGNORED_PUBLIC_HEADERS:
        return True
    return rel.startswith("wui_tk/cxx/") and rel.endswith(".hpp")


def module_for_src(path: str) -> str | None:
    parts = Path(path).parts
    if not parts:
        return None
    if parts[0] == "host":
        if len(parts) >= 3:
            return f"host/{parts[1]}"
        return "host"
    for mod in sorted(RANKS.keys(), key=len, reverse=True):
        if path == mod or path.startswith(mod + "/"):
            return mod
    return None


def _walk_tree(root: Path) -> tuple[set[str], list[tuple[str, str]]]:
    all_files: set[str] = set()
    sources: list[tuple[str, str]] = []
    root_str = str(root)
    for dirpath, _, filenames in os.walk(root_str):
        rel_dir = os.path.relpath(dirpath, root_str)
        prefix = "" if rel_dir == "." else rel_dir.replace(os.sep, "/") + "/"
        for name in filenames:
            rel = prefix + name
            all_files.add(rel)
            _, ext = os.path.splitext(name)
            if ext in SOURCE_SUFFIXES:
                sources.append((rel, os.path.join(dirpath, name)))
    sources.sort(key=lambda item: item[0])
    return all_files, sources


def _resolve_src_fast(
    parent_posix: str,
    included: str,
    src_root: str,
    src_prefix: str,
    src_files: set[str],
) -> str | None:
    if not included.startswith("/") and ".." not in included:
        if parent_posix == src_root and included in src_files:
            return included
        if parent_posix.startswith(src_prefix):
            cand_rel = parent_posix[len(src_prefix) :] + "/" + included
            if cand_rel in src_files:
                return cand_rel
        if included in src_files:
            return included
    for base in (parent_posix, src_root):
        cand = posixpath.normpath(posixpath.join(base, included))
        if cand.startswith(src_prefix):
            rel = cand[len(src_prefix) :]
            if rel in src_files:
                return rel
    return None


def _resolve_public_fast(
    parent_posix: str,
    included: str,
    inc_prefix: str | None,
    inc_files: set[str],
) -> str | None:
    if included in PUBLIC_HEADER_MODULES or is_ignored_public_header(included):
        return included
    if inc_prefix is not None:
        if included in inc_files:
            return included
        cand = posixpath.normpath(posixpath.join(parent_posix, included))
        if cand.startswith(inc_prefix):
            rel = cand[len(inc_prefix) :]
            if (
                rel in PUBLIC_HEADER_MODULES
                or rel in inc_files
                or is_ignored_public_header(rel)
            ):
                return rel
    return None


def resolve_src_include(
    source: Path, included: str, src: Path, src_files: set[str]
) -> str | None:
    src_root = src.resolve().as_posix()
    return _resolve_src_fast(
        source.parent.resolve().as_posix(),
        included,
        src_root,
        src_root + "/",
        src_files,
    )


def resolve_public_include(
    source: Path, included: str, include_dir: Path | None, inc_files: set[str]
) -> str | None:
    inc_prefix = include_dir.resolve().as_posix() + "/" if include_dir is not None else None
    return _resolve_public_fast(
        source.parent.resolve().as_posix(), included, inc_prefix, inc_files
    )


def _find_cycles_in_graph(graph: dict[str, set[str]]) -> list[str]:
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


def _analyze(
    src: Path, include_dir: Path | None = None
) -> tuple[list[str], list[str]]:
    errors: list[str] = []
    graph: dict[str, set[str]] = {}
    src_resolved = src.resolve()
    src_root = src_resolved.as_posix()
    src_prefix = src_root + "/"
    src_files, src_sources = _walk_tree(src_resolved)

    inc_files: set[str] = set()
    inc_headers: list[tuple[str, str]] = []
    inc_root: str | None = None
    inc_prefix: str | None = None
    if include_dir is not None and include_dir.is_dir():
        inc_resolved = include_dir.resolve()
        inc_root = inc_resolved.as_posix()
        inc_prefix = inc_root + "/"
        inc_files, inc_headers = _walk_tree(inc_resolved)

    for rel, full_path in src_sources:
        source_mod = module_for_src(rel)
        if source_mod is None:
            errors.append(f"{rel}: unmapped source file outside known modules")
            continue
        source_rank = rank_of(source_mod)
        source_is_spi = source_mod in CORE_MODULES and is_spi_header(source_mod, rel)
        rel_dir = posixpath.dirname(rel)
        parent_posix = src_root + "/" + rel_dir if rel_dir else src_root

        with open(full_path, "r", encoding="utf-8", errors="replace") as fh:
            for number, line in enumerate(fh, 1):
                if "#" not in line:
                    continue
                match = INCLUDE_RE.match(line)
                if not match:
                    continue
                inc_name = match.group(1)
                if inc_name.startswith(YASL_PREFIX) and source_mod not in YASL_LIBRARIES:
                    errors.append(
                        f"{rel}:{number}: {source_mod} may not include yasl: {inc_name}"
                    )

                target_src = _resolve_src_fast(
                    parent_posix, inc_name, src_root, src_prefix, src_files
                )
                if target_src is not None:
                    target_mod = module_for_src(target_src)
                    if target_mod is None:
                        errors.append(
                            f"{rel}:{number}: includes unmapped src header: {target_src}"
                        )
                        continue
                    if source_mod == target_mod:
                        if source_is_spi and not is_spi_header(target_mod, target_src):
                            errors.append(
                                f"{rel}:{number}: SPI header cannot include non-SPI header: {target_src}"
                            )
                        continue

                    graph.setdefault(source_mod, set()).add(target_mod)
                    target_rank = rank_of(target_mod)
                    if target_rank > source_rank:
                        errors.append(
                            f"{rel}:{number}: rank {source_rank} ({source_mod}) includes "
                            f"rank {target_rank} ({target_mod}): {target_src}"
                        )
                    if not is_allowed_dep(source_mod, target_mod):
                        errors.append(
                            f"{rel}:{number}: {source_mod} may not use {target_mod}: {target_src}"
                        )

                    if is_public_only(source_mod):
                        errors.append(
                            f"{rel}:{number}: public-only module {source_mod} may not include "
                            f"cross-module src header: {target_src}"
                        )
                    elif source_mod in CORE_MODULES:
                        if target_mod not in CORE_MODULES:
                            errors.append(
                                f"{rel}:{number}: core module {source_mod} may not include "
                                f"non-core src header: {target_src}"
                            )
                        elif not is_spi_header(target_mod, target_src):
                            errors.append(
                                f"{rel}:{number}: {source_mod} may only include {target_mod} SPI "
                                f"headers (src/{target_mod}/spi/), not: {target_src}"
                            )
                    continue

                target_pub = _resolve_public_fast(
                    parent_posix, inc_name, inc_prefix, inc_files
                )
                if target_pub is not None:
                    if is_ignored_public_header(target_pub):
                        errors.append(
                            f"{rel}:{number}: {source_mod} cannot include ignored public header: {target_pub}"
                        )
                    elif target_pub in PUBLIC_HEADER_MODULES:
                        target_mod = PUBLIC_HEADER_MODULES[target_pub]
                        if target_mod != source_mod:
                            graph.setdefault(source_mod, set()).add(target_mod)
                        if not is_allowed_dep(source_mod, target_mod):
                            errors.append(
                                f"{rel}:{number}: {source_mod} may not use {target_mod} header: {target_pub}"
                            )

    if inc_root is not None:
        for rel, full_path in inc_headers:
            ignored = is_ignored_public_header(rel)
            source_mod = PUBLIC_HEADER_MODULES.get(rel)
            if not ignored and source_mod is None:
                errors.append(
                    f"include/{rel}: unmapped public header (register in PUBLIC_HEADER_MODULES)"
                )
            rel_dir = posixpath.dirname(rel)
            parent_posix = inc_root + "/" + rel_dir if rel_dir else inc_root
            with open(full_path, "r", encoding="utf-8", errors="replace") as fh:
                for number, line in enumerate(fh, 1):
                    if "#" not in line:
                        continue
                    match = INCLUDE_RE.match(line)
                    if not match:
                        continue
                    inc_name = match.group(1)
                    if inc_name.startswith(YASL_PREFIX):
                        errors.append(
                            f"include/{rel}:{number}: public header may not include yasl: {inc_name}"
                        )
                    leaked_src = _resolve_src_fast(
                        parent_posix, inc_name, src_root, src_prefix, src_files
                    )
                    if leaked_src is not None or inc_name in src_files:
                        errors.append(
                            f"include/{rel}:{number}: public header may not include internal src header: {inc_name}"
                        )
                    if source_mod is not None:
                        target_mod = module_for_src(leaked_src) if leaked_src else None
                        target_pub = _resolve_public_fast(
                            parent_posix, inc_name, inc_prefix, inc_files
                        )
                        if target_pub is not None:
                            if is_ignored_public_header(target_pub):
                                errors.append(
                                    f"include/{rel}:{number}: {source_mod} header cannot include "
                                    f"ignored public header: {target_pub}"
                                )
                            elif target_pub in PUBLIC_HEADER_MODULES:
                                pub_mod = PUBLIC_HEADER_MODULES[target_pub]
                                if target_mod is None:
                                    target_mod = pub_mod
                                if not is_allowed_dep(source_mod, pub_mod):
                                    errors.append(
                                        f"include/{rel}:{number}: {source_mod} header may not use "
                                        f"{pub_mod} header: {target_pub}"
                                    )
                        if target_mod and target_mod != source_mod:
                            graph.setdefault(source_mod, set()).add(target_mod)

    return errors, _find_cycles_in_graph(graph)


def scan(src: Path, include_dir: Path | None = None) -> list[str]:
    return _analyze(src, include_dir)[0]


def find_cycles(src: Path, include_dir: Path | None = None) -> list[str]:
    return _analyze(src, include_dir)[1]


def self_test() -> int:
    # 1. Valid hybrid-allowlist tree: zero violations, zero cycles.
    with tempfile.TemporaryDirectory(prefix="wui_tk-dirgraph-ok-") as temp:
        root = Path(temp)
        src = root / "src"
        inc = root / "include" / "wui_tk"
        for d in (
            "base/spi",
            "scene/spi",
            "font/spi",
            "font/internal",
            "render",
            "ui",
            "host/sdl3",
            "host/yasl",
            "host/glfw",
            "app",
        ):
            (src / d).mkdir(parents=True)
        (inc / "cxx").mkdir(parents=True)

        (inc / "types.h").write_text("\n")
        (inc / "cell_font.h").write_text('#include "wui_tk/types.h"\n')
        (inc / "grid.h").write_text('#include "wui_tk/cell_font.h"\n')
        (inc / "view.h").write_text('#include "wui_tk/types.h"\n')
        (inc / "host_spi.h").write_text('#include "wui_tk/view.h"\n#include "wui_tk/grid.h"\n')
        (inc / "app.h").write_text('#include "wui_tk/view.h"\n')
        (inc / "wui_tk.h").write_text('#include "wui_tk/types.h"\n')
        (inc / "cxx.hpp").write_text('#include "wui_tk/cxx/base.hpp"\n')
        (inc / "cxx" / "base.hpp").write_text('#include "wui_tk/types.h"\n')

        (src / "base" / "spi" / "compiler.h").write_text("\n")
        (src / "scene" / "spi.h").write_text('#include "base/spi/compiler.h"\n')
        (src / "font" / "internal" / "priv.h").write_text("\n")
        (src / "font" / "spi" / "atlas.h").write_text("\n")
        (src / "font" / "spi" / "text.h").write_text('#include "font/spi/atlas.h"\n')
        (src / "font" / "spi" / "cell.h").write_text('#include "wui_tk/cell_font.h"\n')
        (src / "font" / "a.c").write_text(
            '#include "font/internal/priv.h"\n#include "base/spi/compiler.h"\n'
        )
        (src / "render" / "ok.c").write_text(
            '#include "font/spi/cell.h"\n#include "scene/spi.h"\n'
        )
        (src / "render" / "ok.metal").write_text('#include "scene/spi.h"\n')
        (src / "ui" / "ok.c").write_text('#include "font/spi/cell.h"\n')
        (src / "host" / "ok.c").write_text('#include "wui_tk/host_spi.h"\n#include "wui_tk/font.h"\n')
        (src / "host" / "ok.m").write_text(
            '#import <Foundation/Foundation.h>\n#include "wui_tk/host_spi.h"\n'
        )
        (src / "host" / "yasl" / "ok.c").write_text(
            '#include <yasl/yasl.h>\n#include "wui_tk/host_spi.h"\n'
        )
        (src / "host" / "glfw" / "ok.c").write_text(
            '#include "wui_tk/host_spi.h"\n#include "wui_tk/cell_font.h"\n'
        )
        (src / "app" / "ok.c").write_text(
            '#include "wui_tk/host_spi.h"\n#include "wui_tk/app.h"\n'
        )

        ok_errors = scan(src, root / "include")
        ok_cycles = find_cycles(src, root / "include")
        if ok_errors or ok_cycles:
            print(
                f"self-test failed: clean tree reported errors={ok_errors!r}, cycles={ok_cycles!r}",
                file=sys.stderr,
            )
            return 1

    # 2. Violation tree: verify every hybrid rule, public-header check, and cycle check fires.
    with tempfile.TemporaryDirectory(prefix="wui_tk-dirgraph-bad-") as temp:
        root = Path(temp)
        src = root / "src"
        inc = root / "include" / "wui_tk"
        for d in (
            "base/spi",
            "scene/spi",
            "font/spi",
            "font/internal",
            "render/spi",
            "ui",
            "host/sdl3",
            "host/yasl",
            "host/glfw",
            "app",
            "mystery",
        ):
            (src / d).mkdir(parents=True)
        inc.mkdir(parents=True)

        (src / "base" / "spi" / "compiler.h").write_text("\n")
        (src / "base" / "bad_rev.c").write_text('#include "scene/spi/s.h"\n')
        (src / "base" / "bad_umbrella.c").write_text(
            '#include "wui_tk/wui_tk.h"\n'
            '#include "wui_tk/cxx.hpp"\n'
            '#include "wui_tk/cxx/base.hpp"\n'
        )
        (src / "scene" / "spi" / "s.h").write_text('#include "base/spi/compiler.h"\n')
        (src / "font" / "internal" / "priv.h").write_text("\n")
        (src / "font" / "internal.h").write_text("\n")
        (src / "font" / "helper.h").write_text('#include "font/internal/priv.h"\n')
        (src / "font" / "spi" / "atlas.h").write_text('#include "font/helper.h"\n')
        (src / "font" / "spi" / "cell.h").write_text('#include "font/internal.h"\n')
        (src / "font" / "spi" / "leaky.h").write_text('#include "font/internal/priv.h"\n')
        (src / "render" / "spi" / "x.h").write_text("\n")
        (src / "render" / "non_spi.c").write_text('#include "font/helper.h"\n')
        (src / "render" / "bad_import.m").write_text('#import "font/internal/priv.h"\n')
        (src / "render" / "peer.c").write_text('#include "wui_tk/ui.h"\n')
        (src / "ui" / "leak.c").write_text('#include "font/internal/priv.h"\n')
        (src / "ui" / "peer.c").write_text('#include "render/spi/x.h"\n')
        (src / "ui" / "yasl_leak.c").write_text('#include <yasl/yasl.h>\n')
        (src / "host" / "priv.h").write_text("\n")
        (src / "host" / "bad_spi.c").write_text('#include "base/spi/compiler.h"\n')
        (src / "host" / "yasl" / "bad_host.c").write_text('#include "host/priv.h"\n')
        (src / "host" / "sdl3" / "bad_yasl.c").write_text('#include "yasl/yasl.h"\n')
        (src / "host" / "glfw" / "bad.c").write_text(
            '#include "font/spi/atlas.h"\n'
            '#include <yasl/yasl.h>\n'
            '#include "wui_tk/host_yasl.h"\n'
        )
        (src / "app" / "bad_spi.c").write_text('#include "font/spi/atlas.h"\n')
        (src / "mystery" / "foo.c").write_text("\n")

        (inc / "orphan.h").write_text("\n")
        (inc / "cell_font.h").write_text('#include "wui_tk/grid.h"\n')
        (inc / "grid.h").write_text('#include "wui_tk/cell_font.h"\n')
        (inc / "font.h").write_text(
            '#include "font/spi/atlas.h"\n'
            '#include "wui_tk/wui_tk.h"\n'
            '#include "wui_tk/cxx.hpp"\n'
        )
        (inc / "host_yasl.h").write_text('#include <yasl/yasl.h>\n')

        errors = scan(src, root / "include")
        cycles = find_cycles(src, root / "include")

        checks = [
            "base/bad_rev.c:1: rank 1 (base) includes rank 2 (scene): scene/spi/s.h",
            "base/bad_rev.c:1: base may not use scene: scene/spi/s.h",
            "base/bad_umbrella.c:1: base cannot include ignored public header: wui_tk/wui_tk.h",
            "base/bad_umbrella.c:2: base cannot include ignored public header: wui_tk/cxx.hpp",
            "base/bad_umbrella.c:3: base cannot include ignored public header: wui_tk/cxx/base.hpp",
            "font/spi/atlas.h:1: SPI header cannot include non-SPI header: font/helper.h",
            "font/spi/cell.h:1: SPI header cannot include non-SPI header: font/internal.h",
            "font/spi/leaky.h:1: SPI header cannot include non-SPI header: font/internal/priv.h",
            "render/non_spi.c:1: render may only include font SPI headers (src/font/spi/), not: font/helper.h",
            "render/bad_import.m:1: render may only include font SPI headers (src/font/spi/), not: font/internal/priv.h",
            "render/peer.c:1: render may not use ui header: wui_tk/ui.h",
            "ui/leak.c:1: ui may only include font SPI headers (src/font/spi/), not: font/internal/priv.h",
            "ui/peer.c:1: ui may not use render: render/spi/x.h",
            "ui/yasl_leak.c:1: ui may not include yasl: yasl/yasl.h",
            "host/bad_spi.c:1: public-only module host may not include cross-module src header: base/spi/compiler.h",
            "host/yasl/bad_host.c:1: public-only module host/yasl may not include cross-module src header: host/priv.h",
            "host/sdl3/bad_yasl.c:1: host/sdl3 may not include yasl: yasl/yasl.h",
            "host/glfw/bad.c:1: public-only module host/glfw may not include cross-module src header: font/spi/atlas.h",
            "host/glfw/bad.c:2: host/glfw may not include yasl: yasl/yasl.h",
            "host/glfw/bad.c:3: host/glfw may not use host/yasl header: wui_tk/host_yasl.h",
            "app/bad_spi.c:1: public-only module app may not include cross-module src header: font/spi/atlas.h",
            "mystery/foo.c: unmapped source file outside known modules",
            "include/wui_tk/orphan.h: unmapped public header",
            "include/wui_tk/cell_font.h:1: font header may not use render header: wui_tk/grid.h",
            "include/wui_tk/font.h:1: public header may not include internal src header: font/spi/atlas.h",
            "include/wui_tk/font.h:2: font header cannot include ignored public header: wui_tk/wui_tk.h",
            "include/wui_tk/font.h:3: font header cannot include ignored public header: wui_tk/cxx.hpp",
            "include/wui_tk/host_yasl.h:1: public header may not include yasl: yasl/yasl.h",
        ]
        if any(err.startswith("font/helper.h:") for err in errors):
            print(
                f"self-test failed: non-SPI helper header should be allowed to include same-module internal header\n"
                f"actual errors:\n" + "\n".join(errors),
                file=sys.stderr,
            )
            return 1
        for expected in checks:
            if not any(expected in err for err in errors):
                print(
                    f"self-test failed: missing expected error {expected!r}\n"
                    f"actual errors:\n" + "\n".join(errors),
                    file=sys.stderr,
                )
                return 1
        for expected_cycle in ("base -> scene -> base", "font -> render -> font"):
            if expected_cycle not in cycles:
                print(
                    f"self-test failed: missing expected cycle {expected_cycle!r} (got {cycles!r})",
                    file=sys.stderr,
                )
                return 1

    print(
        "self-test passed: hybrid SPI allowlist, public-only boundaries, header mappings, "
        "cycles, and yasl boundaries enforced"
    )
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
        help="verify hybrid SPI allowlist, header mapping, cycle, and yasl checks on synthetic trees",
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
    inc_arg = include_dir if include_dir.is_dir() else None
    errors, cycles = _analyze(src, inc_arg)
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
