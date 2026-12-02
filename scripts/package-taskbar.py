"""Generate the injected taskbar host and its branded XAML panel."""

from pathlib import Path
from xml.etree import ElementTree


root = Path(__file__).resolve().parents[1]
build = root / "build"
build.mkdir(exist_ok=True)

ubuntu = ElementTree.parse(root / "assets/icons/ubuntu.svg").getroot().find(
    "{*}path"
)
if ubuntu is None or not ubuntu.attrib.get("d"):
    raise SystemExit("assets/icons/ubuntu.svg has no path data")

panel = (root / "taskbar/panel.hpp.in").read_text(encoding="utf-8")
panel = panel.replace("@UBUNTU_PATH@", ubuntu.attrib["d"])
(build / "taskbar-panel.hpp").write_text(panel, encoding="utf-8")

protocol = (root / "windows/taskbar-protocol.h").read_text(encoding="utf-8")
protocol = protocol.split("#pragma once\n", 1)[1]
host = (root / "taskbar/host.cpp.in").read_text(encoding="utf-8")
host = host.replace("// @TASKBAR_PROTOCOL@", protocol.rstrip())
(build / "taskbar-host.cpp").write_text(host, encoding="utf-8")
