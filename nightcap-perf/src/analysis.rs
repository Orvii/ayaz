use std::{collections::BTreeMap, fmt::Write};

// Fixed wire order from present-profile.h. Unknown schemas are not estimates.
const AREAS: [(&str, &str); 14] = [
    ("other", "Unattributed"),
    ("adapter", "Vulkan adapter"),
    ("prepare", "Submit preparation"),
    ("submit", "Host submit"),
    ("present", "Host present"),
    ("acquire", "Host acquire"),
    ("fence", "Host fence wait"),
    ("texture", "Texture decode + emit"),
    ("overlay", "Overlay"),
    ("graphics_lock", "Overlay locks"),
    ("jni_state", "JNI state sections"),
    ("jni_lock", "JNI state lock"),
    ("pacing", "Pacing"),
    ("recorder", "Recording"),
];
const MAX_THREADS: usize = 16;
const NS_PER_US: u64 = 1000;
// Monotonic and thread clocks are separate reads at each 200 ms boundary.
const CLOCK_SKEW_NS: u64 = 100 * NS_PER_US;
const PREFIX: &str = r#"{"name":"ayaz.host.v1","cat":"profile","ph":"X","ts":"#;

#[derive(Default)]
struct Totals {
    frames: u64,
    times: [[u64; 2]; AREAS.len()],
}

#[derive(Default)]
pub(super) struct Analysis {
    threads: BTreeMap<(u32, u32), Totals>,
    invalid: bool,
}

fn number(s: &mut &str, end: &str) -> Option<u64> {
    let (value, tail) = s.split_once(end)?;
    *s = tail;
    value.parse().ok()
}

fn parse(mut s: &str) -> Option<((u32, u32), Totals)> {
    number(&mut s, ",\"pid\":")?;
    let pid = u32::try_from(number(&mut s, ",\"tid\":")?).ok()?;
    let tid = u32::try_from(number(&mut s, ",\"dur\":")?).ok()?;
    let duration = number(&mut s, ",\"args\":{\"frames\":")?.checked_mul(NS_PER_US)?;
    let frames = number(&mut s, ",")?;
    if frames == 0 || duration == 0 {
        return None;
    }
    let mut times = [[0; 2]; AREAS.len()];
    let mut fields = s.strip_suffix("}}")?.split(',');
    let mut sums = [0_u64; 2];
    for ((name, _), row) in AREAS.iter().zip(&mut times) {
        for (i, suffix) in ["_w\":", "_c\":"].iter().enumerate() {
            let value = fields
                .next()?
                .strip_prefix('"')?
                .strip_prefix(name)?
                .strip_prefix(suffix)?;
            row[i] = value.parse().ok()?;
            sums[i] = sums[i].checked_add(row[i])?;
        }
    }
    // The trace timestamps truncate each boundary independently to microseconds.
    if fields.next().is_some()
        || sums[0].abs_diff(duration) >= NS_PER_US
        || sums[1] == 0
        || sums[1] > sums[0].saturating_add(CLOCK_SKEW_NS)
    {
        return None;
    }
    Some(((pid, tid), Totals { frames, times }))
}

impl Analysis {
    pub(super) fn ingest(&mut self, line: &str) {
        let Some(s) = line.trim().trim_end_matches(',').strip_prefix(PREFIX) else {
            return;
        };
        if self.invalid || self.add(s).is_none() {
            self.invalid = true;
        }
    }

    fn add(&mut self, s: &str) -> Option<()> {
        let (key, sample) = parse(s)?;
        if self.threads.len() >= MAX_THREADS && !self.threads.contains_key(&key) {
            return None;
        }
        let total = self.threads.entry(key).or_default();
        total.frames = total.frames.checked_add(sample.frames)?;
        for (a, b) in total
            .times
            .iter_mut()
            .flatten()
            .zip(sample.times.iter().flatten())
        {
            *a = a.checked_add(*b)?;
        }
        Some(())
    }

    pub(super) fn report(&self) -> String {
        if self.invalid {
            return "\nHost profile unavailable: invalid sample.".into();
        }
        let mut text = String::new();
        for ((pid, tid), total) in &self.threads {
            let _ = writeln!(
                text,
                "\nPresent thread {pid}:{tid} · {} intervals · µs/interval",
                total.frames
            );
            let _ = writeln!(
                text,
                "{:<22} {:>10} {:>10}",
                "Host profile", "CPU", "Elapsed"
            );
            let unit = NS_PER_US as f64 * total.frames as f64;
            for ((_, label), [wall, cpu]) in AREAS.iter().zip(total.times) {
                let _ = writeln!(
                    text,
                    "{label:<22} {:>10.2} {:>10.2}",
                    cpu as f64 / unit,
                    wall as f64 / unit
                );
            }
            let _ = writeln!(
                text,
                "Elapsed includes CPU. Not GPU time. Unattributed includes unmeasured host work."
            );
        }
        text
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn sample(tid: u32) -> String {
        let mut s =
            format!("{PREFIX}1,\"pid\":2,\"tid\":{tid},\"dur\":2800,\"args\":{{\"frames\":2");
        for (name, _) in AREAS {
            write!(s, ",\"{name}_w\":200000,\"{name}_c\":100000").unwrap();
        }
        s + "}},"
    }
    #[test]
    fn keeps_presenters_separate() {
        let mut a = Analysis::default();
        a.ingest("[]");
        assert!(a.report().is_empty());
        for tid in [35, 42, 35] {
            a.ingest(&sample(tid));
        }
        let report = a.report();
        assert!(report.contains("2:35 · 4 intervals"));
        assert!(report.contains("2:42 · 2 intervals"));
        assert!(
            report.lines().any(|l| l.starts_with("Host submit")
                && l.contains("50.00")
                && l.contains("100.00"))
        );
    }
    #[test]
    fn live_window_ignores_an_unfinished_last_row_only() -> std::io::Result<()> {
        use crate::frames::Window;
        use std::{
            fs::File,
            io::{Seek, SeekFrom, Write},
        };
        let path = std::env::temp_dir().join(format!("ayaz-live-{}", std::process::id()));
        let mut file = File::create_new(&path)?;
        write!(file, "[\n]\n")?;
        let window = Window::begin(&path).unwrap();
        std::fs::remove_file(&path)?;
        file.seek(SeekFrom::End(-3))?;
        let frame = r#"{"name":"frame interval (ms)","ph":"C","ts":1,"args":{"value":10}},"#;
        let row = sample(35);
        write!(file, "\n{frame}\n{row}\n{}", &row[..row.len() - 12])?;
        let (report, stats) = window.finish()?;
        assert_eq!(stats.count, 1);
        assert!(report.contains("2:35 · 2 intervals"), "{report}");
        Ok(())
    }
    #[test]
    fn tolerates_small_clock_skew_but_not_impossible_cpu_time() {
        let full = sample(35).replace(":100000", ":200000");
        let skewed = full.replace("other_c\":200000", "other_c\":201000");
        let mut a = Analysis::default();
        a.ingest(&skewed);
        assert!(a.report().contains("2:35"));
        a.ingest(&full.replace(":200000,\"adapter_w", ":20000000,\"adapter_w"));
        assert!(a.report().contains("unavailable"));
    }
    #[test]
    fn rejects_partial_swapped_or_inconsistent_data() {
        let line = sample(35);
        for bad in [
            line.replace("_c", "_w"),
            line.replace("2800", "9000"),
            line.replace("frames\":2", "frames\":0"),
            line[..line.len() - 2].to_string(),
        ] {
            let mut a = Analysis::default();
            a.ingest(&bad);
            assert!(a.report().contains("unavailable"));
        }
    }
}
