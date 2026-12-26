"""Self-update stays off: exact exit codes, no network, no file changes."""

import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

built_updater = sys.argv[1]


def snapshot(root):
    return {
        str(path.relative_to(root)): path.read_bytes() if path.is_file() else None
        for path in sorted(root.rglob("*"))
    }


with tempfile.TemporaryDirectory(prefix="ayaz-self-update-") as directory, \
        socket.create_server(("127.0.0.1", 0)) as proxy:
    root = Path(directory)
    # Every proxy points at this listener, so a fetch would show up here and
    # could not reach the real server.
    proxy.setblocking(False)
    address = f"http://127.0.0.1:{proxy.getsockname()[1]}"
    env = {
        key: value for key, value in os.environ.items()
        if not key.startswith(("MOCKTAIL_", "XDG_"))
        and key.lower() not in ("no_proxy", "appimage", "appdir")
    }
    for name in ("http_proxy", "https_proxy", "all_proxy"):
        env[name] = env[name.upper()] = address
    env["HOME"] = str(root / "home")
    for kind in ("CONFIG", "DATA", "CACHE", "STATE"):
        env[f"XDG_{kind}_HOME"] = str(root / kind.lower())

    # An AppImage install with automatic updates and a newer release already
    # recorded: with self-update on, `auto` would try to replace this file.
    mount = root / "mount"
    mount.mkdir()
    # It counts as an AppImage install only when it runs from inside the mount.
    updater = shutil.copy2(built_updater, mount / "mocktail_updater")
    appimage = root / "Ayaz.AppImage"
    appimage.write_bytes(b"installed Ayaz")
    appimage.chmod(0o755)
    env["APPIMAGE"] = str(appimage)
    env["APPDIR"] = str(mount)
    config = root / "config/mocktail/config.yaml"
    config.parent.mkdir(parents=True)
    config.write_text("version: 1\nupdates:\n  nightcap: auto\n")
    record = root / "data/mocktail/self-update/latest.json"
    record.parent.mkdir(parents=True)
    record.write_text(json.dumps({
        "version": "999.0.0", "checked_at": int(time.time()),
        "page": "https://github.com/CoderDayton/nightcap/releases/tag/v999.0.0",
        "assets": ["Nightcap-x86_64.AppImage", "SHA256SUMS", "SHA256SUMS.sig"],
    }))
    (root / "home").mkdir()
    before = snapshot(root)

    def run(expected, *arguments):
        result = subprocess.run([updater, "nightcap", *arguments], env=env,
                                text=True, capture_output=True, timeout=20)
        assert result.returncode == expected, (arguments, expected, result)
        assert snapshot(root) == before, f"{arguments} changed files"
        try:
            proxy.accept()
        except BlockingIOError:
            return result
        raise AssertionError(f"{arguments} opened a network connection")

    for options in ((), ("--force",), ("--offline",), ("--force", "--offline")):
        status = json.loads(run(0, "status", *options).stdout)
        assert status["latest"] is None, status
        assert status["newer"] is False, status
        assert status["can_install"] is False, status
        assert status["installed_pending"] == "", status
        assert status["command"] == "", status
        assert "does not update itself" in status["note"], status

    refused = run(1, "install")
    assert "does not update itself" in refused.stderr, refused
    automatic = run(0, "auto")
    assert automatic.stdout == "" and automatic.stderr == "", automatic

    run(2)
    run(2, "status", "--unknown")
    run(2, "auto", "extra")
    run(2, "install", "extra")
    run(2, "unknown")

print("Self-update disabled contract passed")
