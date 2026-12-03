"""Generate the injected taskbar host and its vector XAML panel."""

from pathlib import Path
from xml.etree import ElementTree


root = Path(__file__).resolve().parents[1]
build = root / "build"
build.mkdir(exist_ok=True)

paths = ElementTree.parse(root / "assets/icons/terminal.svg").getroot().findall("{*}path")
if not paths or any(not path.attrib.get("d") for path in paths):
    raise SystemExit("assets/icons/terminal.svg has no path data")

panel = (root / "taskbar/panel.hpp.in").read_text(encoding="utf-8")
panel = panel.replace("@TERMINAL_PATH@", " ".join(path.attrib["d"] for path in paths))
(build / "taskbar-panel.hpp").write_text(panel, encoding="utf-8")

protocol = (root / "windows/taskbar-protocol.h").read_text(encoding="utf-8")
protocol = protocol.split("#pragma once\n", 1)[1]
host = (root / "taskbar/host.cpp.in").read_text(encoding="utf-8")
host = host.replace("// @TASKBAR_PROTOCOL@", protocol.rstrip())
(build / "taskbar-host.cpp").write_text(host, encoding="utf-8")
