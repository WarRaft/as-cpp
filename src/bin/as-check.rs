//! A script checked by AngelScript's own compiler, JASS's natives in it as
//! UjAPI has them:
//!
//!   as-check --jass common.j [--jass UjAPI.j] [--root dir] [-D word] war3map.as
//!   as-check --jass common.j --predefined
//!
//! `--predefined` prints what's registered as an as.predefined file, as
//! UjAPI's AngelScriptParser writes it (`GeneratePredefined = true`), to
//! hold the two side by side.
//!
//! An `#include "AS\\x.as"` is the file beside the one it's in (as
//! AngelScript's script builder has it; `..` a folder up), else the root's
//! (the script's folder by default); any case. Each message `file:row:col: error|warning|info: text`;
//! exits 1 when the script doesn't build.

use std::path::{Path, PathBuf};

fn find(root: &Path, include: &str) -> Option<PathBuf> {
    // `\\` in the literal is one `\`; either slash a folder.
    let rel = include.replace("\\\\", "\\").replace('\\', "/");
    let mut at = root.to_path_buf();
    for part in rel.split('/').filter(|p| !p.is_empty()) {
        let exact = at.join(part);
        at = if exact.exists() {
            exact
        } else {
            std::fs::read_dir(&at).ok()?.filter_map(|e| e.ok()).map(|e| e.path()).find(|p| p.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case(part)))?
        };
    }
    at.is_file().then_some(at)
}

fn main() {
    let mut jass: Vec<PathBuf> = Vec::new();
    let mut root: Option<PathBuf> = None;
    let mut defines: Vec<String> = Vec::new();
    let mut script: Option<PathBuf> = None;
    let mut predefined = false;
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        match a.as_str() {
            "--jass" => jass.extend(args.next().map(PathBuf::from)),
            "--root" => root = args.next().map(PathBuf::from),
            "-D" => defines.extend(args.next()),
            "--predefined" => predefined = true,
            "--version" => {
                println!("AngelScript {} ({})", as_cpp::Engine::version(), as_cpp::Engine::options().trim());
                return;
            }
            _ => script = Some(PathBuf::from(a)),
        }
    }
    if predefined {
        // What's registered, as UjAPI's AngelScriptParser writes it
        // (`GeneratePredefined = true`): the two held side by side.
        let mut e = as_cpp::Engine::new();
        let texts: Vec<(String, String)> = jass.iter().map(|p| (p.display().to_string(), String::from_utf8_lossy(&std::fs::read(p).unwrap_or_else(|err| panic!("{}: {err}", p.display()))).into_owned())).collect();
        let files: Vec<(&str, &str)> = texts.iter().map(|(n, t)| (n.as_str(), t.as_str())).collect();
        as_cpp::wc3::register(&mut e, &files);
        print!("{}", e.predefined());
        return;
    }
    let Some(script) = script else {
        eprintln!("as-check --jass common.j [--jass UjAPI.j] [--root dir] [-D word] war3map.as\n         --jass common.j --predefined    (what's registered, as.predefined)");
        std::process::exit(2);
    };
    let root = root.unwrap_or_else(|| script.parent().map(Path::to_path_buf).unwrap_or_default());
    let mut e = as_cpp::Engine::new();
    let texts: Vec<(String, String)> = jass.iter().map(|p| (p.display().to_string(), String::from_utf8_lossy(&std::fs::read(p).unwrap_or_else(|err| panic!("{}: {err}", p.display()))).into_owned())).collect();
    let files: Vec<(&str, &str)> = texts.iter().map(|(n, t)| (n.as_str(), t.as_str())).collect();
    let (natives, problems) = as_cpp::wc3::register(&mut e, &files);
    for p in &problems {
        eprintln!("registering: {p}");
    }
    eprintln!("{} natives registered", natives.len());
    let text = std::fs::read(&script).unwrap_or_else(|err| panic!("{}: {err}", script.display()));
    let name = script.display().to_string();
    // Beside the file it's in, then from the root.
    let mut include = |inc: &str, from: &str| {
        let beside = Path::new(from).parent().and_then(|d| find(d, inc));
        // Its name the file's own (one file reached by two ways included once).
        let p = beside.or_else(|| find(&root, inc)).map(|p| std::fs::canonicalize(&p).unwrap_or(p))?;
        std::fs::read(&p).ok().map(|t| (p.display().to_string(), t))
    };
    let defs: Vec<&str> = defines.iter().map(String::as_str).collect();
    let (ok, messages) = e.build("map", &[(&name, &text)], &defs, &mut include);
    for m in &messages {
        let kind = match m.kind {
            as_cpp::Kind::Error => "error",
            as_cpp::Kind::Warning => "warning",
            as_cpp::Kind::Information => "info",
        };
        println!("{}:{}:{}: {kind}: {}", m.section, m.row, m.col, m.text);
    }
    if !ok {
        std::process::exit(1);
    }
}
