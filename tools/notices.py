#!/usr/bin/env python3
"""Generate and verify third-party software and font license notices from one list."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class NoticeComponent:
    name: str
    location: str
    license_name: str
    license_file: str | None = None
    inline_notice: str | None = None
    optional: bool = False


COMPONENTS: tuple[NoticeComponent, ...] = (
    NoticeComponent(
        name="Breath of Fire III Decompilation",
        location="third_party/bof3-decomp",
        license_name="MIT / CC0-1.0",
        license_file="third_party/bof3-decomp/LICENSE",
    ),
    NoticeComponent(
        name="PsyZ",
        location="third_party/psyz",
        license_name="MIT",
        license_file="third_party/psyz/LICENSE",
    ),
    NoticeComponent(
        name="SDL3",
        location="third_party/psyz/external/SDL",
        license_name="zlib",
        license_file="third_party/psyz/external/SDL/LICENSE.txt",
    ),
    NoticeComponent(
        name="MoltenVK",
        location="bundled at package time on macOS/iOS for SDL3 Vulkan GPU backend",
        license_name="Apache-2.0",
        inline_notice=(
            "Copyright (c) 2015-2026 The Brenwill Workshop Ltd. (https://github.com/KhronosGroup/MoltenVK)\n"
            "Licensed under the Apache License, Version 2.0 (Apache-2.0)."
        ),
    ),
    NoticeComponent(
        name="toml++",
        location="third_party/tomlplusplus",
        license_name="MIT",
        license_file="third_party/tomlplusplus/LICENSE",
    ),
    NoticeComponent(
        name="minicoro",
        location="third_party/minicoro",
        license_name="MIT-0",
        license_file="third_party/minicoro/LICENSE",
    ),
    NoticeComponent(
        name="lz4",
        location="third_party/lz4",
        license_name="BSD-2-Clause",
        license_file="third_party/lz4/LICENSE",
    ),
    NoticeComponent(
        name="stb",
        location="third_party/stb",
        license_name="MIT OR Unlicense",
        license_file="third_party/stb/LICENSE",
    ),
    NoticeComponent(
        name="Dear ImGui",
        location="third_party/imgui",
        license_name="MIT",
        license_file="third_party/imgui/LICENSE.txt",
        optional=True,
    ),
    NoticeComponent(
        name="Inter Font Family",
        location="embedded in src/engine/ui/fonts_data.cpp",
        license_name="OFL-1.1",
        inline_notice=(
            "Copyright 2020 The Inter Project Authors (https://github.com/rsms/inter)\n"
            "Licensed under the SIL Open Font License, Version 1.1 (OFL-1.1)."
        ),
    ),
    NoticeComponent(
        name="PromptFont",
        location="embedded in src/engine/ui/fonts_data.cpp",
        license_name="CC0-1.0",
        inline_notice=(
            "Created by Yukari Hafner (Shinmera, https://github.com/Shinmera/promptfont)\n"
            "Dedicated to the public domain under CC0 1.0 Universal (CC0-1.0)."
        ),
    ),
    NoticeComponent(
        name="MMPX Pixel-Art Magnification",
        location="clean-room implementation in src/frontend/tex_upscale.cpp",
        license_name="MIT",
        inline_notice=(
            "Based on Morgan McGuire and Mara Gagiu, 'MMPX Style-Preserving Pixel-Art "
            "Magnification' (JCGT 2021).\n"
            "Reference specification published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="ScaleFX Pixel-Art Scaling",
        location="clean-room implementation in src/frontend/tex_upscale.cpp",
        license_name="MIT",
        inline_notice=(
            "Based on Sp00kyFox, ScaleFX corner-strength edge-directed scaling formulation.\n"
            "Original shader published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="AMD FidelityFX FSR 1.0 (EASU/RCAS) and CAS",
        location="clean-room GLSL shaders in src/frontend/shaders/",
        license_name="MIT",
        inline_notice=(
            "Based on AMD GPUOpen FidelityFX FSR 1.0 (EASU + RCAS) and CAS formulations.\n"
            "Original FidelityFX SDK published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="SMAA (Subpixel Morphological Anti-Aliasing)",
        location="clean-room GLSL shaders in src/frontend/shaders/post_smaa_*.frag.glsl",
        license_name="MIT",
        inline_notice=(
            "Based on Jorge Jimenez, Jose I. Echevarria, Tiago Sousa, and Diego Gutierrez,\n"
            "'SMAA: Enhanced Subpixel Morphological Antialiasing' (Eurographics 2012).\n"
            "Original reference implementation published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="CRT-Lottes Beam & Shadow-Mask Formulation",
        location="clean-room GLSL shader in src/frontend/shaders/post_crt_heavy.frag.glsl",
        license_name="Public Domain",
        inline_notice=(
            "Inspired by Timothy Lottes' public-domain CRT Gaussian scanline and shadow-mask "
            "shader formulation."
        ),
    ),
)

FORBIDDEN_DISC_NAMES = frozenset({"slus_004.22", "system.cnf"})
FORBIDDEN_DISC_EXTENSIONS = frozenset({".cue", ".bin", ".iso"})


def find_forbidden_disc_entries(entries: list[str] | tuple[str, ...]) -> list[str]:
    """Return any package archive member paths that look like PS1 disc data."""
    bad: list[str] = []
    for raw in entries:
        norm = raw.replace("\\", "/").lstrip("./")
        parts = [p for p in norm.split("/") if p]
        lower_parts = [p.lower() for p in parts]
        if not lower_parts:
            continue
        leaf = lower_parts[-1]
        if leaf in FORBIDDEN_DISC_NAMES or "bin" in lower_parts[:-1]:
            bad.append(raw)
            continue
        if Path(leaf).suffix in FORBIDDEN_DISC_EXTENSIONS:
            bad.append(raw)
    return bad


def active_components(repo_root: Path, include_imgui: bool | None = None) -> list[NoticeComponent]:
    selected: list[NoticeComponent] = []
    for comp in COMPONENTS:
        if comp.name == "Dear ImGui" and include_imgui is False:
            continue
        if comp.license_file is not None:
            lic_path = repo_root / comp.license_file
            if not lic_path.exists():
                if comp.optional:
                    continue
                raise FileNotFoundError(f"Missing required license file: {lic_path}")
        selected.append(comp)
    return selected


def render_notices(repo_root: Path, include_imgui: bool | None = None) -> str:
    sections: list[str] = [
        "Third-Party Software and Font Notices",
        "=====================================",
        "",
        "Generated from tools/notices.py. Includes all bundled third-party components and fonts.",
        "",
    ]
    for comp in active_components(repo_root, include_imgui=include_imgui):
        heading = f"{comp.name} ({comp.location}) [{comp.license_name}]"
        sections.append(heading)
        sections.append("-" * len(heading))
        if comp.license_file is not None:
            body = (repo_root / comp.license_file).read_text(encoding="utf-8").strip()
            sections.append(body)
        elif comp.inline_notice is not None:
            sections.append(comp.inline_notice.strip())
        sections.append("")
    return "\n".join(sections).rstrip() + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate or check NOTICE file.")
    parser.add_argument(
        "--repo",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory",
    )
    parser.add_argument("--output", type=Path, help="Output file path")
    parser.add_argument("--check", type=Path, help="Verify file matches generated output")
    parser.add_argument("--no-imgui", action="store_true", help="Omit optional Dear ImGui notice")
    args = parser.parse_args(argv)

    text = render_notices(
        args.repo.resolve(),
        include_imgui=False if args.no_imgui else None,
    )
    if args.check is not None:
        current = args.check.read_text(encoding="utf-8") if args.check.exists() else ""
        if current != text:
            print(f"{args.check} is out of date; run tools/notices.py --output {args.check}")
            return 1
        return 0
    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        if not args.output.exists() or args.output.read_text(encoding="utf-8") != text:
            args.output.write_text(text, encoding="utf-8")
        return 0
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
