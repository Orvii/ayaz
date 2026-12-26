//! GPU load while measuring. amdgpu exposes gpu_busy_percent in sysfs; other
//! drivers do not, so the result is None there.
use std::{
    fs,
    path::{Path, PathBuf},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread::{self, JoinHandle},
    time::Duration,
};

fn devices() -> Vec<PathBuf> {
    let Ok(cards) = fs::read_dir("/sys/class/drm") else {
        return Vec::new();
    };
    cards
        .flatten()
        .filter(|card| {
            let name = card.file_name();
            let name = name.to_string_lossy();
            name.starts_with("card") && !name.contains('-')
        })
        .map(|card| card.path().join("device"))
        .filter(|path| path.is_dir())
        .collect()
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Load {
    pub average: f64,
    pub peak: f64,
    pub vram_pct: Option<f64>,
}

fn read_counter(device: &Path, key: &str) -> Option<u64> {
    fs::read_to_string(device.join(key))
        .ok()?
        .trim()
        .parse()
        .ok()
}

pub fn single_card_mib() -> Option<u64> {
    let devices = devices();
    let [card] = devices.as_slice() else {
        return None;
    };
    read_counter(card, "mem_info_vram_total")
        .filter(|&v| v > 0)
        .map(|v| v.div_ceil(1 << 20))
}

fn memory_percent(used: u64, total: u64) -> Option<f64> {
    (total > 0 && used <= total).then(|| 100. * used as f64 / total as f64)
}

#[derive(Default, Clone)]
struct Samples {
    busy: Vec<f64>,
    peak_memory: Option<f64>,
}

impl Samples {
    fn poll(&mut self, card: &Path) {
        if let Some(v) = read_counter(card, "gpu_busy_percent").filter(|&v| v <= 100) {
            self.busy.push(v as f64);
        }
        if let (Some(used), Some(total)) = (
            read_counter(card, "mem_info_vram_used"),
            read_counter(card, "mem_info_vram_total"),
        ) && let Some(pct) = memory_percent(used, total)
        {
            self.peak_memory = Some(pct.max(self.peak_memory.unwrap_or_default()));
        }
    }
}

// These are device-wide counters, not per-process attribution. Never mix devices.
fn summarize(per_card: &[Samples]) -> Option<Load> {
    per_card
        .iter()
        .filter(|s| !s.busy.is_empty())
        .map(|s| Load {
            average: s.busy.iter().sum::<f64>() / s.busy.len() as f64,
            peak: s.busy.iter().copied().fold(0., f64::max),
            vram_pct: s.peak_memory,
        })
        .max_by(|a, b| a.average.total_cmp(&b.average))
}

pub fn advice(load: Option<Load>, hottest: Option<f64>) -> Option<&'static str> {
    const HIGH_VRAM: f64 = 90.;
    const HIGH_GPU: f64 = 95.;
    const LOW_GPU: f64 = 80.;
    const HIGH_THREAD: f64 = 90.;
    let card = load?;
    if card.vram_pct.is_some_and(|v| v >= HIGH_VRAM) {
        Some("VRAM kullanımı yüksek. Maksimum FPS ile özel dokuları kapatıp tekrar ölç.")
    } else if card.average >= HIGH_GPU {
        Some("Sistem GPU yükü yüksek. Aynı sahnede 720p FSR ile yerel çözünürlüğü karşılaştır.")
    } else if card.average < LOW_GPU && hottest.is_some_and(|t| t >= HIGH_THREAD) {
        Some(
            "Bir iş parçacığı yoğun. FPS sınırını kontrol et; yükleme takılıyorsa otomatik ve 2 doku işçisini karşılaştır.",
        )
    } else {
        None
    }
}

pub struct Sampler {
    stop: Arc<AtomicBool>,
    handle: JoinHandle<Vec<Samples>>,
}

impl Sampler {
    pub fn start() -> Self {
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let handle = thread::spawn(move || {
            let files: Vec<_> = devices()
                .into_iter()
                .filter(|d| d.join("gpu_busy_percent").is_file())
                .collect();
            let mut samples = vec![Samples::default(); files.len()];
            while !flag.load(Ordering::Relaxed) && !files.is_empty() {
                for (i, file) in files.iter().enumerate() {
                    samples[i].poll(file);
                }
                thread::sleep(Duration::from_millis(250));
            }
            samples
        });
        Self { stop, handle }
    }

    pub fn finish(self) -> Option<Load> {
        self.stop.store(true, Ordering::Relaxed);
        summarize(&self.handle.join().ok()?)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn picks_the_busiest_card() {
        let load = summarize(&[
            Samples {
                busy: vec![0., 0.],
                peak_memory: Some(99.),
            },
            Samples {
                busy: vec![50., 100.],
                peak_memory: Some(60.),
            },
            Samples::default(),
        ])
        .unwrap();
        assert_eq!(
            load,
            Load {
                average: 75.,
                peak: 100.,
                vram_pct: Some(60.)
            }
        );
        assert_eq!(summarize(&[]), None);
        assert_eq!(summarize(&[Samples::default()]), None);
    }

    #[test]
    fn signals_are_conservative() {
        assert_eq!(memory_percent(3, 4), Some(75.));
        assert_eq!(memory_percent(1, 0), None);
        assert_eq!(memory_percent(10, 9), None);
        let mut card = Load {
            average: 70.,
            peak: 100.,
            vram_pct: None,
        };
        assert_eq!(advice(None, Some(100.)), None);
        assert_eq!(advice(Some(card), Some(35.)), None);
        assert!(
            advice(Some(card), Some(95.))
                .unwrap()
                .contains("iş parçacığı")
        );
        card.average = 96.;
        assert!(advice(Some(card), None).unwrap().contains("720p"));
        card.vram_pct = Some(92.);
        assert!(advice(Some(card), None).unwrap().contains("VRAM"));
    }
    #[test]
    fn sampler_stops() {
        let sampler = Sampler::start();
        thread::sleep(Duration::from_millis(50));
        let _ = sampler.finish();
    }
}
