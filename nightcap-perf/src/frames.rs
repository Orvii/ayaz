use std::{
    fs::File,
    io::{self, BufRead, BufReader, Read, Seek, SeekFrom},
    path::Path,
};

// Native ChromeTraceWriter emits a single compact object per line. Ignore
// unrelated events without allocating JSON objects for the entire trace.
fn interval(s: &str) -> Option<f64> {
    let s = s
        .trim()
        .strip_prefix(r#"{"name":"frame interval (ms)","ph":"C","#)?;
    let (_, value) = s.split_once(r#""args":{"value":"#)?;
    let ms = value
        .trim_end_matches(',')
        .strip_suffix("}}")?
        .parse::<f64>()
        .ok()?;
    (ms.is_finite() && ms > 0.).then_some(ms)
}
#[derive(Debug, Clone, Copy)]
pub struct Stats {
    pub fps: f64,
    pub low: Option<f64>,
    pub low_01: Option<f64>,
    pub p99: f64,
    pub jitter: f64,
    pub count: usize,
}
fn stats(v: &mut [f64]) -> Option<Stats> {
    let n = v.len();
    if n == 0 {
        return None;
    }
    v.sort_unstable_by(f64::total_cmp);
    let slow = &v[n - n.div_ceil(100)..];
    let rate = |xs: &[f64]| 1000. * xs.len() as f64 / xs.iter().sum::<f64>();
    Some(Stats {
        fps: rate(v),
        low: (n >= 100).then(|| rate(slow)),
        low_01: (n >= 1000).then(|| rate(&v[n - n.div_ceil(1000)..])),
        p99: v[(99 * n).div_ceil(100) - 1],
        jitter: v[(99 * n).div_ceil(100) - 1] - v[(n - 1) / 2],
        count: n,
    })
}
fn samples_from(input: impl Read, live: bool) -> io::Result<(Vec<f64>, super::analysis::Analysis)> {
    let mut analysis = super::analysis::Analysis::default();
    let mut reader = BufReader::new(input);
    let mut samples = Vec::new();
    let mut line = String::new();
    loop {
        line.clear();
        if reader.by_ref().take(65537).read_line(&mut line)? == 0 {
            break;
        }
        if line.len() > 65536 || samples.len() > 2_000_000 {
            return Err(io::Error::other(
                "Kayıt çok büyük. Daha kısa bir kayıt seç.",
            ));
        }
        // A live snapshot may end inside the writer's latest flush. Completed
        // traces still pass the final row to the strict profile decoder.
        if live && !line.ends_with('\n') {
            break;
        }
        if let Some(x) = interval(&line) {
            samples.push(x)
        } else {
            analysis.ingest(&line);
        }
    }
    Ok((samples, analysis))
}

// Each chart point covers a time interval, not a fixed number of frames.
fn chart(mut samples: Vec<f64>) -> io::Result<String> {
    use std::fmt::Write;
    let duration = samples.iter().sum::<f64>();
    if !duration.is_finite() || duration <= 0.0 {
        return Err(io::Error::other("Kayıt boş."));
    }
    let mut buckets = vec![0usize; (duration / 1000.).ceil().clamp(1., 160.) as usize];
    let width = duration / buckets.len() as f64;
    let mut elapsed = 0.;
    let last = buckets.len() - 1;
    for v in &samples {
        elapsed += v;
        buckets[((elapsed / width).ceil() as usize)
            .saturating_sub(1)
            .min(last)] += 1;
    }
    let s = stats(&mut samples).ok_or_else(|| io::Error::other("Kayıt boş."))?;
    let mut result = format!(
        "{:.1} {:.1} {:.2} {:.2} {:.1} {}",
        s.fps,
        s.low.unwrap_or(-1.),
        s.p99,
        s.jitter,
        duration / 1000.,
        s.count
    );
    for count in buckets {
        write!(result, " {:.2}", count as f64 * 1000. / width).unwrap();
    }
    Ok(result)
}
pub fn dashboard(path: &Path) -> io::Result<String> {
    chart(samples_from(File::open(path)?, false)?.0)
}
fn read_stats(input: impl Read, live: bool) -> io::Result<(String, Stats)> {
    let (mut samples, analysis) = samples_from(input, live)?;
    let s = stats(&mut samples).ok_or_else(|| io::Error::other("Ayaz kare aralığı bulunamadı."))?;
    let low = s
        .low
        .map_or("yetersiz örnek".to_string(), |x| format!("{x:.1} FPS"));
    Ok((
        format!(
            "{} aralık • {:.1} FPS • En yavaş %1 {} • P99 {:.2} ms • P99−medyan {:.2} ms",
            s.count, s.fps, low, s.p99, s.jitter
        ) + &s
            .low_01
            .map_or_else(String::new, |x| format!(" • 0.1% low {x:.1} FPS"))
            + &analysis.report(),
        s,
    ))
}
fn read(input: impl Read) -> io::Result<String> {
    Ok(read_stats(input, false)?.0)
}
pub fn analyze(path: &Path) -> io::Result<String> {
    read(File::open(path)?)
}

// Follow the same open file across the sample. Each flush overwrites the
// final newline + closing bracket + newline, then adds one event per line.
pub struct Window(File, u64);
impl Window {
    pub fn begin(path: &Path) -> Option<Self> {
        let file = File::open(path).ok()?;
        let offset = file.metadata().ok()?.len().saturating_sub(3);
        Some(Self(file, offset))
    }
    pub fn finish(mut self) -> io::Result<(String, Stats)> {
        let end = self.0.metadata()?.len();
        if end <= self.1 + 3 {
            return Err(io::Error::other("Kayıt ilerlemedi."));
        }
        self.0.seek(SeekFrom::Start(self.1))?;
        read_stats(self.0.take(end - self.1), true)
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn chart_intervals() {
        let values = chart(vec![10.; 200]).unwrap();
        assert!(values.ends_with("2.0 200 100.00 100.00"));
        assert!(chart(vec![]).is_err());
    }
    #[test]
    fn jitter() {
        let mut v = [10.; 100];
        assert_eq!(stats(&mut v).unwrap().jitter, 0.);
        v[0] = 30.;
        v[1] = 27.;
        assert_eq!(stats(&mut v).unwrap().jitter, 17.);
    }
    #[test]
    fn slow_frames() {
        let mut v = vec![5.; 200];
        v[0] = 20.;
        v[1] = 30.;
        let s = stats(&mut v).unwrap();
        assert_eq!(s.low, Some(40.));
        assert_eq!(s.p99, 5.);
        assert!((s.fps - 200000. / 1040.).abs() < 1e-6);
        assert!(stats(&mut []).is_none());
        assert_eq!(stats(&mut [10.]).unwrap().low, None);
    }
    #[test]
    fn extreme_tail_requires_enough_frames() {
        assert_eq!(stats(&mut vec![10.; 999]).unwrap().low_01, None);
        let mut frames = vec![10.; 2000];
        frames[0] = 30.;
        frames[1] = 50.;
        assert_eq!(stats(&mut frames).unwrap().low_01, Some(25.));
    }
    #[test]
    fn native() {
        let row = r#"{"name":"frame interval (ms)","ph":"C","ts":8,"pid":1,"tid":1,"args":{"value":6.25}},"#;
        assert!(read(row.as_bytes()).unwrap().contains("160.0 FPS"));
        for invalid in ["0", "-1", "NaN", "inf", ""] {
            assert!(interval(&row.replace("6.25", invalid)).is_none())
        }
        assert!(interval(&row.replace("frame interval", "process cpu")).is_none());
    }
    #[test]
    fn window_reads_only_new_samples() -> io::Result<()> {
        use std::io::Write;
        let path = std::env::temp_dir().join(format!("nc-window-{}", std::process::id()));
        let mut file = File::create_new(&path)?;
        let event = r#"{"name":"frame interval (ms)","ph":"C","ts":1,"args":{"value":10}}"#;
        write!(file, "[\n{event}\n]\n")?;
        let window = Window::begin(&path).unwrap();
        std::fs::remove_file(&path)?;
        file.seek(SeekFrom::End(-3))?;
        write!(file, ",\n{}\n]\n", event.replace(":10", ":5"))?;
        let result = window.finish()?;
        assert!(result.0.starts_with("1 aralık • 200.0 FPS"));
        Ok(())
    }
}
