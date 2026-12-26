use super::*;
#[test]
fn login_preserves_profile() {
    for (mode, app) in [("login-cap-120+0:off", APP), ("login-fallback", UPSTREAM)] {
        let cmd = launch_with(mode, AYAZ).unwrap();
        assert!(cmd.get_args().any(|v| v == "--env=MOCKTAIL_NATIVE_LOGIN=0"));
        assert!(cmd.get_args().any(|v| v == app));
        assert_eq!(
            cmd.get_args().any(|v| v == "--branch=stable"),
            app == UPSTREAM
        );
        if app == APP {
            assert!(cmd.get_args().any(|v| v == "--env=NIGHTCAP_HOST_FPS=120"));
        }
    }
    assert!(
        !launch_with("cap-120", AYAZ)
            .unwrap()
            .get_args()
            .any(|v| v == "--env=MOCKTAIL_NATIVE_LOGIN=0")
    );
}
#[test]
fn branches_and_recording() {
    for mode in ["perf", "perf-record", "base", "share", "play", "record"] {
        let cmd = launch_with(mode, AYAZ).unwrap();
        let has = |key: &str| cmd.get_args().any(|v| v == key);
        assert!(has(APP));
        assert!(!has(UPSTREAM) && !has("--branch=stable"));
        assert_eq!(has("--env=MOCKTAIL_FRAMES_ONLY=1"), mode == "perf-record");
        assert_eq!(has("--profile"), mode.ends_with("record"));
    }
    assert!(launch_with("invalid", AYAZ).is_err());
}
#[test]
fn pacing_options() {
    for fps in TARGETS {
        for prefix in ["cap", "trace"] {
            let cmd = launch_with(&format!("{prefix}-{fps}"), AYAZ).unwrap();
            let has = |key: &str| cmd.get_args().any(|v| v == key);
            assert!(has(APP));
            assert!(has(&format!("--env=NIGHTCAP_HOST_FPS={fps}")));
            assert!(has("--env=MOCKTAIL_FRAME_RATE_LIMIT=-1"));
            assert_eq!(has("--profile"), prefix == "trace");
        }
    }
    assert!(launch_with("cap-0", AYAZ).is_err());
    assert!(launch_with("trace-999", AYAZ).is_err());
}
#[test]
fn legacy_install() {
    let cmd = launch_with("perf-record", LEGACY).unwrap();
    let args: Vec<_> = cmd.get_args().filter_map(|a| a.to_str()).collect();
    assert!(args.contains(&"--branch=ayaz") && args.contains(&UPSTREAM));
    let trace = args.iter().position(|a| *a == "--profile").unwrap() + 1;
    assert!(args[trace].contains(UPSTREAM));
    let cmd = launch_with("fallback", LEGACY).unwrap();
    assert!(cmd.get_args().any(|a| a == "--branch=stable"));
}
#[test]
fn record_line() {
    let m = Measurement {
        scores: [Some(139.1), Some(11.3), None],
        threads: Some(cpu::Threads {
            hottest: 46.2,
            busy: 4,
            runnable_wait: Some(2.),
        }),
        frames: None,
        gpu: Some(gpu::Load {
            average: 80.,
            peak: 100.,
            vram_pct: Some(74.),
        }),
        details: String::new(),
    };
    let json = record_json(&m);
    assert!(json.starts_with(r#"{"ayaz_cpu":139.10,"discord_cpu":11.30,"openh264_cpu":null"#));
    assert!(json.contains(r#""busy_threads":4,"gpu_avg":80.00"#));
    assert!(json.contains(r#""top_wait":2.00,"vram_pct":74.00"#));
    assert!(json.ends_with(r#""jitter":null,"frames":null}"#));
}
#[test]
fn selection() {
    assert_eq!(auto_profile(4, false, None), "share");
    assert_eq!(auto_profile(12, true, None), "share");
    assert_eq!(auto_profile(12, false, None), "base");
    assert_eq!(auto_profile(12, false, Some(4096)), "share");
    assert_eq!(auto_profile(12, false, Some(8192)), "base");
}
#[test]
fn profiles() {
    for p in ["base", "share", "play"] {
        let opts = options(p).unwrap();
        assert!(opts.contains(&"MOCKTAIL_FRAME_RATE_LIMIT=-1"));
        assert!(!opts.iter().any(|v| v.contains("FFLAG")));
        assert_eq!(
            opts.contains(&"MOCKTAIL_ENGINE_PUMP_REST=sleep"),
            p == "share"
        )
    }
    assert!(options("other").is_err())
}

#[test]
fn host_profiles_and_scalers() {
    for (preset, width, height, filter) in [
        ("720-fsr", "1280", "720", "fsr"),
        ("900-fsr", "1600", "900", "fsr"),
        ("720-nis", "1280", "720", "nis"),
    ] {
        for workers in 1..=8 {
            let cmd = launch_with(&format!("login-max-record@{workers}:{preset}"), AYAZ).unwrap();
            assert_eq!(cmd.get_program(), "gamescope");
            let args: Vec<_> = cmd.get_args().map(|a| a.to_str().unwrap()).collect();
            let expected = [
                "-w", width, "-h", height, "-W", "1920", "-H", "1080", "-F", filter, "--",
                "flatpak", "run",
            ];
            assert!(args.windows(expected.len()).any(|w| w == expected));
            assert!(args.contains(&format!("--env=MOCKTAIL_WIN_WIDTH={width}").as_str()));
            assert!(args.contains(&format!("--env=MOCKTAIL_WIN_HEIGHT={height}").as_str()));
            assert!(args.contains(&"--env=AYAZ_TRANSIENT_WINDOW=1"));
            assert!(args.contains(&"--env=MOCKTAIL_WIN_HIGH_DPI=0"));
            assert!(args.contains(&format!("--env=AYAZ_TEXTURE_WORKERS={workers}").as_str()));
            for opt in [
                "--env=MOCKTAIL_NATIVE_LOGIN=0",
                "--env=MOCKTAIL_VSYNC=off",
                "--env=MOCKTAIL_OVERLAY_FPS=0",
                "--env=MOCKTAIL_ENGINE_PUMP_REST=sleep",
                "--env=MOCKTAIL_TEXTURE_OVERRIDES=0",
                "--env=MOCKTAIL_ASSET_OVERLAY=0",
                "--env=MOCKTAIL_PHYSICS_WORKER_MODE=auto",
                "--env=MOCKTAIL_MULTITHREADED_RENDERING=0",
                "--env=MOCKTAIL_SMALL_TEXTURE_UPSCALE=1",
                "--env=MOCKTAIL_FRAMES_ONLY=1",
                "--profile",
            ] {
                assert!(args.contains(&opt), "{opt}");
            }
            assert!(!args.iter().any(|s| s.contains("CLIENT_SETTINGS")));
        }
    }
}

#[test]
fn native_and_invalid_modes() {
    let cmd = launch_with("trace-75+2:still@1:native", AYAZ).unwrap();
    assert_eq!(cmd.get_program(), "flatpak");
    assert!(
        cmd.get_args()
            .any(|arg| arg == "--env=NIGHTCAP_HOST_FPS=75")
    );
    assert!(
        cmd.get_args()
            .any(|arg| arg == "--env=AYAZ_TEXTURE_WORKERS=1")
    );
    for invalid in [
        "perf@0:native",
        "base@9:720-fsr",
        "perf@+1:native",
        "base@2:720",
        "base@1:native@1:native",
        "max+0:off",
        "max-record+2:still@1:native",
        "fallback@2:720-fsr",
        "fallback-record",
        "max-record-record",
        "max@2:--help",
    ] {
        assert!(launch_with(invalid, AYAZ).is_err(), "{invalid}");
    }
}

#[test]
fn frames_only_preserves_profiles() {
    for profile in ["base", "perf", "max", "play", "auto"] {
        let cmd = launch_with(&format!("{profile}@auto:720-nis"), AYAZ).unwrap();
        let trace = launch_with(&format!("{profile}-record@auto:720-nis"), AYAZ).unwrap();
        assert_eq!(cmd.get_program(), trace.get_program());
        assert!(trace.get_args().any(|a| a == "--profile"));
        assert!(
            trace
                .get_args()
                .any(|a| a == "--env=MOCKTAIL_FRAMES_ONLY=1")
        );
        assert!(
            cmd.get_args().eq(trace
                .get_args()
                .take_while(|a| *a != "--profile")
                .filter(|a| *a != "--env=MOCKTAIL_FRAMES_ONLY=1"))
        );
    }
}

#[test]
fn trace_identity_is_scoped_to_recording() {
    let id = "0123456789abcdef0123456789abcdef";
    let cmd = launch_with(&format!("max-record@4:720-fsr#{id}"), AYAZ).unwrap();
    assert!(
        cmd.get_args()
            .any(|a| a == format!("--env=AYAZ_TRACE_ID={id}").as_str())
    );
    assert!(launch_with(&format!("max#{id}"), AYAZ).is_err());
    assert!(launch_with("record#not-an-id", AYAZ).is_err());
}

#[test]
fn analysis_only_changes_instrumentation() {
    let normal = launch_with("max-record@4:720-fsr", AYAZ).unwrap();
    let analysis = launch_with("max-analysis@4:720-fsr", AYAZ).unwrap();
    let extra = "--env=AYAZ_HOST_PROFILE=1";
    assert!(analysis.get_args().any(|a| a == extra));
    assert!(
        normal
            .get_args()
            .eq(analysis.get_args().filter(|a| *a != extra))
    );
    assert!(launch_with("max-analysis+0:off", AYAZ).is_err());
    assert!(launch_with("perf-analysis", AYAZ).is_err());
    let login = launch_with("login-max-analysis#0123456789abcdef0123456789abcdef", AYAZ).unwrap();
    assert!(login.get_args().any(|a| a == "--profile"));
    assert!(
        login
            .get_args()
            .any(|a| a == "--env=MOCKTAIL_FRAMES_ONLY=1")
    );
}

#[test]
fn texture_wave32_is_opt_in_and_preserves_other_options() {
    for mode in [
        "perf",
        "max",
        "max-record",
        "cap-120",
        "perf+2:still@4:720-fsr",
    ] {
        let default = launch_with(mode, AYAZ).unwrap();
        let enabled = launch_with(&format!("wave32-{mode}"), AYAZ).unwrap();
        let args = |cmd: &Command| {
            cmd.get_args()
                .map(|x| x.to_string_lossy().into_owned())
                .collect::<Vec<_>>()
        };
        let a = args(&default);
        let b = args(&enabled);
        assert!(a.iter().any(|v| v == "--env=AYAZ_ETC2_WAVE_SIZE=auto"));
        assert!(b.iter().any(|v| v == "--env=AYAZ_ETC2_WAVE_SIZE=32"));
        assert_eq!(
            a.iter()
                .filter(|v| !v.contains("AYAZ_ETC2_WAVE_SIZE"))
                .collect::<Vec<_>>(),
            b.iter()
                .filter(|v| !v.contains("AYAZ_ETC2_WAVE_SIZE"))
                .collect::<Vec<_>>()
        );
    }
    let cmd = launch_with("login-wave32-perf", AYAZ).unwrap();
    assert!(cmd.get_args().any(|x| x == "--env=AYAZ_ETC2_WAVE_SIZE=32"));
    assert!(launch_with("wave32-fallback", AYAZ).is_err());
    assert!(
        !launch_with("fallback", AYAZ)
            .unwrap()
            .get_args()
            .any(|x| x.to_string_lossy().contains("AYAZ_ETC2_WAVE_SIZE"))
    );
}
