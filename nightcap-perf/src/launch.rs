use super::{Target, UPSTREAM, cpu, gpu, trace_path_for, visual};
use std::{io, process::Command, thread};

#[derive(PartialEq)]
struct Host<'a> {
    workers: &'a str,
    scale: Option<(&'static str, &'static str, &'static str)>,
    texture: &'a str,
}

impl Default for Host<'_> {
    fn default() -> Self {
        Self {
            workers: "auto",
            scale: None,
            texture: "auto",
        }
    }
}

impl<'a> Host<'a> {
    fn parse(input: &'a str) -> io::Result<(&'a str, Self)> {
        let Some((mode, suffix)) = input.split_once('@') else {
            return Ok((input, Self::default()));
        };
        let invalid = || io::Error::other("Geçersiz doku işçisi veya ölçekleme seçimi.");
        let (workers, preset) = suffix.split_once(':').ok_or_else(invalid)?;
        let (preset, texture) = preset.split_once(':').unwrap_or((preset, "auto"));
        if !matches!(texture, "auto" | "quality" | "memory") {
            return Err(invalid());
        }
        if workers != "auto" && !matches!(workers.as_bytes(), [b'1'..=b'8']) {
            return Err(invalid());
        }
        let scale = match preset {
            "native" => None,
            "720-fsr" => Some(("1280", "720", "fsr")),
            "720-nis" => Some(("1280", "720", "nis")),
            "900-fsr" => Some(("1600", "900", "fsr")),
            "900-linear" => Some(("1600", "900", "linear")),
            "720-linear" => Some(("1280", "720", "linear")),
            "540-fsr" => Some(("960", "540", "fsr")),
            "540-linear" => Some(("960", "540", "linear")),
            _ => return Err(invalid()),
        };
        Ok((
            mode,
            Self {
                workers,
                scale,
                texture,
            },
        ))
    }

    fn command(&self) -> Command {
        let Some((width, height, filter)) = self.scale else {
            return Command::new("flatpak");
        };
        // Keep the nested Wayland socket visible to the Flatpak without granting X11 access.
        let mut cmd = Command::new("gamescope");
        cmd.args([
            "-f",
            "--expose-wayland",
            "--force-windows-fullscreen",
            "-w",
            width,
            "-h",
            height,
            "-W",
            "1920",
            "-H",
            "1080",
            "-F",
            filter,
            "--",
            "flatpak",
        ]);
        cmd
    }
}

pub(super) fn auto_profile(cores: usize, helper: bool, vram_mib: Option<u64>) -> &'static str {
    const LOW_VRAM_MIB: u64 = 4096;
    if helper || cores <= 4 || vram_mib.is_some_and(|v| v <= LOW_VRAM_MIB) {
        "share"
    } else {
        "base"
    }
}
pub(super) fn options(profile: &str) -> io::Result<Vec<&'static str>> {
    // The FPS HUD adds a compositing pass. Frame-only traces do not need it.
    let overlay = if profile == "max" {
        "MOCKTAIL_OVERLAY_FPS=0"
    } else {
        "MOCKTAIL_OVERLAY_FPS=1"
    };
    let mut v = vec!["MOCKTAIL_FRAME_RATE_LIMIT=-1", overlay];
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
        "max" => v.extend([
            "MOCKTAIL_ENGINE_PUMP_REST=sleep",
            "MOCKTAIL_VSYNC=off",
            "MOCKTAIL_TEXTURE_OVERRIDES=0",
            "MOCKTAIL_ASSET_OVERLAY=0",
            "MOCKTAIL_MULTITHREADED_RENDERING=0",
            "MOCKTAIL_PHYSICS_WORKER_MODE=auto",
        ]),
        "play" => v.push("MOCKTAIL_VSYNC=off"),
        _ => {
            return Err(io::Error::other("Profil seçin: base, share, play, max"));
        }
    }
    Ok(v)
}
pub(super) const TARGETS: &[u32] = &[60, 75, 90, 100, 120, 144, 165, 30, 45, 50, 240];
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
pub(super) fn launch_with(mode: &str, ayaz: Target) -> io::Result<Command> {
    let (mode, trace_id) = match mode.split_once('#') {
        Some((base, id)) if id.len() == 32 && id.bytes().all(|b| b.is_ascii_hexdigit()) => {
            (base, Some(id))
        }
        Some(_) => return Err(io::Error::other("Invalid recording ID")),
        None => (mode, None),
    };
    let (mode, host) = Host::parse(mode)?;
    let login = mode.starts_with("login-");
    let (mode, flags) = visual::split(mode.strip_prefix("login-").unwrap_or(mode))?;
    let (mode, target) = paced_mode(mode)?;
    let analysis = mode == "max-analysis";
    let record = analysis || mode == "record" || mode.ends_with("-record");
    let frames_only = record && mode != "record";
    let mode = match mode {
        "max-record" | "max-analysis" => "max",
        "play-record" => "play",
        "auto-record" => "auto",
        "base-record" => "base",
        other => other,
    };
    if (mode == "fallback" && host != Host::default()) || (mode == "max" && flags.is_some()) {
        return Err(io::Error::other(
            "Seçilen ayarlar bu profille kullanılamaz.",
        ));
    }
    let local = mode != "fallback";
    let profile = match mode {
        "auto" => auto_profile(
            thread::available_parallelism()?.get(),
            cpu::helper_running()?,
            gpu::single_card_mib(),
        ),
        "record" | "perf-record" | "perf" => "share",
        "fallback" => "base",
        other => other,
    };
    let mut cmd = host.command();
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
    // Explicit quality selection replaces profile defaults, not duplicate
    // --env arguments. Low-VRAM emergency BC fallback remains in Player.
    for opt in options(profile)? {
        if host.texture != "auto"
            && (opt.starts_with("MOCKTAIL_ETC2_BC_TRANSCODE=")
                || opt.starts_with("MOCKTAIL_ETC2_ENCODE_BUDGET=")
                || opt.starts_with("MOCKTAIL_SMALL_TEXTURE_UPSCALE="))
        {
            continue;
        }
        cmd.arg(format!("--env={opt}"));
    }
    match host.texture {
        "quality" => {
            cmd.args([
                "--env=MOCKTAIL_ETC2_BC_TRANSCODE=0",
                "--env=MOCKTAIL_ETC2_ENCODE_BUDGET=0",
                "--env=MOCKTAIL_SMALL_TEXTURE_UPSCALE=1",
            ]);
        }
        "memory" => {
            cmd.args([
                "--env=MOCKTAIL_ETC2_BC_TRANSCODE=1",
                "--env=MOCKTAIL_ETC2_ENCODE_BUDGET=1",
                "--env=MOCKTAIL_SMALL_TEXTURE_UPSCALE=1",
            ]);
        }
        _ => {}
    }
    if local {
        cmd.arg(format!("--env=AYAZ_TEXTURE_WORKERS={}", host.workers));
    }
    if let Some((width, height, _)) = host.scale {
        cmd.arg(format!("--env=MOCKTAIL_WIN_WIDTH={width}"))
            .arg(format!("--env=MOCKTAIL_WIN_HEIGHT={height}"))
            .arg("--env=MOCKTAIL_WIN_HIGH_DPI=0")
            .arg("--env=AYAZ_TRANSIENT_WINDOW=1");
    }
    if let Some(id) = trace_id {
        if !record {
            return Err(io::Error::other("Recording ID without recording"));
        }
        cmd.arg(format!("--env=AYAZ_TRACE_ID={id}"));
    }
    if frames_only {
        cmd.arg("--env=MOCKTAIL_FRAMES_ONLY=1");
    }
    if analysis {
        cmd.arg("--env=AYAZ_HOST_PROFILE=1");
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
    if record {
        cmd.arg("--profile").arg(trace_path_for(app)?);
    }
    Ok(cmd)
}
