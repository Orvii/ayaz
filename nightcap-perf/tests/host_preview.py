def check_host(g, p, en, shot):
    # Host controls, Maximum FPS profile, and profile validation.
    assert g.profiles[-1][1] == "max"
    p.profile.setCurrentIndex(1)
    p.record.setChecked(False)
    p.fps.setCurrentIndex(g.targets.index(120))
    p.aa.setCurrentIndex(0)
    p.grass.setCurrentIndex(0)
    p.workers.setCurrentIndex(0)
    p.scale.setCurrentIndex(0)
    assert p.mode() == "perf"
    assert p.workers.itemText(0) == ("Automatic" if en else "Otomatik")
    assert [p.workers.itemText(i) for i in range(1, 9)] == [str(i) for i in range(1, 9)]
    assert [p.scale.itemText(i) for i in range(4)] == [
        "Native (off)" if en else "Yerel (kapalı)",
        "900p FSR",
        "720p FSR",
        "720p NIS",
    ]
    assert p.scale.count() == 8
    p.scale.setCurrentIndex(g.SCALES.index("540-linear"))
    p.texture.setCurrentIndex(g.TEXTURES.index("memory"))
    assert p.mode() == "perf@auto:540-linear:memory"
    assert p.launch_info()["texture"] == "memory"
    new_options = p.profile_data()
    p.flag_reset.click()
    assert p.mode() == "perf"
    p.apply_profile(new_options)
    assert p.mode() == "perf@auto:540-linear:memory"
    p.flag_reset.click()
    p.workers.setCurrentIndex(4)
    assert p.mode() == "perf@4:native"
    assert p.flag_reset.isEnabled()
    p.flag_reset.click()
    assert p.mode() == "perf"
    p.workers.setCurrentIndex(4)
    p.scale.setCurrentIndex(2)
    assert p.mode() == "perf@4:720-fsr"
    assert p.cfg.value("workers") == "4" and p.cfg.value("scale") == "720-fsr"
    p.aa.setCurrentIndex(1)
    p.grass.setCurrentIndex(2)
    assert p.mode() == "perf+0:off@4:720-fsr"
    p.aa.setCurrentIndex(0)
    p.grass.setCurrentIndex(0)

    exported = p.profile_data()
    assert exported["workers"] == "4" and exported["scale"] == "720-fsr"
    old = {
        "ayaz_profile": 1,
        "profile": "perf",
        "fps": 60,
        "record": False,
        "antialiasing": "auto",
        "grass": "auto",
    }
    p.apply_profile(old)
    assert p.workers.currentIndex() == 0 and p.scale.currentIndex() == 0
    assert p.mode() == "perf"
    p.apply_profile(exported)
    assert p.workers.currentIndex() == 4 and p.scale.currentIndex() == 2
    for bad in (
        {"workers": "9"},
        {"workers": 4},
        {"scale": "720"},
        {"scale": "native!"},
        {"texture": "unknown"},
    ):
        try:
            p.apply_profile({**exported, **bad})
            raise AssertionError("bad host profile accepted")
        except ValueError:
            pass

    p.workers.setCurrentIndex(0)
    p.scale.setCurrentIndex(0)
    p.record.setChecked(True)
    for i, expected in enumerate(
        [
            "trace-120",
            "perf-record",
            "auto-record",
            "record",
            "play-record",
            "base-record",
        ]
    ):
        p.profile.setCurrentIndex(i)
        assert p.record.isEnabled()
        p.record.setChecked(True)
        assert p.mode() == expected
    fallback = {
        **exported,
        "profile": "fallback",
        "fps": 60,
        "record": True,
        "workers": "4",
        "scale": "720-fsr",
    }
    p.apply_profile(fallback)
    assert not p.workers.isEnabled() and not p.scale.isEnabled()
    assert not p.texture.isEnabled()
    assert not p.record.isEnabled() and not p.record.isChecked()
    assert p.mode() == "fallback"
    assert p.launch_info()["workers"] == "auto"
    assert p.launch_info()["scale"] == "native"

    p.profile.setCurrentIndex(1)
    p.aa.setCurrentIndex(1)
    p.grass.setCurrentIndex(2)
    p.workers.setCurrentIndex(4)
    p.scale.setCurrentIndex(2)
    p.record.setChecked(False)
    assert p.mode() == "perf+0:off@4:720-fsr"
    p.profile.setCurrentIndex(7)
    assert not p.aa.isEnabled() and not p.grass.isEnabled()
    assert p.tabs[2].text() == g.t("Grafik ve CPU")
    assert p.flag_state.text() == (
        "Panel FastFlags are not applied in the Maximum FPS profile."
        if en
        else "Maksimum FPS profilinde panel FastFlag’leri uygulanmaz."
    )
    assert p.mode() == "max@4:720-fsr"
    p.record.setChecked(True)
    assert p.mode() == "max-record@4:720-fsr"
    p.tab(0)
    shot("target/max.png")
    p.record.setChecked(False)
    p.analysis.click()
    assert p.record.isChecked() and p.analysis.isChecked()
    assert p.mode() == "max-analysis@4:720-fsr"
    assert p.launch_info()["analysis"] and p.launch_info()["profile_name"].endswith(
        "V3"
    )
    assert g.t(p.launch_info()["profile_name"]) == (
        "Maximum FPS · V3" if en else "Maksimum FPS · V3"
    )
    shot("target/analysis.png")
    analysis = p.profile_data()
    p.record.setChecked(False)
    assert not p.analysis.isChecked() and p.mode() == "max@4:720-fsr"
    p.apply_profile(analysis)
    assert p.mode() == "max-analysis@4:720-fsr"
    p.profile.setCurrentIndex(1)
    assert not p.analysis.isChecked() and p.analysis.isHidden()
    p.profile.setCurrentIndex(7)
    assert not p.analysis.isChecked() and p.mode() == "max-record@4:720-fsr"
    p.tab(2)
    shot("target/host.png")
    info = p.launch_info()
    assert (
        info["profile"] == "max"
        and info["workers"] == "4"
        and info["scale"] == "720-fsr"
        and info["antialiasing"] == "auto"
        and info["grass"] == "auto"
        and info["record"] is True
    )
    p.profile.setCurrentIndex(1)
    assert p.aa.isEnabled() and p.grass.isEnabled()
    assert p.mode() == "perf-record+0:off@4:720-fsr"

    # Gamescope is checked at launch; an absent binary never starts the game.
    p.record.setChecked(False)
    p.workers.setCurrentIndex(0)
    p.scale.setCurrentIndex(2)
    assert p.needs_gamescope()
    saved_state = (
        g.BIN,
        g.shutil.which,
        g.QMessageBox,
        p.packages,
        p.running,
        p.pending,
        p.busy,
        p.active,
    )
    warnings = []

    class FakeMessageBox:
        @staticmethod
        def warning(*args):
            warnings.append(args[2])

    g.BIN = "/nonexistent/nightcap-perf"
    g.shutil.which = lambda name: None
    g.QMessageBox = FakeMessageBox
    p.packages = {"ayaz": "0.6.1"}
    p.running = p.pending = p.busy = p.active = False
    p.launch()
    assert len(warnings) == 1 and "Gamescope" in warnings[0]
    assert not p.pending
    p.scale.setCurrentIndex(0)
    assert not p.needs_gamescope()
    p.profile.setCurrentIndex(6)
    p.scale.setCurrentIndex(2)
    assert not p.needs_gamescope()
    (
        g.BIN,
        g.shutil.which,
        g.QMessageBox,
        p.packages,
        p.running,
        p.pending,
        p.busy,
        p.active,
    ) = saved_state

    p.profile.setCurrentIndex(0)
    p.fps.setCurrentIndex(g.targets.index(120))
    p.aa.setCurrentIndex(0)
    p.grass.setCurrentIndex(0)
    p.workers.setCurrentIndex(0)
    p.scale.setCurrentIndex(0)
    p.record.setChecked(True)


def check_recording(g, p, tmp):
    sample = tmp / "sample.json"
    previous = g.trace_file
    try:
        g.trace_file = lambda: sample
        marker = "a" * 32
        sample.write_text('[\n{"name":"ayaz:' + marker + '","ph":"C"},\n{}\n]\n')
        stamp = sample.stat().st_mtime_ns
        info = {**p.launch_info(), "record": True, "trace_id": marker}
        p.cfg.setValue("last_launch", g.json.dumps(info))
        assert p.recorded_launch(stamp) == info
        assert not p.recorded_launch(stamp + 1)
        # The new process started, but failed before replacing the old trace.
        failed = {**info, "trace_id": "b" * 32, "profile": "base"}
        p.cfg.setValue("last_launch", g.json.dumps(failed))
        assert not p.recorded_launch(stamp)
        assert not p.recorded_launch()
        p.cfg.setValue("last_launch", g.json.dumps(info))
    finally:
        g.trace_file = previous
