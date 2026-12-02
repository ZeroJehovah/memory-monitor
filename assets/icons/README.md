# Embedded row icons

The first row uses the Windows logo; the second uses the Ubuntu logo to identify the WSL/Linux view. The original single-color SVGs are retained alongside the generated multi-resolution ICO files. `windows.ico` and `ubuntu.ico` use a `#202124` foreground for the light theme; the `*-dark.ico` variants use `#F1F3F4`. All icons have transparent backgrounds.

Both SVGs come from [Bootstrap Icons](https://github.com/twbs/icons), pinned at commit [`8ead55224786ab489ad7e5db78b3ab23b2045934`](https://github.com/twbs/icons/tree/8ead55224786ab489ad7e5db78b3ab23b2045934). Their paths are [`windows.svg`](https://github.com/twbs/icons/blob/8ead55224786ab489ad7e5db78b3ab23b2045934/icons/windows.svg) and [`ubuntu.svg`](https://github.com/twbs/icons/blob/8ead55224786ab489ad7e5db78b3ab23b2045934/icons/ubuntu.svg). The upstream MIT license is included as `LICENSE`; the project and brand names remain the property of their respective owners.

To regenerate the ICO files after changing an SVG, install Python Pillow and Chromium (or Google Chrome), then run `python3 scripts/generate-icons.py`. Set `CHROMIUM` if the browser executable is not on `PATH`. This optional asset-authoring step is not part of the application build or runtime. The script renders transparent 256-pixel images, removes outer transparent margins so the visible height matches the requested drawing height, and packages DPI-friendly sizes from 16 through 256 pixels for both themes.

The taskbar uses a square four-pane Windows mark. `ubuntu-taskbar.svg` contains the same Ubuntu outline as the original SVG, expressed with absolute coordinates and cubic curves for the Windows XAML path parser. Both taskbar marks use a square bounding box and the taskbar foreground color.
