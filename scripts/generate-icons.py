#!/usr/bin/env python3
"""Render the pinned monochrome SVGs into multi-resolution Windows ICO files."""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "assets" / "icons"
SIZES = (16, 20, 24, 28, 32, 40, 48, 56, 64, 80, 96, 128, 256)
RENDER_SIZE = 256


def find_chromium() -> str:
    configured = os.environ.get("CHROMIUM")
    if configured:
        return configured
    for name in ("chromium", "chromium-browser", "google-chrome"):
        found = shutil.which(name)
        if found:
            return found
    raise SystemExit("Set CHROMIUM or install Chromium/Google Chrome to render SVG icons.")


def make_icon(browser: str, name: str, foreground: str, output_name: str, temporary: Path) -> None:
    source = ASSETS / f"{name}.svg"
    tree = ET.parse(source)
    root = tree.getroot()
    root.set("width", str(RENDER_SIZE))
    root.set("height", str(RENDER_SIZE))
    root.set("fill", foreground)

    svg_path = temporary / f"{output_name}.svg"
    png_path = temporary / f"{output_name}.png"
    tree.write(svg_path, encoding="utf-8", xml_declaration=True)
    subprocess.run(
        [
            browser,
            "--headless=new",
            "--no-sandbox",
            "--disable-gpu",
            "--hide-scrollbars",
            "--force-device-scale-factor=1",
            "--default-background-color=00000000",
            f"--screenshot={png_path}",
            "--window-size=256,343",
            svg_path.as_uri(),
        ],
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=60,
    )
    with Image.open(png_path) as rendered:
        image = rendered.convert("RGBA").crop((0, 0, RENDER_SIZE, RENDER_SIZE))
    if image.size != (RENDER_SIZE, RENDER_SIZE) or image.getbbox() is None:
        raise SystemExit(f"Chromium produced an empty or incomplete {output_name} icon.")
    # Map the visible art onto the ICO canvas so transparent SVG margins cannot
    # shorten the logo when DrawIconEx is asked for the exact text ink height.
    bounds = image.getchannel("A").getbbox()
    if bounds != (0, 0, RENDER_SIZE, RENDER_SIZE):
        image = image.crop(bounds).resize(image.size, Image.Resampling.LANCZOS)
    image.save(ASSETS / f"{output_name}.ico", format="ICO", sizes=[(size, size) for size in SIZES])


def main() -> None:
    browser = find_chromium()
    with tempfile.TemporaryDirectory(prefix="memory-monitor-icons-") as temporary:
        directory = Path(temporary)
        variants = (
            ("windows", "#202124", "windows"),
            ("ubuntu", "#202124", "ubuntu"),
            ("windows", "#F1F3F4", "windows-dark"),
            ("ubuntu", "#F1F3F4", "ubuntu-dark"),
            ("windows", "#DB4040", "windows-high"),
            ("ubuntu", "#DB4040", "ubuntu-high"),
        )
        for name, foreground, output_name in variants:
            make_icon(browser, name, foreground, output_name, directory)
            print(f"Generated assets/icons/{output_name}.ico")


if __name__ == "__main__":
    main()
