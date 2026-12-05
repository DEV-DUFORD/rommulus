#!/usr/bin/env python3
"""Generate Steam Game Mode artwork PNGs from docs/rommulus.svg and the
dark-teal palette used in artwork/tv_banner.svg.

Outputs under artwork/steam/:
  - icon.png          (512x512, transparent RGBA — Steam & desktop icon)
  - logo.png          (512x512, transparent RGBA — Game Mode hero logo overlay)
  - grid.png          (920x430, RGB — horizontal capsule / recent carousel)
  - grid_portrait.png (600x900, RGB — vertical library capsule)
  - hero.png          (1920x620, RGB — Game Mode detail page hero backdrop)

Requires rsvg-convert (librsvg).
"""
import base64
import shutil
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ICON_SVG = REPO / "docs" / "rommulus.svg"
OUT_DIR = REPO / "artwork" / "steam"


def render_svg(svg_path: Path, out_path: Path, width: int, height: int) -> None:
    subprocess.run(
        [
            "rsvg-convert",
            "-w",
            str(width),
            "-h",
            str(height),
            str(svg_path),
            "-o",
            str(out_path),
        ],
        check=True,
    )


def main() -> None:
    if shutil.which("rsvg-convert") is None:
        raise SystemExit("rsvg-convert is required (install librsvg)")
    if not ICON_SVG.is_file():
        raise SystemExit(f"Source SVG not found: {ICON_SVG}")

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    svg_b64 = base64.b64encode(ICON_SVG.read_bytes()).decode("ascii")
    href = f"data:image/svg+xml;base64,{svg_b64}"

    # Match the dark-teal gradient and 60% emblem ratio from artwork/tv_banner.svg.
    grid_h_svg = f"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="920" height="430" viewBox="0 0 920 430">
  <defs>
    <linearGradient id="home" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="0" y2="360">
      <stop offset="0" stop-color="#1c4449" stop-opacity="0.35"/>
      <stop offset="1" stop-color="#0a1719"/>
    </linearGradient>
  </defs>
  <rect width="920" height="430" fill="#0a1719"/>
  <rect width="920" height="430" fill="url(#home)"/>
  <image x="331" y="86" width="258" height="258" xlink:href="{href}"/>
</svg>
"""

    grid_p_svg = f"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="600" height="900" viewBox="0 0 600 900">
  <defs>
    <linearGradient id="home" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="0" y2="750">
      <stop offset="0" stop-color="#1c4449" stop-opacity="0.35"/>
      <stop offset="1" stop-color="#0a1719"/>
    </linearGradient>
  </defs>
  <rect width="600" height="900" fill="#0a1719"/>
  <rect width="600" height="900" fill="url(#home)"/>
  <image x="120" y="270" width="360" height="360" xlink:href="{href}"/>
</svg>
"""

    # Clean backdrop without a baked-in emblem because Steam overlays logo.png.
    hero_svg = """<svg xmlns="http://www.w3.org/2000/svg" width="1920" height="620" viewBox="0 0 1920 620">
  <defs>
    <linearGradient id="home" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="0" y2="520">
      <stop offset="0" stop-color="#1c4449" stop-opacity="0.45"/>
      <stop offset="1" stop-color="#0a1719"/>
    </linearGradient>
    <radialGradient id="glow" cx="50%" cy="45%" r="55%">
      <stop offset="0" stop-color="#28616a" stop-opacity="0.45"/>
      <stop offset="1" stop-color="#0a1719" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <rect width="1920" height="620" fill="#0a1719"/>
  <rect width="1920" height="620" fill="url(#home)"/>
  <rect width="1920" height="620" fill="url(#glow)"/>
</svg>
"""

    with tempfile.TemporaryDirectory(prefix="rommulus-steam-art-") as tmp:
        tmp_dir = Path(tmp)
        (tmp_dir / "grid.svg").write_text(grid_h_svg, encoding="utf-8")
        (tmp_dir / "grid_portrait.svg").write_text(grid_p_svg, encoding="utf-8")
        (tmp_dir / "hero.svg").write_text(hero_svg, encoding="utf-8")

        render_svg(ICON_SVG, OUT_DIR / "icon.png", 512, 512)
        render_svg(ICON_SVG, OUT_DIR / "logo.png", 512, 512)
        render_svg(tmp_dir / "grid.svg", OUT_DIR / "grid.png", 920, 430)
        render_svg(tmp_dir / "grid_portrait.svg", OUT_DIR / "grid_portrait.png", 600, 900)
        render_svg(tmp_dir / "hero.svg", OUT_DIR / "hero.png", 1920, 620)

    print(f"Generated Steam artwork in {OUT_DIR}")


if __name__ == "__main__":
    main()
