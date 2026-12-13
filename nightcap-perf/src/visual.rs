// Only the explicitly selected graphics settings go to this launch.
// https://devforum.roblox.com/t/allowlist-for-local-client-configuration-via-fast-flags/3966569
use std::io;
pub fn split(mode: &str) -> io::Result<(&str, Option<String>)> {
    let Some((base, choice)) = mode.split_once('+') else {
        return Ok((mode, None));
    };
    let invalid = || io::Error::other("Geçersiz FastFlag seçimi");
    let (aa, grass) = choice.split_once(':').ok_or_else(invalid)?;
    let mut fields = Vec::new();
    match aa {
        "auto" => {}
        "0" | "2" | "4" => fields.push(format!(r#""FIntDebugForceMSAASamples":"{aa}""#)),
        _ => return Err(invalid()),
    }
    match grass {
        "auto" => {}
        "still" => fields.push(r#""FIntGrassMovementReducedMotionFactor":"0""#.into()),
        "off" => {
            fields.push(r#""FIntFRMMinGrassDistance":"0","FIntFRMMaxGrassDistance":"0""#.into())
        }
        _ => return Err(invalid()),
    }
    Ok((
        base,
        (!fields.is_empty()).then(|| format!("{{{}}}", fields.join(","))),
    ))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bounded() {
        assert_eq!(split("perf+auto:auto").unwrap(), ("perf", None));
        assert!(split("perf+0:physics").is_err());
        assert!(split("perf+999:off").is_err());
        assert!(split("perf+4:off+0:auto").is_err());
        let args = super::super::launch("trace-120+0:off").unwrap();
        let opts: Vec<_> = args.get_args().filter_map(|arg| arg.to_str()).collect();
        assert!(opts.contains(&"--env=NIGHTCAP_HOST_FPS=120"));
        assert!(opts.contains(&"--profile"));
        assert!(opts.contains(&r#"--env=MOCKTAIL_CLIENT_SETTINGS_OVERRIDES_JSON={"FIntDebugForceMSAASamples":"0","FIntFRMMinGrassDistance":"0","FIntFRMMaxGrassDistance":"0"}"#));
    }
}
