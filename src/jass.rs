//! What a JASS file declares, as AngelScript sees it (UjAPI's way): its
//! types (`type unit extends widget`), natives and globals, read line by
//! line (common.j, UjAPI.j: declarations only, one a line).

/// A JASS file's declarations.
#[derive(Debug, Default, Clone, PartialEq)]
pub struct Declarations {
    /// `type name extends parent`, in order.
    pub types: Vec<(String, String)>,
    pub natives: Vec<Native>,
    pub globals: Vec<Global>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Native {
    pub name: String,
    /// Parameters' types and names.
    pub params: Vec<(String, String)>,
    /// `nothing` when none.
    pub returns: String,
    /// The line it's on (from 1).
    pub line: usize,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Global {
    pub ty: String,
    pub name: String,
    pub constant: bool,
    pub array: bool,
    pub line: usize,
}

/// A line without its `//` comment (one in a string kept).
fn code_of(line: &str) -> &str {
    let b = line.as_bytes();
    let mut in_str = false;
    let mut i = 0;
    while i < b.len() {
        match b[i] {
            b'\\' if in_str => i += 1,
            b'"' => in_str = !in_str,
            b'/' if !in_str && b.get(i + 1) == Some(&b'/') => return &line[..i],
            _ => {}
        }
        i += 1;
    }
    line
}

/// `text`'s declarations.
pub fn declarations(text: &str) -> Declarations {
    let mut d = Declarations::default();
    let mut in_globals = false;
    for (n, line) in text.lines().enumerate() {
        let words: Vec<&str> = code_of(line).split_whitespace().collect();
        match words.as_slice() {
            ["globals", ..] => in_globals = true,
            ["endglobals", ..] => in_globals = false,
            ["type", name, "extends", parent, ..] => d.types.push((name.to_string(), parent.to_string())),
            ["native", rest @ ..] | ["constant", "native", rest @ ..] => {
                if let Some(native) = native_of(rest, n + 1) {
                    d.natives.push(native);
                }
            }
            _ if in_globals && !words.is_empty() => {
                let (constant, w) = if words[0] == "constant" { (true, &words[1..]) } else { (false, &words[..]) };
                let (array, w) = if w.get(1) == Some(&"array") { (true, [&w[..1], &w[2..]].concat()) } else { (false, w.to_vec()) };
                if let [ty, name, ..] = w.as_slice() {
                    d.globals.push(Global { ty: ty.to_string(), name: name.trim_end_matches('=').to_string(), constant, array, line: n + 1 });
                }
            }
            _ => {}
        }
    }
    d
}

/// `Name takes integer a, real b returns nothing`.
fn native_of(words: &[&str], line: usize) -> Option<Native> {
    let text = words.join(" ");
    let (name, rest) = text.split_once(" takes ")?;
    let (params, returns) = rest.rsplit_once(" returns ")?;
    let params = if params.trim() == "nothing" {
        Vec::new()
    } else {
        params
            .split(',')
            .map(|p| {
                let mut w = p.split_whitespace();
                (w.next().unwrap_or_default().to_string(), w.next().unwrap_or_default().to_string())
            })
            .collect()
    };
    Some(Native { name: name.trim().to_string(), params, returns: returns.trim().to_string(), line })
}
