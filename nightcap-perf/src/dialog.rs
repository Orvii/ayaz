//! Small desktop dialogs. KDialog on KDE, Zenity on GNOME and others, and a
//! terminal prompt when neither is installed.
use std::io::{self, BufRead, Write};
use std::path::Path;
use std::process::Command;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Tool {
    KDialog,
    Zenity,
    Terminal,
}

fn on_path(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|paths| {
        std::env::split_paths(&paths).any(|dir| Path::new(&dir).join(name).is_file())
    })
}

/// Prefers the toolkit of the running desktop, then whichever is installed.
fn pick(desktop: &str, has: impl Fn(&str) -> bool) -> Tool {
    let kde = desktop.to_ascii_uppercase().contains("KDE");
    let order = if kde {
        [Tool::KDialog, Tool::Zenity]
    } else {
        [Tool::Zenity, Tool::KDialog]
    };
    order
        .into_iter()
        .find(|tool| match tool {
            Tool::KDialog => has("kdialog"),
            Tool::Zenity => has("zenity"),
            Tool::Terminal => true,
        })
        .unwrap_or(Tool::Terminal)
}

fn tool() -> Tool {
    if let Some(forced) = std::env::var_os("AYAZ_DIALOG") {
        match forced.to_str() {
            Some("kdialog") => return Tool::KDialog,
            Some("zenity") => return Tool::Zenity,
            Some("terminal") => return Tool::Terminal,
            _ => {}
        }
    }
    let desktop = std::env::var("XDG_CURRENT_DESKTOP").unwrap_or_default();
    pick(&desktop, on_path)
}

fn ask(prompt: &str) -> io::Result<String> {
    print!("{prompt}");
    io::stdout().flush()?;
    let mut line = String::new();
    io::stdin().lock().read_line(&mut line)?;
    Ok(line.trim().to_owned())
}

/// Asks a yes/no question. Cancelling counts as no.
pub fn confirm(title: &str, text: &str) -> io::Result<bool> {
    match tool() {
        Tool::KDialog => Ok(Command::new("kdialog")
            .args(["--title", title, "--yesno", text])
            .status()?
            .success()),
        Tool::Zenity => Ok(Command::new("zenity")
            .args(["--question", "--title", title, "--text", text])
            .status()?
            .success()),
        Tool::Terminal => {
            println!("{title}\n{text}");
            Ok(matches!(
                ask("[e/H] ")?.to_lowercase().as_str(),
                "e" | "evet" | "y" | "yes"
            ))
        }
    }
}

/// Shows a list and returns the key of the chosen item.
pub fn menu(title: &str, text: &str, items: &[(String, String)]) -> io::Result<Option<String>> {
    let output = match tool() {
        Tool::KDialog => {
            let mut cmd = Command::new("kdialog");
            cmd.args(["--title", title, "--menu", text]);
            for (key, label) in items {
                cmd.arg(key).arg(label);
            }
            cmd.output()?
        }
        Tool::Zenity => {
            let mut cmd = Command::new("zenity");
            cmd.args([
                "--list",
                "--title",
                title,
                "--text",
                text,
                "--column=key",
                "--column=Seçenek",
                "--hide-column=1",
                "--print-column=1",
                "--hide-header",
                "--width=560",
                "--height=480",
            ]);
            for (key, label) in items {
                cmd.arg(key).arg(label);
            }
            cmd.output()?
        }
        Tool::Terminal => {
            println!("{title}\n{text}");
            for (i, (_, label)) in items.iter().enumerate() {
                println!("{:>3}) {label}", i + 1);
            }
            let picked = ask("Seçim (boş bırakırsan çıkılır): ")?;
            return Ok(picked
                .parse::<usize>()
                .ok()
                .and_then(|n| n.checked_sub(1))
                .and_then(|i| items.get(i))
                .map(|(key, _)| key.clone()));
        }
    };
    let choice = String::from_utf8_lossy(&output.stdout).trim().to_owned();
    Ok((output.status.success() && items.iter().any(|(key, _)| *key == choice)).then_some(choice))
}

/// Shows a message and waits until it is closed.
pub fn message(title: &str, text: &str) -> io::Result<()> {
    match tool() {
        Tool::KDialog => {
            Command::new("kdialog")
                .args(["--title", title, "--msgbox", text])
                .status()?;
        }
        Tool::Zenity => {
            Command::new("zenity")
                .args(["--info", "--title", title, "--text", text, "--no-markup"])
                .status()?;
        }
        Tool::Terminal => println!("{title}\n{text}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn follows_the_desktop() {
        let both = |_: &str| true;
        assert_eq!(pick("KDE", both), Tool::KDialog);
        assert_eq!(pick("GNOME", both), Tool::Zenity);
        assert_eq!(pick("ubuntu:GNOME", both), Tool::Zenity);
    }

    #[test]
    fn falls_back_to_what_is_installed() {
        assert_eq!(pick("GNOME", |name| name == "kdialog"), Tool::KDialog);
        assert_eq!(pick("KDE", |name| name == "zenity"), Tool::Zenity);
        assert_eq!(pick("KDE", |_| false), Tool::Terminal);
    }
}
