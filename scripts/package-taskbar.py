"""Produce a single Windhawk source file, including the branded row icons."""
from pathlib import Path
from xml.etree import ElementTree

root = Path(__file__).resolve().parents[1]
target = root / "dist/MemoryMonitor/taskbar"
target.mkdir(parents=True, exist_ok=True)
source = (root / "taskbar/memory-monitor.wh.cpp.in").read_text()
source = source.replace("@VERSION@", (root / "VERSION").read_text().strip())
protocol = (root / "windows/taskbar-protocol.h").read_text().split("#pragma once\n")[1]
source = source.replace("// @TASKBAR_PROTOCOL@", protocol.rstrip())
ubuntu = ElementTree.parse(root / "assets/icons/ubuntu-taskbar.svg").getroot().find("{*}path")
source = source.replace("@UBUNTU_PATH@", ubuntu.attrib["d"])
(target / "memory-monitor.wh.cpp").write_text(source)
(target / "COPYING").write_bytes((root / "taskbar/COPYING").read_bytes())
