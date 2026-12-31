//! AngelScript's library, its add-ons and cpp/glue.cpp compiled: the
//! portable build (AS_MAX_PORTABILITY: every function by the generic
//! calling convention, no assembly), the same on every system.

fn main() {
    let mut b = cc::Build::new();
    b.cpp(true).std("c++14").define("AS_MAX_PORTABILITY", None).include("angelscript/include").include("angelscript/add_on").include("cpp").warnings(false);
    // What C++ leaves to the compiler or the processor, the same on every
    // system (cpp/same.h, before each file); no a*b+c done at once (ARM).
    b.flag("-include").flag("cpp/same.h").flag("-ffp-contract=off");
    for dir in ["angelscript/source", "angelscript/add_on/datetime", "angelscript/add_on/scriptany", "angelscript/add_on/scriptarray", "angelscript/add_on/scriptbuilder", "angelscript/add_on/scriptdictionary", "angelscript/add_on/scriptgrid", "angelscript/add_on/scripthandle", "angelscript/add_on/scriptmath", "angelscript/add_on/scriptstdstring", "angelscript/add_on/weakref"] {
        for entry in std::fs::read_dir(dir).unwrap() {
            let p = entry.unwrap().path();
            if p.extension().is_some_and(|e| e == "cpp") {
                b.file(&p);
            }
        }
    }
    b.file("cpp/glue.cpp");
    // A module run: its threads, its natives' calls.
    b.file("cpp/run.cpp");
    b.file("cpp/save.cpp");
    // UjAPI's `table`: the dictionary add-on with uint64 keys.
    b.file("cpp/scripttable/scripttable.cpp");
    // What UjAPI registers over the add-ons (ints in dictionary and table,
    // grid, the math add-on's IEEE functions, a handle's T(int)).
    b.file("cpp/ujapi.cpp");
    // MinGW's C++ runtime linked in, not its DLLs (libstdc++-6.dll,
    // libwinpthread-1.dll): a clean Windows has none of them, and a
    // program needing them doesn't start (0xC0000135).
    let windows_gnu = std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") && std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("gnu");
    if windows_gnu {
        b.cpp_link_stdlib(None);
    }
    let compiler = b.get_compiler();
    b.compile("angelscript");
    if windows_gnu {
        // Where the compiler has them.
        for lib in ["libstdc++.a", "libwinpthread.a"] {
            let out = std::process::Command::new(compiler.path()).arg(format!("-print-file-name={lib}")).output().expect("the C++ compiler runs");
            let at = std::path::PathBuf::from(String::from_utf8_lossy(&out.stdout).trim());
            if let Some(dir) = at.parent().filter(|d| !d.as_os_str().is_empty()) {
                println!("cargo:rustc-link-search=native={}", dir.display());
            }
            println!("cargo:rustc-link-lib=static:+verbatim={lib}");
        }
    }
    println!("cargo:rerun-if-changed=angelscript");
    println!("cargo:rerun-if-changed=cpp");
}
