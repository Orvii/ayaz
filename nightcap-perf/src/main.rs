mod cpu;
mod frames;
mod visual;
use std::path::{Path, PathBuf};
use std::{env, io, os::unix::process::CommandExt, process::Command, thread, time::Duration};
const APP: &str = "io.github.CoderDayton.nightcap";

fn trace_path() -> io::Result<PathBuf> {
    let home = env::var_os("HOME").ok_or_else(|| io::Error::other("HOME bulunamadı"))?;
    Ok(PathBuf::from(home)
        .join(".var/app")
        .join(APP)
        .join("cache/nightcap-perf.json"))
}
fn auto_profile(cores: usize, helper: bool) -> &'static str {
    if helper || cores <= 4 {
        "share"
    } else {
        "base"
    }
}
fn measured() -> io::Result<(cpu::Scores, String)> {
    let window = frames::Window::begin(&trace_path()?);
    let (scores, threads) = cpu::measure()?;
    let details = window
        .and_then(|w| w.finish().ok())
        .unwrap_or_else(|| "Kare verisi yok. Kayıt profiliyle başlat.".into());
    Ok((
        scores,
        if threads.is_empty() {
            details
        } else {
            format!("{details}\n{threads}")
        },
    ))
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
        if !Command::new("kdialog")
            .args([
                "--title",
                "Ayaz • Performans karşılaştırması",
                "--yesno",
                &prompt,
            ])
            .status()?
            .success()
        {
            return Ok(None);
        }
        thread::sleep(Duration::from_secs(5));
        let (sample, frames) = measured()?;
        scores[i] = sample;
        details.push_str(&format!("\n{}   {frames}", ["Kapalı", "Açık"][i]));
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
    let mut cmd = Command::new("kdialog");
    cmd.args([
        "--title",
        "Ayaz • Sabit FPS",
        "--menu",
        "Oyunun yoğun sahnelerde koruyabildiği bir hedef seç. Bu ayar sadece bu oturumda geçerli.",
    ]);
    for fps in TARGETS {
        cmd.arg(format!("{prefix}-{fps}"))
            .arg(format!("{fps} FPS • {:.2} ms", 1000.0 / *fps as f64));
    }
    let choice = cmd.output()?;
    Ok(choice
        .status
        .success()
        .then(|| String::from_utf8_lossy(&choice.stdout).trim().to_owned()))
}
fn launch(mode: &str) -> io::Result<Command> {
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
    cmd.arg("run").arg(if local {
        "--branch=ayaz"
    } else {
        "--branch=stable"
    });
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
    cmd.arg(APP);
    if matches!(mode, "record" | "perf-record") {
        cmd.arg("--profile").arg(trace_path()?);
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
        let menu = Command::new("kdialog")
            .args([
                "--title",
                "Ayaz • Performans",
                "--menu",
                "Oyun kapalıyken profil seç. CPU ölçümü için oyunu açık bırak.",
                "cap",
                "Sabit FPS • Hedef seç ve oyna",
                "trace",
                "Sabit FPS • Hedef seç ve kare sürelerini kaydet",
                "perf",
                "Yerel performans sürümü • Oyna",
                "perf-record",
                "Yerel performans sürümü • Yalnızca kare sürelerini kaydet",
                "auto",
                "Otomatik • CPU sayısı ve OpenH264 sürecine göre",
                "record",
                "Kayıt • Yayın profiliyle kare sürelerini kaydet",
                "frames",
                "Son kaydın FPS ve kare süresi özeti",
                "base",
                "Karşılaştırma • Mevcut grafik ayarları + FPS",
                "share",
                "Yayın • Vulkan, düşük CPU bekleme yükü",
                "play",
                "Rekabetçi • Vulkan, VSync kapalı (yırtılma olabilir)",
                "measure",
                "CPU ve varsa kare verisini ölç • 15 saniye",
                "compare",
                "Discord paylaşımını karşılaştır • İki tur ölçüm",
            ])
            .output()?;
        if !menu.status.success() {
            return Ok(());
        }
        String::from_utf8_lossy(&menu.stdout).trim().to_owned()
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
            let (scores, details) = measured()?;
            cpu::report(scores, None) + "\n" + &details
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
                    if gui
                        && !Command::new("kdialog")
                            .args(["--yesno", warning])
                            .status()?
                            .success()
                    {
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
        Command::new("kdialog").args(["--msgbox", &msg]).status()?;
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
        for (mode, branch) in [
            ("login-cap-120+0:off", "ayaz"),
            ("login-fallback", "stable"),
        ] {
            let cmd = launch(mode).unwrap();
            assert!(cmd.get_args().any(|v| v == "--env=MOCKTAIL_NATIVE_LOGIN=0"));
            assert!(
                cmd.get_args()
                    .any(|v| v.to_str() == Some(&format!("--branch={branch}")))
            );
            if branch == "ayaz" {
                assert!(cmd.get_args().any(|v| v == "--env=NIGHTCAP_HOST_FPS=120"));
            }
        }
        assert!(
            !launch("cap-120")
                .unwrap()
                .get_args()
                .any(|v| v == "--env=MOCKTAIL_NATIVE_LOGIN=0")
        );
    }
    #[test]
    fn branches_and_recording() {
        for mode in ["perf", "perf-record", "base", "share", "play", "record"] {
            let cmd = launch(mode).unwrap();
            let has = |key: &str| cmd.get_args().any(|v| v == key);
            assert!(has("--branch=ayaz"));
            assert!(!has("--branch=stable"));
            assert_eq!(has("--env=MOCKTAIL_FRAMES_ONLY=1"), mode == "perf-record");
            assert_eq!(has("--profile"), mode.ends_with("record"));
        }
        assert!(launch("invalid").is_err());
    }
    #[test]
    fn pacing_options() {
        for fps in TARGETS {
            for prefix in ["cap", "trace"] {
                let cmd = launch(&format!("{prefix}-{fps}")).unwrap();
                let has = |key: &str| cmd.get_args().any(|v| v == key);
                assert!(has("--branch=ayaz"));
                assert!(has(&format!("--env=NIGHTCAP_HOST_FPS={fps}")));
                assert!(has("--env=MOCKTAIL_FRAME_RATE_LIMIT=-1"));
                assert_eq!(has("--profile"), prefix == "trace");
            }
        }
        assert!(launch("cap-0").is_err());
        assert!(launch("trace-999").is_err());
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
