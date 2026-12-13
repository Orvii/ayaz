import os
import sys
import tempfile
from pathlib import Path

# Keep measurement history and update checks away from the real profile.
os.environ["XDG_STATE_HOME"] = tempfile.mkdtemp()
os.environ["AYAZ_NO_UPDATE_CHECK"] = "1"

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root))
sys.argv = [sys.argv[0], str(root / "target/release/nightcap-perf")]
import gui as g  # noqa: E402

app = g.QApplication(["preview"])
app.setStyle("Fusion")
app.setStyleSheet(g.STYLE)
p = g.Panel()
p.show()


def check():
    try:
        assert p.mode() == "cap-120"
        assert p.start.isEnabled() or p.running
        if g.TRACE.exists():
            assert p.graph.points
        p.grab().save(str(root / "preview.png"))
        p.chart("", 1)
        assert not p.graph.points
        p.fps.setCurrentText("60 FPS")
        assert p.mode() == "cap-60"
        p.fps.setCurrentText("120 FPS")
        p.record.click()
        assert p.mode() == "trace-120"
        p.tab(3)
        p.grab().save(str(root / "target/hub.png"))
        previous = (p.running, p.packages)
        p.status("false", 0)
        p.listed("", 0)
        assert not p.login.isEnabled() and p.actions["ayaz"].isEnabled()
        p.listed(f"{g.APP} stable 0.6.1", 0)
        assert p.packages == {"ayaz": "0.6.1"}
        assert p.login.isEnabled()
        assert p.actions["ayaz"].isEnabled() == g.BUNDLE.exists()
        p.listed(f"{g.UPSTREAM} stable 0.6.1\n{g.UPSTREAM} ayaz 0.6.1", 0)
        assert p.packages == {"stable": "0.6.1"}
        p.listed(f"{g.APP} stable 0.6.1", 0)
        p.status("true", 0)
        assert not p.login.isEnabled() and not p.actions["stable"].isEnabled()
        p.running, p.packages = previous
        p.sync_hub()
        p.tab(2)
        p.aa.setCurrentIndex(1)
        p.grass.setCurrentIndex(2)
        assert p.mode() == "trace-120+0:off"
        p.grab().save(str(root / "fastflag.png"))
        saved = p.profile_data()
        p.flag_reset.click()
        assert p.mode() == "trace-120"
        p.apply_profile(saved)
        assert p.mode() == "trace-120+0:off"
        p.flag_reset.click()
        for bad in [{}, {"ayaz_profile": 1, "profile": "x", "fps": 60}]:
            try:
                p.apply_profile(bad)
                raise AssertionError("bad profile accepted")
            except ValueError:
                pass
        assert g.newer("v0.6.2") and not g.newer("v0.6.1") and not g.newer("nope")
        tmp = Path(os.environ["XDG_STATE_HOME"])
        (tmp / "b.flatpak").write_bytes(b"x")
        (tmp / "SUMS").write_text(
            "2d711642b726b04401627ca9fbac32f5c8530fb1903cc4db02258717921a4881  b.flatpak\n"
        )
        assert g.bundle_ok(tmp / "b.flatpak", tmp / "SUMS")
        (tmp / "b.flatpak").write_bytes(b"y")
        assert not g.bundle_ok(tmp / "b.flatpak", tmp / "SUMS")
        for fps in (60.0, 72.0):
            g.add_history(
                {
                    "kind": "frames",
                    "time": fps,
                    "profile": "Test",
                    "fps": fps,
                    "low": 40.0,
                    "p99": 20.0,
                }
            )
        p.load_history()
        assert p.history.count() == 2
        p.history.item(0).setSelected(True)
        p.history.item(1).setSelected(True)
        assert p.compare_button.isEnabled()
        p.compare_history()
        assert "60,0 → 72,0" in p.report.toPlainText()
        p.report.clear()
        for i in range(7):
            p.profile.setCurrentIndex(i)
            p.mode()
        p.resize(930, 675)
        p.tab(1)
        p.running = True
        p.double.click()
        p.double.click()
        assert p.active
        p.done("test", 0)
        p.double.click()
        assert p.round == 1
        p.done("test", 0)
        assert not p.active and p.single.isEnabled()
        p.single.click()
        p.cancel.click()
        assert not p.active
        p.grab().save(str(root / "target/preview-measure.png"))
        print("OK", p.size(), len(p.graph.points))
    except Exception:
        import traceback

        traceback.print_exc()
        app.exit(1)
        return
    app.quit()


g.QTimer.singleShot(550, check)
sys.exit(app.exec())
