import os
import subprocess
import sys
import tempfile
from pathlib import Path

# Keep measurement history, settings and update checks away from the real profile.
os.environ["XDG_STATE_HOME"] = tempfile.mkdtemp()
os.environ["XDG_CONFIG_HOME"] = tempfile.mkdtemp()
os.environ["AYAZ_NO_UPDATE_CHECK"] = "1"
# Turkish by default; with no AYAZ_LANG given, English runs afterwards too.
both = "AYAZ_LANG" not in os.environ
lang = os.environ.setdefault("AYAZ_LANG", "tr")
en = lang == "en"

root = Path(__file__).resolve().parents[1]
(root / "target").mkdir(exist_ok=True)
sys.path.insert(0, str(root))
sys.argv = [sys.argv[0], str(root / "target/release/nightcap-perf")]
sys.path.insert(0, str(root / "tests"))
from host_preview import check_host, check_recording  # noqa: E402

import gui as g  # noqa: E402

# Panel.poll runs asynchronously and would import a real completed trace into
# the fixture history before the assertions run.
g.DATA = Path(os.environ["XDG_STATE_HOME"]) / g.APP
g.OLD_DATA = Path(os.environ["XDG_STATE_HOME"]) / g.UPSTREAM
app = g.QApplication(["preview"])
app.setStyle("Fusion")
app.setStyleSheet(g.STYLE)
p = g.Panel()
p.show()


def shot(name):
    """Turkish screenshots keep their old paths; English ones go to target/."""
    app.processEvents()
    path = Path(name)
    if en:
        path = Path("target") / f"en-{path.name}"
    p.grab().save(str(root / path))


def check():
    try:
        assert g.LANG == lang
        tabs = [b.text() for b in p.tabs]
        if en:
            assert tabs == [
                "Launcher",
                "Measurements",
                "Graphics and CPU",
                "Account and setup",
            ]
            assert p.profile.itemText(0) == "Fixed FPS"
            assert p.profile.itemText(7) == "Maximum FPS"
            assert p.record.text() == "Record frame times"
            assert g.number(1.5) == "1.5"
        else:
            assert tabs == [
                "Başlatıcı",
                "Ölçüm merkezi",
                "Grafik ve CPU",
                "Hesap ve kurulum",
            ]
            assert p.profile.itemText(0) == "Sabit FPS"
            assert p.profile.itemText(7) == "Maksimum FPS"
            assert g.number(1.5) == "1,5"
        assert g.saved_profile("perf") == g.saved_profile("Performans") == 1
        assert g.saved_profile("bilinmeyen") == 0
        assert p.mode() == "cap-120"
        assert p.cfg.value("profile") == "cap"
        assert p.start.isEnabled() or p.running
        # The trace loads asynchronously once Flatpak reports which install is used.
        if (
            g.trace_file().exists()
            and p.stamp is not None
            and "dashboard" not in p.jobs
        ):
            assert p.graph.points
        shot("preview.png")
        p.chart("", 1)
        assert not p.graph.points
        p.fps.setCurrentText("60 FPS")
        assert p.mode() == "cap-60"
        p.fps.setCurrentText("120 FPS")
        p.record.click()
        assert p.mode() == "trace-120"
        p.tab(3)
        shot("target/hub.png")
        previous = (p.running, p.packages)
        p.status("false", 0)
        p.listed("", 0)
        assert not p.login.isEnabled() and p.actions["ayaz"].isEnabled()
        p.listed(f"{g.APP} stable 0.6.1", 0)
        assert p.packages == {"ayaz": "0.6.1"}
        assert p.login.isEnabled()
        assert p.actions["ayaz"].isEnabled() == g.BUNDLE.exists()
        p.listed(f"{g.UPSTREAM} stable 0.6.1", 0)
        assert p.packages == {"stable": "0.6.1"} and not g.LEGACY
        # An old Ayaz install (upstream ID, ayaz branch) is used until the new one exists.
        p.listed(f"{g.UPSTREAM} stable 0.6.1\n{g.UPSTREAM} ayaz 0.6.1", 0)
        assert (
            g.LEGACY
            and "ayaz" in p.packages
            and g.trace_file().is_relative_to(g.OLD_DATA)
        )
        assert not p.migrate.isVisible()
        p.listed(f"{g.APP} stable 0.6.1\n{g.UPSTREAM} ayaz 0.6.1", 0)
        assert not g.LEGACY and g.trace_file().is_relative_to(g.DATA)
        p.listed(f"{g.APP} stable 0.6.1", 0)
        p.status("true", 0)
        assert not p.login.isEnabled() and not p.actions["stable"].isEnabled()
        p.running, p.packages = previous
        p.sync_hub()
        p.lang.setCurrentIndex(0 if en else 1)
        assert p.cfg.value("lang") == ("tr" if en else "en")
        # The notice is written in the newly chosen language.
        assert ("yeniden başlatıldığında" if en else "restarting") in p.notice.text()
        p.cfg.remove("lang")
        p.lang.blockSignals(True)
        p.lang.setCurrentIndex(g.LANGS.index(lang))
        p.lang.blockSignals(False)
        p.result = ""
        p.sync_hub()
        p.tab(2)
        p.aa.setCurrentIndex(1)
        p.grass.setCurrentIndex(2)
        assert p.mode() == "trace-120+0:off"
        shot("fastflag.png")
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
        check_host(g, p, en, shot)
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
        assert ("60.0 → 72.0" if en else "60,0 → 72,0") in p.report.toPlainText()
        assert ("Average FPS" if en else "Ortalama FPS") in p.report.toPlainText()
        p.report.clear()
        for i in range(len(g.profiles)):
            p.profile.setCurrentIndex(i)
            p.mode()
        # A growing trace must not trigger a whole-file scan during play.
        original_trace, original_run = g.trace_file, p.run
        try:
            calls = []
            g.trace_file = lambda: tmp / "b.flatpak"
            p.run = lambda mode, _: calls.append(mode)
            p.status("true", 0)
            assert not calls
            p.status("false", 0)
            p.status("false", 0)
            assert calls == ["dashboard"]
        finally:
            g.trace_file, p.run = original_trace, original_run
        p.resize(930, 675)
        p.tab(1)
        p.running = True
        p.double.click()
        p.double.click()
        assert p.active
        p.trial.setText("Discord 720p30")
        check_recording(g, p, tmp)
        record = (
            'AYAZ_JSON {"ayaz_cpu":139.1,"discord_cpu":11.3,"openh264_cpu":null,'
            '"top_thread":46.2,"busy_threads":4,"gpu_avg":70,"gpu_peak":99,'
            '"vram_pct":55.5,'
            '"fps":119.0,"low":66.6,"p99":8.39,"jitter":0.06,"frames":1789}'
        )
        original_trace = g.trace_file
        g.trace_file = lambda: tmp / "sample.json"
        p.done("CPU raporu\n" + record, 0)
        assert "AYAZ_JSON" not in p.report.toPlainText()
        p.double.click()
        assert p.round == 1
        p.done("CPU raporu\n" + record.replace("66.6", "48.3"), 0)
        assert not p.active and p.single.isEnabled()
        g.trace_file = original_trace
        logged = [e for e in g.read_history() if e.get("kind") == "measure"]
        assert [e["round"] for e in logged[-2:]] == ["off", "on"]
        assert logged[-1]["note"] == "Discord 720p30" and logged[-1]["gpu_avg"] == 70
        assert logged[-1]["vram_pct"] == 55.5
        assert logged[-1]["launch"]["profile"] == p.launch_info()["profile"]
        row = g.csv_row(logged[-1])
        assert len(row) == len(g.CSV_FIELDS)
        assert row[g.CSV_FIELDS.index("vram_pct")] == 55.5
        frame_entry = next(e for e in g.read_history() if e.get("kind") == "frames")
        assert g.csv_row(frame_entry)[g.CSV_FIELDS.index("vram_pct")] == ""
        p.load_history()
        assert "VRAM" in p.history.item(0).text()
        p.history.item(0).setSelected(True)
        p.history.item(1).setSelected(True)
        assert p.compare_button.isEnabled()
        p.compare_history()
        assert "Discord" in p.report.toPlainText()
        assert "VRAM" in p.report.toPlainText()
        p.history.clearSelection()
        p.single.click()
        p.cancel.click()
        assert not p.active
        shot("target/preview-measure.png")
        for i in range(4):
            p.tab(i)
            p.grab().save(str(root / f"target/{lang}-min-{i}.png"))
        if both:
            inherited = tmp / "config" / "Nightcap" / "Performans.conf"
            inherited.parent.mkdir(parents=True)
            inherited.write_text("[General]\nlang=tr\nprofile=base\n")
            before = inherited.read_bytes()
            env = dict(os.environ, AYAZ_LANG="en", XDG_CONFIG_HOME=str(tmp / "config"))
            child = subprocess.run(
                [sys.executable, "-I", __file__],
                env=env,
                capture_output=True,
                text=True,
                timeout=80,
            )
            assert child.returncode == 0 and child.stdout.startswith("OK"), (
                child.stdout + child.stderr
            )
            assert inherited.read_bytes() == before
            print("en:", child.stdout.strip())
        print("OK", lang, p.size(), len(p.graph.points))
    except Exception:
        import traceback

        traceback.print_exc()
        app.exit(1)
        return
    app.quit()


g.QTimer.singleShot(550, check)
sys.exit(app.exec())
