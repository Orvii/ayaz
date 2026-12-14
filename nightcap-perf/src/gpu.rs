//! GPU load while measuring. amdgpu exposes gpu_busy_percent in sysfs; other
//! drivers do not, so the result is None there.
use std::{
    fs,
    path::PathBuf,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread::{self, JoinHandle},
    time::Duration,
};

fn busy_files() -> Vec<PathBuf> {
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
        .map(|card| card.path().join("device/gpu_busy_percent"))
        .filter(|path| path.is_file())
        .collect()
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Load {
    pub average: f64,
    pub peak: f64,
}

/// The busiest card is the one the game renders on.
fn summarize(per_card: &[Vec<f64>]) -> Option<Load> {
    per_card
        .iter()
        .filter(|samples| !samples.is_empty())
        .map(|samples| Load {
            average: samples.iter().sum::<f64>() / samples.len() as f64,
            peak: samples.iter().copied().fold(0., f64::max),
        })
        .max_by(|a, b| a.average.total_cmp(&b.average))
}

pub struct Sampler {
    stop: Arc<AtomicBool>,
    handle: JoinHandle<Vec<Vec<f64>>>,
}

impl Sampler {
    pub fn start() -> Self {
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let handle = thread::spawn(move || {
            let files = busy_files();
            let mut samples = vec![Vec::new(); files.len()];
            while !flag.load(Ordering::Relaxed) && !files.is_empty() {
                for (i, file) in files.iter().enumerate() {
                    if let Some(v) = fs::read_to_string(file)
                        .ok()
                        .and_then(|s| s.trim().parse::<f64>().ok())
                    {
                        samples[i].push(v);
                    }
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
        let load = summarize(&[vec![0., 0.], vec![50., 100.], vec![]]).unwrap();
        assert_eq!(
            load,
            Load {
                average: 75.,
                peak: 100.
            }
        );
        assert_eq!(summarize(&[]), None);
        assert_eq!(summarize(&[vec![]]), None);
    }

    #[test]
    fn sampler_stops() {
        let sampler = Sampler::start();
        thread::sleep(Duration::from_millis(50));
        let _ = sampler.finish();
    }
}
