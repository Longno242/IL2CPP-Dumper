## What's new
- **Metadata v38 / v39** — compact index widths match Il2CppDumper (field/method indices stay 4-byte on Unity 6 v38/v39). Fixes dumps that failed with `could not derive index widths` (typeDef=76 / method=30 / image=36).
- **GUI** — Copy/Clear console, remembers last files and chips, dated `<Game>-timestamp` dump folders, dump summary
- **Can't dump?** — encrypted metadata tells you to use the runtime DLL. If the DLL also fails, the log names the **game** and opens a GitHub issue form.

## Download
- `dumper-v1.5.2-static-exe.zip` — `dumper-x64.exe` + `dumper-x86.exe`
- `dumper-v1.5.2-runtime-dll.zip` — `dumper-x64.dll` + `dumper-x86.dll`

Existing installs: open Updates (or relaunch) and choose Yes to replace with v1.5.2.