# Changelog

All notable changes to this project are documented here.

## [Unreleased]

### Fixed
- **Enum values (static)** — default values were read from the PE instead of `global-metadata.dat`; now read from metadata with correct signedness and v29+ compressed ints.
- **String literals (static, classic metadata)** — literal data offset was never set (shadowed variable), so `Strings.json` was garbage.
- **Inflated generic names** — `GENERICINST` now resolves its definition (`List<System.String>`, `Func<System.Double, System.Double>`) and no longer copies the whole PE per lookup.
- **Address mapping** — `MapVATR` no longer returns file offsets for zero-filled section tails; unmapped pointers are rejected instead of reading the PE header.
- **Allocation guards** — table counts are bounds-checked against file size; metadata sections are validated up front; bad image ranges are skipped.
- **Metadata v39** — static dump now fails fast with a clear message instead of allocating GBs (use the runtime DLL).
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
