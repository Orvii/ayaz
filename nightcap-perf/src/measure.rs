use super::{cpu, dialog, frames, gpu, trace_path};
use std::{io, thread, time::Duration};

pub(super) struct Measurement {
    pub(super) scores: cpu::Scores,
    pub(super) threads: Option<cpu::Threads>,
    pub(super) frames: Option<frames::Stats>,
    pub(super) gpu: Option<gpu::Load>,
    pub(super) details: String,
}
pub(super) fn measured() -> io::Result<Measurement> {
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
    if let Some(peak) = gpu.and_then(|g| g.vram_pct) {
        details.push_str(&format!("\nVRAM • En yüksek %{peak:.1}"));
    }
    if scores[0].is_some()
        && let Some(advice) = gpu::advice(gpu, threads.map(|t| t.hottest))
    {
        details.push_str(&format!("\n{advice}"));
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
pub(super) fn record_json(m: &Measurement) -> String {
    let num = |v: Option<f64>| v.map_or_else(|| "null".to_string(), |x| format!("{x:.2}"));
    let f = m.frames;
    format!(
        concat!(
            r#"{{"ayaz_cpu":{},"discord_cpu":{},"openh264_cpu":{},"#,
            r#""top_thread":{},"busy_threads":{},"gpu_avg":{},"gpu_peak":{},"#,
            r#""top_wait":{},"vram_pct":{},"fps":{},"low":{},"p99":{},"low_01":{},"jitter":{},"frames":{}}}"#
        ),
        num(m.scores[0]),
        num(m.scores[1]),
        num(m.scores[2]),
        num(m.threads.map(|t| t.hottest)),
        m.threads
            .map_or_else(|| "null".into(), |t| t.busy.to_string()),
        num(m.gpu.map(|g| g.average)),
        num(m.gpu.map(|g| g.peak)),
        num(m.threads.and_then(|t| t.runnable_wait)),
        num(m.gpu.and_then(|g| g.vram_pct)),
        num(f.map(|s| s.fps)),
        num(f.and_then(|s| s.low)),
        num(f.map(|s| s.p99)),
        num(f.and_then(|s| s.low_01)),
        num(f.map(|s| s.jitter)),
        f.map_or_else(|| "null".into(), |s| s.count.to_string()),
    )
}
pub(super) fn compare() -> io::Result<Option<String>> {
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
