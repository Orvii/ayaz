mod cpu;
mod dialog;
mod frames;
mod gpu;
mod visual;
use std::path::{Path, PathBuf};
use std::{env, io, os::unix::process::CommandExt, process::Command, thread, time::Duration};
/// The Ayaz build of Nightcap.
const APP: &str = "io.github.Orvii.Ayaz";
/// The upstream Nightcap package, used by the compatibility profile.
const UPSTREAM: &str = "io.github.CoderDayton.nightcap";

/// Which Flatpak runs the Ayaz profiles.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Target {
    app: &'static str,
    branch: Option<&'static str>,
}
const AYAZ: Target = Target {
    app: APP,
    branch: None,
};
/// Ayaz builds before the io.github.Orvii.Ayaz ID were installed as a
/// branch of the upstream ID. Use that install until the new one is there.
const LEGACY: Target = Target {
    app: UPSTREAM,
    branch: Some("ayaz"),
};
fn installed(reference: &str) -> bool {
    Command::new("flatpak")
        .args(["info", "--user", reference])
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .status()
        .is_ok_and(|s| s.success())
}
fn target() -> Target {
    match env::var("AYAZ_TARGET").as_deref() {
        Ok("legacy") => return LEGACY,
        Ok("ayaz") => return AYAZ,
        _ => {}
    }
    if !installed(APP) && installed(&format!("{UPSTREAM}//ayaz")) {
        LEGACY
    } else {
        AYAZ
    }
}
fn trace_path_for(target: Target) -> io::Result<PathBuf> {
    let home = env::var_os("HOME").ok_or_else(|| io::Error::other("HOME bulunamadı"))?;
    Ok(PathBuf::from(home)
        .join(".var/app")
        .join(target.app)
        .join("cache/nightcap-perf.json"))
}
fn trace_path() -> io::Result<PathBuf> {
    trace_path_for(target())
}
fn auto_profile(cores: usize, helper: bool) -> &'static str {
    if helper || cores <= 4 {
        "share"
    } else {
        "base"
    }
}
struct Measurement {
    scores: cpu::Scores,
    threads: cpu::Threads,
    frames: Option<frames::Stats>,
    gpu: Option<gpu::Load>,
    details: String,
}
fn measured() -> io::Result<Measurement> {
    let window = frames::Window::begin(&trace_path()?);
    let sampler = gpu::Sampler::start();
    let measure = cpu::measure();
    let gpu = sampler.finish();
    let (scores, threads) = measure?;
    let (frame_line, frames) = match window.and_then(|w| w.finish().ok()) {
        Some((line, stats)) => (line, Some(stats)),
        None => ("Kare verisi yok. Kayıt profiliyle başlat.".into(), None),
    };
    let mut details = frame_line;
    if let Some(load) = gpu {
        details.push_str(&format!(
            "\nEkran kartı • Ortalama %{:.0} • En yüksek %{:.0}",
            load.average, load.peak
        ));
    }
    let line = cpu::threads_line(threads);
    if !line.is_empty() {
        details.push_str(&format!("\n{line}"));
    }
    Ok(Measurement {
        scores,
        threads,
        frames,
        gpu,
        details,
    })
}
/// One machine-readable line for the panel's measurement log.
fn record_json(m: &Measurement) -> String {
    let num = |v: Option<f64>| v.map_or_else(|| "null".to_string(), |x| format!("{x:.2}"));
    let f = m.frames;
    format!(
        concat!(
            r#"{{"ayaz_cpu":{},"discord_cpu":{},"openh264_cpu":{},"#,
            r#""top_thread":{},"busy_threads":{},"gpu_avg":{},"gpu_peak":{},"#,
            r#""fps":{},"low":{},"p99":{},"jitter":{},"frames":{}}}"#
        ),
        num(m.scores[0]),
        num(m.scores[1]),
        num(m.scores[2]),
        num(m.threads.map(|t| t.0)),
        m.threads.map_or_else(|| "null".into(), |t| t.1.to_string()),
        num(m.gpu.map(|g| g.average)),
        num(m.gpu.map(|g| g.peak)),
        num(f.map(|s| s.fps)),
        num(f.and_then(|s| s.low)),
        num(f.map(|s| s.p99)),
        num(f.map(|s| s.jitter)),
        f.map_or_else(|| "null".into(), |s| s.count.to_string()),
    )
}
fn options(profile: &str) -> io::Result<Vec<&'static str>> {
    let mut v = vec!["MOCKTAIL_FRAME_RATE_LIMIT=-1", "MOCKTAIL_OVERLAY_FPS=1"];
    if profile == "base" {
        return Ok(v);
    }
    v.extend([
        "MOCKTAIL_GRAPHICS_BACKEND=direct-vulkan",
        "MOCKTAIL_GAMEMODE=auto",
        "MOCKTAIL_ETC2_BC_TRANSCODE=1",
        "MOCKTAIL_ETC2_ENCODE_BUDGET=1",
        "MOCKTAIL_SMALL_TEXTURE_UPSCALE=1",
        "MOCKTAIL_PRESENT_MODE=auto",
    ]);
    match profile {
        "share" => v.extend(["MOCKTAIL_ENGINE_PUMP_REST=sleep", "MOCKTAIL_VSYNC=auto"]),
        "play" => v.push("MOCKTAIL_VSYNC=off"),
        _ => {
            return Err(io::Error::other(
                "Profil seçin: base, share, play, measure veya compare",
            ));
        }
    }
    Ok(v)
}
fn compare() -> io::Result<Option<String>> {
    let mut scores = [[None; 3]; 2];
    let mut details = String::new();
    for (i, instruction) in [
        "Discord ekran paylaşımını kapat.",
        "Discord ekran paylaşımını başlat.",
    ]
    .iter()
    .enumerate()
    {
        let prompt = format!(
            "{instruction} Her iki turda aynı oyun sahnesini kullan.\nOnaydan sonra oyuna dönmek için 5 saniyen var. Ardından 15 saniye CPU ve varsa kare süreleri ölçülecek."
        );
        if !dialog::confirm("Ayaz • Performans karşılaştırması", &prompt)? {
            return Ok(None);
        }
        thread::sleep(Duration::from_secs(5));
        let m = measured()?;
        scores[i] = m.scores;
        details.push_str(&format!("\n{}   {}", ["Kapalı", "Açık"][i], m.details));
    }
    Ok(Some(cpu::report(scores[0], Some(scores[1])) + &details))
}
const TARGETS: &[u32] = &[60, 75, 90, 100, 120, 144, 165, 30, 45, 50, 240];
fn paced_mode(mode: &str) -> io::Result<(&str, Option<u32>)> {
    let (profile, raw) = if let Some(v) = mode.strip_prefix("cap-") {
        ("perf", v)
    } else if let Some(v) = mode.strip_prefix("trace-") {
        ("perf-record", v)
    } else {
        return Ok((mode, None));
    };
    let fps = raw
        .parse::<u32>()
        .ok()
        .filter(|v| TARGETS.contains(v))
        .ok_or_else(|| io::Error::other("Geçersiz FPS hedefi"))?;
    Ok((profile, Some(fps)))
}
fn pick_target(prefix: &str) -> io::Result<Option<String>> {
    let items: Vec<(String, String)> = TARGETS
        .iter()
        .map(|fps| {
            (
                format!("{prefix}-{fps}"),
                format!("{fps} FPS • {:.2} ms", 1000.0 / *fps as f64),
            )
        })
        .collect();
    dialog::menu(
        "Ayaz • Sabit FPS",
        "Oyunun yoğun sahnelerde koruyabildiği bir hedef seç. Bu ayar sadece bu oturumda geçerli.",
        &items,
    )
}
fn launch(mode: &str) -> io::Result<Command> {
    launch_with(mode, target())
}
fn launch_with(mode: &str, ayaz: Target) -> io::Result<Command> {
    let login = mode.starts_with("login-");
    let (mode, flags) = visual::split(mode.strip_prefix("login-").unwrap_or(mode))?;
    let (mode, target) = paced_mode(mode)?;
    let local = mode != "fallback";
    let profile = match mode {
        "auto" => auto_profile(
            thread::available_parallelism()?.get(),
            cpu::helper_running()?,
        ),
        "record" | "perf-record" | "perf" => "share",
        "fallback" => "base",
        other => other,
    };
    let mut cmd = Command::new("flatpak");
    cmd.arg("run");
    let app = if local {
        if let Some(branch) = ayaz.branch {
            cmd.arg(format!("--branch={branch}"));
        }
        ayaz
    } else {
        cmd.arg("--branch=stable");
        Target {
            app: UPSTREAM,
            branch: Some("stable"),
        }
    };
    if login {
        cmd.arg("--env=MOCKTAIL_NATIVE_LOGIN=0");
    }
    for opt in options(profile)? {
        cmd.arg(format!("--env={opt}"));
    }
    if mode == "perf-record" {
        cmd.arg("--env=MOCKTAIL_FRAMES_ONLY=1");
    }
    if let Some(fps) = target {
        cmd.arg(format!("--env=NIGHTCAP_HOST_FPS={fps}"));
    }
    if let Some(json) = flags {
        cmd.arg(format!(
            "--env=MOCKTAIL_CLIENT_SETTINGS_OVERRIDES_JSON={json}"
        ));
    }
    cmd.arg(app.app);
    if matches!(mode, "record" | "perf-record") {
        cmd.arg("--profile").arg(trace_path_for(app)?);
    }
    Ok(cmd)
}
fn run() -> io::Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    if let [mode, file] = args.as_slice()
        && mode == "frames"
    {
        println!("{}", frames::analyze(Path::new(file))?);
        return Ok(());
    }
    if args.is_empty() && env::var_os("NIGHTCAP_BASIC_MENU").is_none() {
        let mut gui = Command::new("/usr/bin/python3");
        gui.args(["-I", "-c", include_str!("../gui.py")])
            .arg(env::current_exe()?);
        return Err(gui.exec());
    }
    if args == ["dashboard"] {
        println!("{}", frames::dashboard(&trace_path()?)?);
        return Ok(());
    }
    if args == ["status"] {
        println!("{}", cpu::game_open()?);
        return Ok(());
    }
    let arg = args.first().cloned();
    let dry = args.len() == 2 && args[1] == "--dry-run";
    if dry {
        println!("{:?}", launch(&args[0])?);
        return Ok(());
    }
    if args.len() > 1 {
        return Err(io::Error::other(
            "Kullanım: nightcap-perf [perf|perf-record|base|share|play|auto|record] [--dry-run] veya nightcap-perf measure|compare veya frames DOSYA",
        ));
    }
    let gui = arg.is_none();
    let mode = if let Some(a) = arg {
        a
    } else {
        let items: Vec<(String, String)> = [
            ("cap", "Sabit FPS • Hedef seç ve oyna"),
            ("trace", "Sabit FPS • Hedef seç ve kare sürelerini kaydet"),
            ("perf", "Yerel performans sürümü • Oyna"),
            (
                "perf-record",
                "Yerel performans sürümü • Yalnızca kare sürelerini kaydet",
            ),
            ("auto", "Otomatik • CPU sayısı ve OpenH264 sürecine göre"),
            ("record", "Kayıt • Yayın profiliyle kare sürelerini kaydet"),
            ("frames", "Son kaydın FPS ve kare süresi özeti"),
            ("base", "Karşılaştırma • Mevcut grafik ayarları + FPS"),
            ("share", "Yayın • Vulkan, düşük CPU bekleme yükü"),
            (
                "play",
                "Rekabetçi • Vulkan, VSync kapalı (yırtılma olabilir)",
            ),
            ("measure", "CPU ve varsa kare verisini ölç • 15 saniye"),
            ("compare", "Discord paylaşımını karşılaştır • İki tur ölçüm"),
        ]
        .iter()
        .map(|(k, v)| (k.to_string(), v.to_string()))
        .collect();
        let Some(choice) = dialog::menu(
            "Ayaz • Performans",
            "Oyun kapalıyken profil seç. CPU ölçümü için oyunu açık bırak.",
            &items,
        )?
        else {
            return Ok(());
        };
        choice
    };
    let mode = if matches!(mode.as_str(), "cap" | "trace") {
        let Some(picked) = pick_target(&mode)? else {
            return Ok(());
        };
        picked
    } else {
        mode
    };
    let msg = match mode.as_str() {
        "frames" => {
            frames::analyze(&trace_path()?).unwrap_or_else(|e| format!("Kayıt okunamadı. {e}"))
        }
        "measure" => {
            let m = measured()?;
            let text = cpu::report(m.scores, None) + "\n" + &m.details;
            if gui {
                text
            } else {
                // The panel strips this line from the text and logs it.
                println!("{text}\nAYAZ_JSON {}", record_json(&m));
                return Ok(());
            }
        }
        "compare" => match compare()? {
            Some(msg) => msg,
            None => return Ok(()),
        },
        _ => {
            let mut cmd = launch(&mode)?;
            if cpu::game_open()? {
                "Oyun açık. Oyunu kapattıktan sonra profili yeniden seç.".to_string()
            } else {
                if matches!(
                    paced_mode(visual::split(mode.strip_prefix("login-").unwrap_or(&mode))?.0)?.0,
                    "record" | "perf-record"
                ) {
                    let warning = "Bu mod önceki performans kaydının üzerine yazar. Kayıt oyun kapanana kadar büyür ve performansı etkileyebilir. Kısa bir ölçüm için başlatılsın mı?";
                    if gui && !dialog::confirm("Ayaz", warning)? {
                        return Ok(());
                    }
                    let path = trace_path()?;
                    if path.is_symlink() {
                        return Err(io::Error::other("Kayıt yolu sembolik bağlantı."));
                    }
                }
                return Err(cmd.exec());
            }
        }
    };
    if gui || mode == "compare" {
        dialog::message("Ayaz", &msg)?;
    } else {
        println!("{msg}")
    }
    Ok(())
}
fn main() -> io::Result<()> {
    run()
}
#[cfg(test)]
mod tests {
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
            threads: Some((46.2, 4)),
            frames: None,
            gpu: Some(gpu::Load {
                average: 80.,
                peak: 100.,
            }),
            details: String::new(),
        };
        let json = record_json(&m);
        assert!(json.starts_with(r#"{"ayaz_cpu":139.10,"discord_cpu":11.30,"openh264_cpu":null"#));
        assert!(json.contains(r#""busy_threads":4,"gpu_avg":80.00"#));
        assert!(json.ends_with(r#""jitter":null,"frames":null}"#));
    }
    #[test]
    fn selection() {
        assert_eq!(auto_profile(4, false), "share");
        assert_eq!(auto_profile(12, true), "share");
        assert_eq!(auto_profile(12, false), "base");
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
}
