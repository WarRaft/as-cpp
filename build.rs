//! AngelScript's library, its add-ons and cpp/glue.cpp compiled: the
//! portable build (AS_MAX_PORTABILITY: every function by the generic
//! calling convention, no assembly), the same on every system.

fn main() {
    let mut b = cc::Build::new();
    b.cpp(true).std("c++14").define("AS_MAX_PORTABILITY", None).include("angelscript/include").include("angelscript/add_on").warnings(false);
    for dir in ["angelscript/source", "angelscript/add_on/scriptarray", "angelscript/add_on/scriptbuilder", "angelscript/add_on/scriptdictionary", "angelscript/add_on/scriptmath", "angelscript/add_on/scriptstdstring"] {
        for entry in std::fs::read_dir(dir).unwrap() {
            let p = entry.unwrap().path();
            if p.extension().is_some_and(|e| e == "cpp") {
                b.file(&p);
            }
        }
    }
    b.file("cpp/glue.cpp");
    b.compile("angelscript");
    println!("cargo:rerun-if-changed=angelscript");
    println!("cargo:rerun-if-changed=cpp");
}
