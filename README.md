# as-cpp

AngelScript, the C++ library ([angelcode.com](https://www.angelcode.com/angelscript/),
2.40.0 WIP, in `angelscript/`), built here for Warcraft III the way UjAPI
embeds it: JASS's natives and globals in `namespace Jass`, a script built
by AngelScript's own compiler. The same on every system: the portable
build (`AS_MAX_PORTABILITY`: every registered function by the generic
calling convention, no assembly), so it's cross-compiled like the rest
(macOS, Linux, Windows).

- **`as_cpp::Engine`**: an engine (`string`, `array<T>`, `dictionary`,
  math: AngelScript's add-ons), what's registered in it (types, global
  functions and methods whose calls go to the host by an id, globals,
  funcdefs), a module built of sections, its `#include`s given by the
  host (`CScriptBuilder`), and what the compiler says.
- **`as_cpp::syntax`**: a script built alone (the add-ons only) and which
  of what's said is the parser's (`is_syntax`, `syntax_errors`): what
  [as-rs](../as-rs) is held against (its `tests/against_angelscript.rs`).
  `cargo run --example check -- file.as` prints it.
- **`as_cpp::wc3::types`**: the types a script sees with JASS files
  registered (the add-ons', JASS's, `nil_t`, the funcdefs), without
  registering their natives: what as-rs is told (`Engine::type_names`
  lists an engine's).
- **`as_cpp::wc3::register`**: JASS files (common.j, UjAPI.j ...: their
  `type`, `native` and `globals` lines) registered as UjAPI has them:
  - every handle type a value type of its own (4 bytes: its id), converted
    without a word to its parents (`unit` to `widget`, `agent`, `handle`)
    and to `int` and `uint`, compared with `==`;
  - `nil` (of `nil_t`) every handle type's nothing;
  - `integer` `int`, `real` `float`, `boolean` `bool`, a `string`
    parameter `const string &in`;
  - `code` a function's handle: `CallbackFunc@` (`void()`), for
    `Condition` and `Filter` `BoolexprFunc@` (`bool()`);
  - natives and globals in `Jass::` (a name declared again: the first
    file's), `print(const string &in)`;
  - `'hpea'` a rawcode as UjAPI has them: JASS's, up to eight bytes
    (one to four an `int`, five to eight an `int64`; the first byte
    highest; our patch of AngelScript's character literals, `as-cpp:` in
    `angelscript/source/as_compiler.cpp`; with an escape or a byte past
    ASCII, AngelScript's own character), and multi-line strings.

  A native's id is its index in what's returned: the host's function for
  it (the game's native as is; UjAPI's a stub till it's done).
- **`as-check`**: a script checked:

      as-check --jass common.j [--jass UjAPI.j] [--root dir] [-D word] war3map.as

  `#include "AS\\x.as"` is the root's file (the script's folder by
  default; any case). Each message `file:row:col: error|warning|info:
  text`; exit 1 when it doesn't build.

wc3-rs's language server builds a project's `war3map.as` with it as the
files are edited (`[as] natives=` its JASS files), each file's problems
said in it.

## What's not known yet

UjAPI's AngelScript (UnryzeC/WC3_AngelScript, closed) registers more than
this; its parser (`AngelScriptParser.exe`, `GeneratePredefined`) gives
what. Checked against the map SSD: what's found here and isn't an error
there is ours to change. `table` (UjAPI's `dictionary` of `uint64` keys),
`std::` (`std::command`, `string::hash`) aren't registered.

**An `int` where a handle goes** (`array<unit> X = {'hpea'}`,
`SetFrameAbsolutePoint(f, 4, x, y)`: about 60 of SSD's errors) is an
error for now: a handle becomes an `int` or `uint` without a word, not
back. Whether UjAPI takes it is to be tested in the game. To take it:
in `src/wc3.rs`'s `register`, where each handle type gets its
conversions (`// int → handle: here`), give each type an implicit
constructor of `int` (and `uint`): `asBEHAVE_CONSTRUCT` `void f(int)`,
not `explicit` (AngelScript converts implicitly by a one-argument
constructor), registered through a new `asc_behaviour` in
`cpp/glue.cpp`; a value type's `opImplConv` can't do it (it converts
from the type, and `int` has no methods).

## Licenses

AngelScript: zlib (`angelscript/LICENSE.md`). The rest: CC0 (`LICENSE`).
