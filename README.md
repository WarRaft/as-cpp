# as-cpp

AngelScript (the C++ library, 2.40.0 WIP, in `angelscript/`) built for
Warcraft III the way UjAPI embeds it: JASS's natives and globals in
`namespace Jass`, a script built by AngelScript's own compiler. Portable
build (`AS_MAX_PORTABILITY`: generic calling convention, no assembly), so
it cross-compiles like the rest (macOS, Linux, Windows). wc3-rs's language
server builds a project's `war3map.as` with it as files are edited (`[as]
natives=`; a worker process per map).

## At a glance

- **Code:** `cpp/glue.cpp` (C interface: engine, registration by id,
  module of sections, `#include` callback, messages, `asc_type_name`),
  `src/ffi.rs`, `src/lib.rs` (`Engine`), `src/syntax.rs`, `src/wc3.rs`
  (`register`, `types`), `src/jass.rs` (reading JASS files), `src/bin/`
  (`as-check`).
- **Build / test:** `cargo test` (`tests/wc3.rs`).
- **Try:** `cargo run --example check -- file.as` (what the parser says);
  `as-check --jass common.j [--jass UjAPI.j] [--root dir] [-D word]
  war3map.as` — messages `file:row:col: error|warning|info: text`, exit 1
  if it doesn't build; `#include "AS\\x.as"` is the root's file (the
  script's folder by default, any case).
- **Related:** [as-rs](../as-rs) is checked against this
  (`tests/against_angelscript.rs`). Licenses: AngelScript zlib
  (`angelscript/LICENSE.md`), the rest CC0.

## Rules

- **As UjAPI has it.** UjAPI's AngelScript (UnryzeC/WC3_AngelScript) is
  closed; its parser (`AngelScriptParser.exe`, `GeneratePredefined`) tells
  what it registers. Checked against the map SSD: whatever is an error
  here and not there is ours to change.
- **AngelScript patched only where marked** (`as-cpp:` in
  `angelscript/source/as_compiler.cpp`: rawcodes).
- `asPrepareMultithread` is called once (`call_once`) before any engine:
  engines are made on any thread.

## Reference

- **`Engine`:** add-ons (`string`, `array<T>`, `dictionary`, math); types,
  global functions and methods (calls go to the host by id), globals,
  funcdefs; a module of sections, `#include`s from the host
  (`CScriptBuilder`); the compiler's messages; `type_names`.
- **`syntax`:** a script built alone (add-ons only); `is_syntax`,
  `syntax_errors`: which messages are the parser's.
- **`wc3::types`:** the types a script sees with JASS files registered
  (add-ons', JASS's, `nil_t`, funcdefs) without registering natives —
  what as-rs is told.
- **`wc3::register`:** JASS files' `type`, `native`, `globals` lines:
  - each handle type a value type (4 bytes: its id), converted implicitly
    to its parents (`unit` → `widget`, `agent`, `handle`) and to `int` and
    `uint`, compared with `==`;
  - `nil` (of `nil_t`) every handle type's nothing;
  - `integer` `int`, `real` `float`, `boolean` `bool`, a `string`
    parameter `const string &in`;
  - `code` is `CallbackFunc@` (`void()`); for `Condition` and `Filter`
    `BoolexprFunc@` (`bool()`);
  - natives and globals in `Jass::` (a name declared again: the first
    file's); `print(const string &in)`;
  - `'hpea'` rawcodes as JASS's, up to 8 bytes (1–4 an `int`, 5–8 an
    `int64`, first byte highest); with an escape or a byte past ASCII,
    AngelScript's own character; multi-line strings.
  - A native's id is its index in what's returned; the host calls the
    game's native as is, UjAPI's are stubs till done.

## Not yet

- `table` (UjAPI's `dictionary` with `uint64` keys) and `std::`
  (`std::command`, `string::hash`) aren't registered.
- **`int` where a handle goes** (`array<unit> X = {'hpea'}`,
  `SetFrameAbsolutePoint(f, 4, x, y)`: ~60 of SSD's errors) is an error
  for now: handle → `int`/`uint` is implicit, not back. Whether UjAPI
  takes it is to be tested in the game. To take it: in `src/wc3.rs`
  `register`, at `// int → handle: here`, give each handle type an
  implicit constructor of `int` (and `uint`) — `asBEHAVE_CONSTRUCT` `void
  f(int)`, not `explicit` — through a new `asc_behaviour` in
  `cpp/glue.cpp`. A value type's `opImplConv` can't (it converts from the
  type; `int` has no methods).
