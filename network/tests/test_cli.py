#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only startup tests: no listeners, Bonjour advertisements or credentials."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix="uxplay-network-cli-") as tmp:
    config = Path(tmp) / "uxplayrc"
    config.write_text("")
    environment = os.environ.copy()
    environment.pop("UXPLAY_WORKER_PEER", None)

    def run(*args, expected=0, worker=False):
        env = environment.copy()
        if worker:
            env["UXPLAY_WORKER_PEER"] = "10.43.17.55"
        # A worker exits immediately when its parent pipe reaches EOF. Keep the
        # write end open until startup/inspection finishes, just as a supervisor does.
        read_fd, write_fd = os.pipe()
        try:
            result = subprocess.run([binary, "-rc", str(config), *args], env=env,
                                    stdin=read_fd, text=True, capture_output=True, timeout=10)
        finally:
            os.close(read_fd)
            os.close(write_fd)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        return result.stdout + result.stderr

    assert "--bind-lan" in run("-h")
    assert "requires --bind-lan or -bind" in run("--print-network", expected=1)
    assert "requires a local IPv4" in run("-bind", expected=1)
    assert "not an IPv4 address/interface" in run("-bind", "uxplay-no-such-nic", "--print-network", expected=1)

    # CLI options override config, and the last binding mode wins. The parent
    # appends its resolved -bind IP so workers never repeat automatic selection.
    config.write_text("bind-lan\n")
    for worker in (False, True):
        text = run("--bind-lan", "-bind", "127.0.0.1", "--print-network", worker=worker)
        assert "address=127.0.0.1" in text, text
    text = run("-bind", "127.0.0.1", "--print-network")
    assert "address=127.0.0.1" in text, text

    # Exercise the native inventory without assuming the test host has Ethernet.
    # Either one wired address is selected or an actionable selection error is
    # returned. There is never a wildcard fallback or receiver startup.
    for contents, arguments in [("bind-lan\n", []),
                                ("", ["-bind", "127.0.0.1", "--bind-lan"])]:
        config.write_text(contents)
        result = subprocess.run([binary, "-rc", str(config), *arguments, "--print-network"],
                                env=environment, text=True, capture_output=True, timeout=10)
        if result.returncode == 0:
            assert "AirPlay network: interface=" in result.stdout, result.stdout
            assert "address=0.0.0.0" not in result.stdout and "address=127.0.0.1" not in result.stdout
        else:
            assert result.returncode == 1 and ("no active physical Ethernet" in result.stderr or
                "multiple wired LAN addresses" in result.stderr), result.stderr
print("PASS network CLI/config overrides, worker inheritance and read-only inventory")
