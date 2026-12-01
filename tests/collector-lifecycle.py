"""Integration check in an already running WSL; no services or distro operations."""
from pathlib import Path
import os
import subprocess
import tempfile
import time

repo = Path(__file__).resolve().parents[1]
children = []
with tempfile.TemporaryDirectory(prefix="memory-monitor-test-") as folder:
    directory = Path(folder)
    lease = directory / "viewer.lease"
    lease.write_text("test-window 1\n")
    try:
        first = subprocess.Popen(["bash", str(repo / "wsl/collector.sh"), folder, "1"],
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        children.append(first)
        end = time.monotonic() + 5
        while time.monotonic() < end:
            snapshot = directory / "wsl.snapshot"
            if snapshot.exists() and "sequence=2\n" in snapshot.read_text():
                break
            if first.poll() is not None:
                raise AssertionError(first.communicate())
            time.sleep(0.1)
        else:
            raise AssertionError("Collector did not advance")
        fields = dict(line.split("=", 1) for line in snapshot.read_text().splitlines())
        assert 0 <= int(fields["available_bytes"]) <= int(fields["total_bytes"])
        duplicate = subprocess.run(["bash", str(repo / "wsl/collector.sh"), folder, "1"],
                                   capture_output=True, timeout=3)
        assert duplicate.returncode == 3, duplicate
        lease.unlink()
        assert first.wait(timeout=4) == 0
        assert not list(directory.glob(".snapshot-*.tmp"))
        lease.write_text("crashed-window 1\n")
        second = subprocess.Popen(["bash", str(repo / "wsl/collector.sh"), folder, "1"],
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        children.append(second)
        started = time.monotonic()
        assert second.wait(timeout=25) == 0
        assert time.monotonic() - started >= 18
        print("collector: live publication, exclusive writer, viewer exit and crashed-lease timeout passed")
    finally:
        for child in children:
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=5)
            child.communicate()
