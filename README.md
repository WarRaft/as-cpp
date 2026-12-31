# as-cpp

AngelScript (the C++ library, 2.40.0 WIP, in `angelscript/`) built for
Warcraft III the way UjAPI embeds it: JASS's natives and globals in
`namespace Jass`, a script built by AngelScript's own compiler. Portable
build (`AS_MAX_PORTABILITY`: generic calling convention, no assembly), so
it cross-compiles like the rest (macOS, Linux, Windows). wc3-rs's language
server builds a project's `war3map.as` with it as files are edited (`[as]
natives=`; a worker process per map); wc3-run runs a map's with it, saves
and loads included (`src/jass/angelscript.rs` there).

## At a glance

- **Code:** `cpp/glue.cpp` (C interface: engine, registration by id,
  module of sections, `#include` callback, messages, `asc_type_name`,
  `asc_predefined`), `cpp/ujapi.cpp` (what UjAPI adds to the add-ons),
  `cpp/scripttable/` (UjAPI's `table`: the dictionary add-on with `uint64`
  keys), `cpp/run.cpp` (a script run: threads, delegates, calls to the host),
  `cpp/save.cpp` (its state saved and loaded), `cpp/same.h` (what must be the
  same on every machine), `src/run.rs` (`Script`, `Thread`, `Host`),
  `src/ffi.rs`, `src/lib.rs` (`Engine`), `src/syntax.rs`, `src/wc3.rs`
  (`register`, `types`), `src/jass.rs` (reading JASS files), `src/bin/`
  (`as-check`).
- **Build / test:** `cargo test` (`tests/wc3.rs`, `tests/run.rs`).
- **A new AngelScript:** `./update.sh <its sdk>`: the SDK as it comes, then
  `patches/` over it, the tests run; `--check` says whether `angelscript/` is
  just that.
- **Try:** `cargo run --example check -- file.as` (what the parser says);
  `as-check --jass common.j [--jass UjAPI.j] [--root dir] [-D word]
  war3map.as` — messages `file:row:col: error|warning|info: text`, exit 1
  if it doesn't build; `#include "AS\\x.as"` is the file beside the one
  it's in (`..` a folder up), else the root's (the script's folder by
  default), any case. `as-check --jass common.j --predefined` prints
  what's registered as an as.predefined file.
- **Held against UjAPI:** its `Parser/AngelScriptParser.exe` (32-bit,
  needs `msvcp140.dll`/`vcruntime140.dll` beside it: on the Windows VM
  the x86 `Microsoft.VCLibs.140.00.UWPDesktop` package has them) with a
  `settings.ini` of `[PARSER]` `GeneratePredefined = true`,
  `ExitAfterParse = true` and `Scripts\common.j` beside it writes
  `as.predefined`; a path given on stdin is checked (`RunMain = true`
  runs `main`, `print` shows). Diff the two by class: today the same but
  for the SDK's newer `any::retrieve ... const` and
  `datetime::get_weekDay`. The examples (`Examples/war3map.as`, `acf.as`)
  and the map SSD give the same messages in both.
- **Related:** [as-rs](../as-rs) is checked against this
  (`tests/against_angelscript.rs`). Licenses: AngelScript zlib
  (`angelscript/LICENSE.md`), the rest CC0.

## Rules

- **As UjAPI has it.** UjAPI's AngelScript (UnryzeC/WC3_AngelScript) is
  closed; its parser (`AngelScriptParser.exe`, `GeneratePredefined`) tells
  what it registers and what it says of a script. Whatever differs is
  ours to change.
- **AngelScript is updated, never edited:** `angelscript/` is made by
  `update.sh`. What differs is a patch in `patches/`, as few as can be (marked
  `as-cpp:` in the source); the rest of ours is by its open API. The patches:
  what isn't the same on every machine; rawcodes; a 32-bit unsigned
  constant to a signed type without the sign warning, `int c =
  0xFFFF00FF`, as UjAPI says nothing there; shifts: `>>` keeps the sign
  bit, an unsigned's too, `>>>` fills with zeros, the SDK's the other way
  about; `<<<`, `<<<=` are `<<`, `<<=`, overloaded by `opUShl`,
  `opUShl_r`, `<<<=` by nothing). Not taken: UjAPI's bug folding a 64-bit
  constant's `<<<` (`int64(3) <<< 2` is 0 there, 12 in a variable).
- Add-ons are the SDK's as they come (`../angelscript-master/sdk`), but
  for what has no generic calling convention (`grid`, the math add-on's
  `fpFromIEEE`/`closeTo`): registered in `cpp/ujapi.cpp`.
- `asPrepareMultithread` is called once (`call_once`) before any engine:
  engines are made on any thread.
- **A script runs the same everywhere** (the game is lockstep): locals start
  as zero, dictionaries keep their order, no address is seen by a script,
  the time is the host's.

## Reference

- **`Engine`:** add-ons as UjAPI has them (`string`, `any`, `datetime`,
  `ref`, `weakref`, `array<T>`, `grid<T>`, `dictionary` and `table` each
  taking `int` and `uint` too, math); types, global functions and methods
  (calls go to the host by id), a value type's `T(int)`, globals,
  funcdefs, typedefs; a module of sections, `#include`s from the host
  (`CScriptBuilder`, `from` the including section); the compiler's
  messages; `type_names`; `predefined`.
- **`syntax`:** a script built alone (add-ons only); `is_syntax`,
  `syntax_errors`: which messages are the parser's.
- **`wc3::types`:** the types a script sees with JASS files registered
  (add-ons', JASS's, `niltype`, funcdefs, typedefs) without registering natives —
  what as-rs is told.
- **`wc3::register`:** JASS files' `type`, `native`, `globals` lines:
  - each handle type a value type (4 bytes: its id), made of an `int`
    without a word (`unit u = 5`, `SetFrameAbsolutePoint(f, 4, x, y)`),
    converted implicitly to its parents (`unit` → `widget`, `agent`,
    `handle`), to `string` and to `niltype`, compared (`==`, `<`) with
    itself, its parents and `nil`; a parent compared with its children;
    not an `int` (`int id = u` an error: `Jass::GetHandleId`);
  - `nil` (of `niltype`, made of an `int`) every handle type's nothing;
  - typedefs `integer` (`int`), `boolean` (`bool`), `code` (`uint`);
  - `integer` `int`, `real` `float`, `boolean` `bool`, a `string`
    parameter `const string &in`;
  - `code` is `CallbackFunc@` (`void()`); for `Condition` and `Filter`
    `BoolexprFunc@` (`bool()`);
  - natives and globals in `Jass::` (a name declared again: the first
    file's), `Jass::TriggerSleepAction(double)` besides;
  - UjAPI's own functions (ids from `OWN` down): `print`, `FourCC`, `yield`,
    `createThread`/`createCoRoutine` (`funcdef void
    coroutine(dictionary@)`), `GetCallbackAddress`, `GetBoolexprAddress`,
    `std::sleep*`, `std::command`, `std::enable_string_caching`,
    `std::string::hash`/`hash64`, `std::chrono::get_ns/us/ms`;
  - `'hpea'` rawcodes as JASS's, up to 8 bytes (1–4 an `int`, 5–8 an
    `int64`, first byte highest); with an escape or a byte past ASCII,
    AngelScript's own character; multi-line strings.
  - A native's id is its index in what's returned; the host calls the
    game's native as is.

- **`run::Script`:** a module run: a thread a call, natives and what waits
  (`TriggerSleepAction`, `std::sleep`, `yield`, `createThread`,
  `createCoRoutine`, `std::chrono`) the `Host`'s; `code` given to the host is
  a number (a method's or a closure's too); a limit of statements.
- **Its state** (`save`, `load`): globals, objects, containers, closures and
  threads (asleep or not begun), by the names and numbers of the script built
  again from the same texts; nothing of the script runs at loading. Not saved
  (an error): an `any` holding an object by value, a `ref` to a function, a
  value type unknown to `save.cpp`. An add-on that's new needs its say there.

## UjAPI's faults, not taken

Seen by wc3-run running both on one map:

- `dictionary`'s and `table`'s integer literals read back as garbage (half of
  the 8 bytes got).
- `GetCallbackAddress` the same for different functions.
- `std::sleep_ms(500)` hardly sleeps; a sleep in `main` doesn't wait.
- After a sleep in a trigger's action `GetTriggerUnit` ends the thread.
- A local with no value is garbage; no limit of statements (an endless loop
  hangs the game).
