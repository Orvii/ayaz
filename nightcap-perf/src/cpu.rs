use std::{
    collections::BTreeMap,
    fs, io,
    process::Command,
    thread,
    time::{Duration, Instant},
};

// PID alone can be reused during a measurement. Field 22 is process start time.
type Group = BTreeMap<(u32, u64), u64>;
type Snapshot = [Group; 3];
pub type Scores = [Option<f64>; 3];
const NAMES: [&str; 3] = ["Ayaz", "Discord Phoenix", "OpenH264"];

fn stat(s: &str) -> Option<(u64, u64)> {
    let mut fields = s.rsplit_once(") ")?.1.split_whitespace();
    let user = fields.nth(11)?.parse::<u64>().ok()?;
    let system = fields.next()?.parse::<u64>().ok()?;
    let start = fields.nth(6)?.parse().ok()?;
    Some((start, user.checked_add(system)?))
}
fn snapshot() -> io::Result<Snapshot> {
    let mut groups = Snapshot::default();
    for entry in fs::read_dir("/proc")?.flatten() {
        let Ok(pid) = entry.file_name().to_string_lossy().parse::<u32>() else {
            continue;
        };
        let path = entry.path();
        let Ok(exe) = fs::read_link(path.join("exe")) else {
            continue;
        };
        let group = match exe.file_name().and_then(|x| x.to_str()) {
            Some("mocktail" | "mocktail (deleted)") => 0,
            Some("discord-phoenix") => 1,
            Some("discord-openh264-helper") => 2,
            _ => continue,
        };
        if let Some((start, ticks)) = fs::read_to_string(path.join("stat"))
            .ok()
            .and_then(|s| stat(&s))
        {
            groups[group].insert((pid, start), ticks);
        }
    }
    Ok(groups)
}
pub fn helper_running() -> io::Result<bool> {
    Ok(!snapshot()?[2].is_empty())
}
pub fn game_open() -> io::Result<bool> {
    Ok(!snapshot()?[0].is_empty())
}
fn delta(a: &Group, b: &Group) -> Option<u64> {
    if a.is_empty() || a.len() != b.len() {
        return None;
    }
    a.iter().try_fold(0u64, |sum, (id, t)| {
        sum.checked_add(b.get(id)?.checked_sub(*t)?)
    })
}
// Unlike process ticks, /proc/PID/task/TID/stat reports one thread.
// Only compare threads present at both ends with an unchanged start time.
#[derive(Default)]
struct Tasks {
    ticks: Group,
    waits: Group,
}
fn task_snapshot(processes: &Group) -> Tasks {
    let mut result = Tasks::default();
    for &(pid, _) in processes.keys() {
        let Ok(tasks) = fs::read_dir(format!("/proc/{pid}/task")) else {
            continue;
        };
        for task in tasks.flatten() {
            let Ok(tid) = task.file_name().to_string_lossy().parse::<u32>() else {
                continue;
            };
            if let Some((start, ticks)) = fs::read_to_string(task.path().join("stat"))
                .ok()
                .and_then(|s| stat(&s))
            {
                let id = (tid, start);
                result.ticks.insert(id, ticks);
                if let Some(wait) = fs::read_to_string(task.path().join("schedstat"))
                    .ok()
                    .and_then(|s| s.split_whitespace().nth(1)?.parse().ok())
                {
                    result.waits.insert(id, wait);
                }
            }
        }
    }
    result
}
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Threads {
    pub hottest: f64,
    pub busy: usize,
    pub runnable_wait: Option<f64>,
}

// Helpers can share the executable and the name of the game's threads. Use the
// exact same (TID, start time) for both counters, without guessing its role.
fn task_usage(first: &Tasks, last: &Tasks, scale: f64, elapsed: Duration) -> Option<Threads> {
    let loads = first.ticks.iter().filter_map(|(id, begin)| {
        Some((id, last.ticks.get(id)?.checked_sub(*begin)? as f64 * scale))
    });
    let (id, hottest) = loads.clone().max_by(|a, b| a.1.total_cmp(&b.1))?;
    let busy = loads.filter(|(_, x)| *x >= 10.).count();
    Some(Threads {
        hottest,
        busy,
        runnable_wait: queue_percent(
            first.waits.get(id).copied(),
            last.waits.get(id).copied(),
            elapsed,
        ),
    })
}

fn queue_percent(start: Option<u64>, end: Option<u64>, elapsed: Duration) -> Option<f64> {
    // A kernel with disabled scheduler accounting can expose a constant zero.
    let end = end.filter(|&v| v > 0)?;
    let diff = end.checked_sub(start?)?;
    let percent = 100. * diff as f64 / elapsed.as_nanos() as f64;
    (percent <= 100.).then_some(percent)
}

pub fn threads_line(threads: Option<Threads>) -> String {
    let Some(t) = threads else {
        return String::new();
    };
    let mut line = format!(
        "Ayaz • En yoğun iş parçacığı %{:.1} • En az %10 kullanan {} iş parçacığı",
        t.hottest, t.busy
    );
    if let Some(wait) = t.runnable_wait {
        line.push_str(&format!(
            "\nEn yoğun iş parçacığı • CPU sırası bekleme %{wait:.1}"
        ));
    }
    line
}
pub fn measure() -> io::Result<(Scores, Option<Threads>)> {
    let output = Command::new("getconf").arg("CLK_TCK").output()?;
    let hz = String::from_utf8_lossy(&output.stdout)
        .trim()
        .parse::<u64>()
        .ok()
        .filter(|n| *n > 0)
        .ok_or_else(|| io::Error::other("İşlemci saat bilgisi alınamadı."))?;
    let mut prev = snapshot()?;
    let first = task_snapshot(&prev[0]);
    let mut totals = [Some(0u64); 3];
    let start = Instant::now();
    for _ in 0..15 {
        thread::sleep(Duration::from_secs(1));
        let next = snapshot()?;
        for i in 0..3 {
            totals[i] = totals[i].and_then(|sum| sum.checked_add(delta(&prev[i], &next[i])?));
        }
        prev = next;
    }
    let elapsed = start.elapsed();
    let scale = 100.0 / (hz as f64 * elapsed.as_secs_f64());
    let threads = if totals[0].is_some() {
        let last = task_snapshot(&prev[0]);
        task_usage(&first, &last, scale, elapsed)
    } else {
        None
    };
    Ok((totals.map(|t| t.map(|n| n as f64 * scale)), threads))
}
fn percent(n: Option<f64>) -> String {
    n.map_or_else(|| "—".into(), |x| format!("%{x:.1}"))
}
pub fn report(first: Scores, second: Option<Scores>) -> String {
    let mut msg =
        String::from("Ortalama CPU kullanımı • 15 saniye\nBir mantıksal çekirdek %100 eder.\n");
    if second.is_some() {
        msg.push_str("\nPaylaşım kapalı → açık (fark)\n");
    }
    for (i, name) in NAMES.iter().enumerate() {
        msg.push_str(&format!("\n{name}   {}", percent(first[i])));
        if let Some(b) = second {
            msg.push_str(&format!(" → {}", percent(b[i])));
            if let (Some(x), Some(y)) = (first[i], b[i]) {
                msg.push_str(&format!(" ({:+.1} puan)", y - x));
            }
        }
    }
    msg.push_str("\n\n—   Süreç bulunamadı veya ölçüm sırasında değişti.");
    msg
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn proc_fields() {
        assert_eq!(
            stat("42 (x ) y) S 1 2 3 4 5 6 7 8 9 10 13 17 1 2 3 4 5 6 999"),
            Some((999, 30))
        );
        assert_eq!(stat("42 (x) S"), None);
    }
    #[test]
    fn thread_accounting() {
        let a = Group::from([((1, 3), 0), ((2, 3), 10), ((3, 3), 0), ((4, 3), 0)]);
        let b = Group::from([((1, 3), 98), ((2, 3), 20), ((3, 3), 9), ((4, 4), 3000)]);
        let first = Tasks {
            ticks: a,
            waits: Group::from([((1, 3), 100), ((2, 3), 500)]),
        };
        let last = Tasks {
            ticks: b,
            waits: Group::from([((1, 3), 105), ((2, 3), 590)]),
        };
        let period = Duration::from_nanos(100);
        assert_eq!(
            task_usage(&first, &last, 1., period),
            Some(Threads {
                hottest: 98.,
                busy: 2,
                runnable_wait: Some(5.)
            })
        );
        assert_eq!(task_usage(&first, &Tasks::default(), 1., period), None);
    }
    #[test]
    fn scheduler_accounting() {
        let period = Duration::from_nanos(1000);
        assert_eq!(queue_percent(Some(20), Some(120), period), Some(10.));
        for (a, b) in [
            (None, Some(10)),
            (Some(3), Some(2)),
            (Some(0), Some(0)),
            (Some(0), Some(2000)),
        ] {
            assert_eq!(queue_percent(a, b, period), None);
        }
    }
    #[test]
    fn current_thread_visible() {
        let p = Group::from([((std::process::id(), 0), 0)]);
        assert!(!task_snapshot(&p).ticks.is_empty());
    }
    #[test]
    fn groups() {
        let a = Group::from([((1, 2), 0), ((3, 4), 5)]);
        let mut b = Group::from([((1, 2), 0), ((3, 4), 12)]);
        assert_eq!(delta(&a, &b), Some(7));
        assert_eq!(delta(&b, &a), None);
        b.remove(&(1, 2));
        assert_eq!(delta(&a, &b), None);
        b.insert((1, 8), 100);
        assert_eq!(delta(&a, &b), None);
        assert_eq!(delta(&Group::new(), &Group::new()), None);
    }
    #[test]
    fn comparison() {
        let text = report(
            [Some(105.), Some(8.), None],
            Some([Some(95.), Some(20.), Some(4.)]),
        );
        assert!(text.contains("-10.0 puan") && text.contains("+12.0 puan"));
        assert!(text.contains("— → %4.0"));
    }
}
