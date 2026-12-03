# Row icons

The application draws the Windows four-square mark and the WSL/Linux Tabler terminal mark in native code. The old Bootstrap SVG/ICO artwork remains in the source tree for reference only; the build package omits it.

The legacy Windows and Ubuntu artwork comes from [Bootstrap Icons](https://github.com/twbs/icons), pinned at commit [`8ead55224786ab489ad7e5db78b3ab23b2045934`](https://github.com/twbs/icons/tree/8ead55224786ab489ad7e5db78b3ab23b2045934). The original SVGs and upstream MIT license remain in the source repository but are not included in the build package.

Both display modes use the borderless `>_` [Tabler terminal icon](https://github.com/tabler/tabler-icons/blob/273b383392db26a84eca0046df405c438fae47fa/icons/outline/terminal.svg), pinned at commit `273b383392db26a84eca0046df405c438fae47fa`. Its unchanged source is `terminal.svg`, with the upstream MIT license in `LICENSE-Tabler`. This is a generic terminal symbol used here to label the WSL row, not a distribution logo.

The legacy ICO generation script is not part of the application build or runtime.

The taskbar panel draws four pixel-aligned Windows rectangles and the Tabler terminal as XAML vectors. The floating window draws matching paths with GDI. Both use the digit ink height and theme or high-usage color, with no external images or icon fonts loaded at runtime.
