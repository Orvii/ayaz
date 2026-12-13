import sys
from pathlib import Path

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
        p.listed(f"{g.APP} ayaz 0.6.1", 0)
        assert p.login.isEnabled() and not p.actions["ayaz"].isEnabled()
        p.status("true", 0)
        assert not p.login.isEnabled() and not p.actions["stable"].isEnabled()
        p.running, p.packages = previous
        p.sync_hub()
        p.tab(2)
        p.aa.setCurrentIndex(1)
        p.grass.setCurrentIndex(2)
        assert p.mode() == "trace-120+0:off"
        p.grab().save(str(root / "fastflag.png"))
        p.flag_reset.click()
        assert p.mode() == "trace-120"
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
