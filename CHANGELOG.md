# Changelog

All notable changes to this project are documented here.

## [v1.5.2] - 2026-12-19

### Fixed
- **Metadata v38/v39 (static)** — compact index widths now match Il2CppDumper. Only TypeIndex / TypeDefinitionIndex / GenericContainerIndex (and ParameterIndex on v39) are narrowed from table counts; field/method/event/property/nested stay 4-byte until Unity’s later metadata versions. Nested and interface index arrays use the on-disk element size. This unblocks games that failed with `could not derive index widths` (e.g. typeDef=76, method=30, image=36).
- **v104+ header skip** — `typeInlineArrays` and v111 `methodSignatures` section headers are skipped so later Unity 6 metadata does not desync the remaining tables.
- **Encrypted metadata message** — bad magic now says the file is encrypted/packed and to use the runtime DLL, instead of “bad sanity”.

### Added
- **GUI** — Copy and Clear on the console; last assembly, metadata, output folder, and chips are restored next launch.
- **Dump folders** — each dump goes to `<output>\<Game>-YYYY-MM-DD-HHmm` so titles do not overwrite each other. Diff still compares against the previous dump of the same game. CLI uses this when you omit output-dir.
- **Dump summary** — game name, metadata version, image/class/method counts, output path, elapsed time.
- **Arch hint** — logs whether GameAssembly is x86 or x64 vs this exe (static dump still works either way; inject the matching DLL).
- **GitHub report** — if a dump cannot be recovered (encrypted metadata after trying the DLL, or the runtime DLL itself fails), the log names the **game** and a pre-filled issue URL. The runtime DLL also opens that GitHub form in the browser.
- **CLI** — `--help` lists `--log`. Runtime DLL: `IL2CPP_DUMP_DIR` overrides the Desktop\GameDump base.

## [v1.5.1] - 2026-12-14

### Changed
- **Static field names** — static fields are now `_StaticOffset` (offset inside the class static-field block) instead of `_RVA`, which implied a module address. JSON static fields use `offset`. Applies to both the EXE and the DLL. Static fields are no longer part of the `Diff` output, since they have no RVA.
- **GUI keyboard support** — Tab / Shift+Tab / arrow keys move a focus ring, Space or Enter activates, Esc hides it. Shift+Enter on a Browse button picks a folder.
- **GUI polish** — layout on a 4px grid, sentence-case labels, real corner radii (GDI `RoundRect` takes a diameter), option chips use neutral on/off states with a status dot instead of a green wall, one green dot marks a picked file, two font weights.

### Fixed
- **Static EXE speed** — the registration search rescanned the whole binary for every candidate; it now uses a one-time sorted reference index and a `memchr`-based pattern search. Easy Red 2: ~26 s to 1.3 s. A large game that took ~2 minutes should now take seconds.
- **Class types shown as `TypeHandle` (static, v27+)** — a field or parameter whose `Il2CppType` entry differs from the class's own (for example by attributes) was not resolved. It now falls back to the type index in the data word. On Easy Red 2 this fixed 10,090 unresolved names.
- **Console lines ran together (GUI)** — the log edit box needs `\r\n`; entries now wrap onto separate lines.
- **Enum values (static)** — default values were read from the PE instead of `global-metadata.dat`; now read from metadata with correct signedness and v29+ compressed ints.
- **String literals (static, classic metadata)** — literal data offset was never set (shadowed variable), so `Strings.json` was garbage.
- **Inflated generic names** — `GENERICINST` now resolves its definition (`List<System.String>`, `Func<System.Double, System.Double>`) and no longer copies the whole PE per lookup.
- **Address mapping** — `MapVATR` no longer returns file offsets for zero-filled section tails; unmapped pointers are rejected instead of reading the PE header.
- **Allocation guards** — table counts are bounds-checked against file size; metadata sections are validated up front; bad image ranges are skipped.
- **Metadata v38/v39 (static)** — real support. v38+ stores some indices in the smallest width that fits; record sizes are now derived from each table's size/count and cross-checked, instead of guessed. Verified on a Unity 6 v39 game (31k types, 232k methods) in about 8 s. Anything newer than v39 still fails fast with a clear message.
- **CLI** — a non-existent `output-dir` argument is created instead of silently ignored.

### Added
- CLI flags `--bodies`, `--unity`, `--log <file>`; usage shows the real exe name.
- HTTP timeouts for the update check / download.

## [v1.5.0] - 2026-11-15

### Added
- **Win32 / x86 builds** — runtime DLL uses direct IL2CPP calls on x86 (x64 spoof stubs are 64-bit only). Inject matching arch.
- **Native method bodies** — optional `Bodies` chip / `emit_method_bodies` writes capped native hex (`bodyHex` / `bodySize`) at each method RVA in JSON. IL2CPP has no C#/IL left.
- **Richer generic names** — parses generic containers/parameters; `List\`1` → `List<T>`; improves `GENERICINST` / `VAR` / `MVAR` type names in the static path.

### Changed
- Version **1.5.0**. Limitations updated: x86 supported; method bodies = native bytes; full concrete generic inflation still not done.

## [v1.4.4] - 2026-10-25

### Added
- **GUI dump options** — toggle chips for Unity/System inclusion and each output format (C++, C#, Rust, Python, JSON, Index, Images, Scripts, Stubs, Strings, Diff).
- **Output folder picker** — Set Folder / click the OUTPUT bar to choose the dump directory; Open still opens it.

### Fixed
- **Static field RVA (runtime)** — no longer treats `FieldInfo*` as a data RVA; uses `il2cpp_field_get_offset`.
- **Null namespaces** — classes / parents / interfaces are kept when namespace APIs return null.
- **Keyword-safe identifiers + JSON escape** on the runtime dump path (matched static EXE).
- **Index.json** — only replaced after a successful write so a mid-emit failure cannot leave the folder without an index.
- **GUI worker shutdown** — workers stop posting to HWND after close; COM init/uninit balanced; PowerShell unzip paths quote-safe.
- **Safer PE reads** in module discovery / export scan; DLL falls back to the best module candidate.

## [v1.4.3] - 2026-09-28

### Fixed
- **Self-update asset pick** — GitHub release JSON nests an `uploader` object; name lookup no longer walks into it and skips the zip. Falls back to a constructed `dumper-<tag>-static-exe.zip` URL.
- **Self-replace** — stages `dumper.exe.new`, waits until the running exe can be deleted, copies over it, then relaunches. App hard-exits after scheduling so the file unlocks.
- **Update prompt** — on GUI open, offers “A new update is available. Would you like to update?” when a newer release exists.
- **Log encoding** — update messages use ASCII so the console does not show mojibake.

## [v1.4.2] - 2026-09-28

### Added
- **Static EXE GUI refresh** — rounded cards, primary dump button, SET/DROP badges, framed console, dark title bar.

### Fixed
- **Runtime DLL unload hang** — after dump finished it printed `unloading` and froze. Console is closed first, then unload runs on a short delayed thread so CRT can unwind cleanly. Failed dumps also unload now.
- **Empty image set** — treat “assemblies but no images” as init failure instead of writing an empty dump.

## [v1.4.1] - 2026-09-22

### Added
- **Static EXE GUI** — custom grey/black Win32 UI (not ImGui): drag-drop assembly + metadata, Start Dump, log pane.
- **Check Update** — queries GitHub releases, can download the static zip and self-replace `dumper.exe`.
- CLI still available: `dumper.exe --cli <files…>`

### Fixed (static EXE)
- **PE section matching** — classify sections by flag masks instead of exact Characteristic values (fixes empty search lists on many normal Unity builds).
- **Registration discovery** — search more sections, try `mscorlib` / `UnityEngine.CoreModule` / image-name anchors, try multiple CodeRegistration layouts, soften pointer-range checks.
- **Folder discovery** — recursive `GameAssembly.dll` / `UserAssembly.dll` search and deeper `*_Data/il2cpp_data/Metadata` layouts.
- **Error messages** — report CodeRegistration vs MetadataRegistration failures instead of always blaming encryption.

## [v1.4.0] - 2026-09-01

### Added
- **Module auto-discovery** — runtime DLL scans loaded modules for `GameAssembly.dll`, `UserAssembly.dll`, renamed export tables, and `il2cpp_domain_get`.
- **Export table + pointer-table scan** — `experimental/export_scan` recovers `il2cpp_*` APIs when `GetProcAddress` fails but symbols still exist in the PE.
- **Expanded renamed-export recovery** — lower export threshold, partial-missing API trigger, alternate `domain_get` / `il2cpp_free` patterns, nested-type and interface iterator detection.
- **Static EXE** — folder discovery also checks `UserAssembly.dll`.

### Changed
- Init no longer hard-fails when a jmp gadget is missing; falls back to direct API calls.
- Gadget search also scans `UnityPlayer.dll`.
- Init logs module name, spoofer backend, and API scan path.

## [v1.3.1] - 2026-08-25

### Changed
- Release binaries renamed to **`dumper.dll`** (runtime) and **`dumper.exe`** (static).
- `images/` emits per-assembly **C#** files (`.cs`) instead of C++ headers.
- Docs reframed for metadata analysis / authorized research use.

## [v1.3.0] - 2026-08-02

### Added
- **Static offline EXE** — dump from `GameAssembly.dll` + `global-metadata.dat` without injecting (`IL2CPP Dumper Exe/`).
- **Experimental renamed-export resolve** — `IL2CPP Dumper/experimental/` recovers APIs when export *names* are stripped or obfuscated. Only runs after the normal resolve path fails.

### Notes
- Encrypted on-disk metadata still requires the runtime DLL.
- Normal IL2CPP games keep the existing export / UnityPlayer resolve path.

## [v1.2.0] - 2026-07-03

### Added
- **`Index.json`** — flat search index mapping full type/method names to symbol paths, RVAs, and signatures.
- **`images/` folder** — per-assembly C++ headers (`Assembly-CSharp.hpp`, etc.) for faster compiles on large games.
- **MethodInfo RVA** — `_MethodInfo` constants emitted next to method code RVAs (C++ and C#).
- **Inheritance metadata** — parent class, interfaces, and `[generic]` flag in dump comments and JSON.
- **Init diagnostics** — `rrid::get_init_error()` and console output showing the exact failure reason.
- **Export-based API resolution** — `GetProcAddress` fallback when UnityPlayer pattern scan fails.
- **Return spoofer v2** — new rbx/r15 stub with automatic fallback: legacy → v2 → direct call.
- **Multiple jmp gadgets** — tries `[rdi]`, `[rbx]`, `[rsi]`, `[rcx]` trampolines in `GameAssembly.dll`.
- **Optional parent/interface APIs** — `il2cpp_class_get_parent` and `il2cpp_class_get_interfaces` when available.

### Changed
- **Init polling** — retries `rrid::init()` up to 120 times (500 ms apart) instead of a fixed 2 s sleep in `dllmain.cpp`.
- **Method overload names** — now use parameter types (`TakeDamage_int_RVA`) instead of param count only (`TakeDamage_1_RVA`).
- **README** — updated with new output files, troubleshooting for detailed init errors, and v1.2.0 examples.
- **Legacy spoofer tried first** — more compatible with existing games before attempting the new v2 stub.

### Fixed
- **API scan cache** — reset on each init attempt so early failures don't permanently block retries.
- **Duplicate console output** — removed double logging from `printf` + `std::cout`.

---

## [v1.1.0] - 2026-06-24

### Added
- Multi-format dump output: **C#**, **Rust**, **Python**, and **JSON** in addition to C++.
- `GameDump.cs`, `GameDump.rs`, `GameDump.py`, `GameDump.json`, and `README.txt` in the output folder.
- Project renamed from Testicle to **IL2CPPDumper**.

### Changed
- `dumper.cpp` refactored to emit all five formats from a single dump pass.
- Console progress logging for each image during the dump.

---

## [v1.0.0]

### Added
- Initial release: runtime IL2CPP dumper injected as a DLL.
- `GameDump.hpp` with nested namespaces, field offsets, method RVAs, and C# signature comments.
- `rrid.hpp` IL2CPP metadata reader with return-address spoofing.
- Support for nested types, enums, static fields, and method overload disambiguation.
