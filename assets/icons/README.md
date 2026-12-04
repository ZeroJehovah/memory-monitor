# Row icons

The application draws the Tabler Windows brand mark and open `>_` terminal mark in native code. Their matching outlined style balances the two labels; both display modes use 11px marks for the compact layout and keep the icons slightly larger than the digit ink. The earlier Bootstrap SVG/ICO artwork remains in the source tree for reference only; the build package omits those legacy files.

The legacy Windows and Ubuntu artwork comes from [Bootstrap Icons](https://github.com/twbs/icons), pinned at commit [`8ead55224786ab489ad7e5db78b3ab23b2045934`](https://github.com/twbs/icons/tree/8ead55224786ab489ad7e5db78b3ab23b2045934). The original SVGs and upstream MIT license remain in the source repository but are not included in the build package.

Both display modes use the [Tabler Windows brand icon](https://github.com/tabler/tabler-icons/blob/273b383392db26a84eca0046df405c438fae47fa/icons/outline/brand-windows.svg) and open `>_` [Tabler terminal icon](https://github.com/tabler/tabler-icons/blob/273b383392db26a84eca0046df405c438fae47fa/icons/outline/terminal.svg), pinned at commit `273b383392db26a84eca0046df405c438fae47fa`. Their unchanged SVG sources are `brand-windows.svg` and `terminal.svg`; the upstream MIT license is in `LICENSE-Tabler`. The terminal is a generic CLI symbol used here to label the WSL row, not a distribution logo.

The legacy ICO generation script is not part of the application build or runtime.

The taskbar panel draws both marks as XAML vectors; the floating window draws matching paths with GDI. Both follow theme or high-usage color, with no external images or icon fonts loaded at runtime.
