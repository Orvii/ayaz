mod analysis;
mod cpu;
mod dialog;
mod frames;
mod gpu;
mod measure;
#[cfg(test)]
use measure::Measurement;
use measure::{compare, measured, record_json};
mod launch;
mod visual;
use launch::{TARGETS, launch_with};
#[cfg(test)]
use launch::{auto_profile, options};
#[cfg(test)]
mod tests;
use std::path::{Path, PathBuf};
use std::{env, io, os::unix::process::CommandExt, process::Command};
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
        println!("{:?}", launch_with(&args[0], target())?);
        return Ok(());
    }
    if args.len() > 1 {
        return Err(io::Error::other(
            "Kullanım: nightcap-perf [perf|perf-record|max|max-record|dev-max|base|share|play|auto|record] [--dry-run] veya nightcap-perf measure|compare veya frames DOSYA",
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
            ("max", "Maksimum FPS • Vulkan, VSync kapalı, özel doku yok"),
            (
                "dev-max",
                "Geliştirici • Maksimum FPS ve yerel performans günlüğü",
            ),
            ("auto", "Otomatik • CPU, VRAM ve OpenH264 sürecine göre"),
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
            let mut cmd = launch_with(&mode, target())?;
            if cpu::game_open()? {
                "Oyun açık. Oyunu kapattıktan sonra profili yeniden seç.".to_string()
            } else {
                if cmd.get_args().any(|arg| arg == "--profile") {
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
