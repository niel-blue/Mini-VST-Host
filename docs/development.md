# Development notes / 開発メモ

## Source layout

`src/app` contains the Windows interface, plug-in selection and session handling. `src/plugin` hosts VST3 and 64-bit VST2 modules behind a shared interface. `src/audio` contains the serial processing path, WASAPI and optional ASIO backends, and the additional WASAPI output. `src/settings` stores host preferences and plug-in state in the single `MiniVstHost.cfg` file.

The UI thread owns configuration and plug-in changes. Chain add, remove, reorder and mode changes stop callbacks before changing ownership. Audio callbacks use preallocated buffers and perform no file I/O or memory allocation. Mode and gain changes are passed to the audio thread through atomic state and applied with short ramps.

The MULTI chain processes rows in order. ON uses processed output, BYPASS passes the row input, and MIX adds the row input to processed output before passing the sum downstream. The host does not normalize MIX output.

Plug-in and audio COM objects are destroyed before COM is uninitialized. Editors for restored MULTI rows are created when the user first opens them.

## Build checks

```powershell
cmake --build build --config Release --target mini_vst_host
ctest --test-dir build -C Release --output-on-failure
```

ASIO is disabled by default and requires a separately obtained SDK under its applicable license terms. SDK checkouts, drivers, third-party plug-ins, user CFG files and build outputs do not belong in this repository. `MINI_BUILD_PROBES=ON` enables manual diagnostics that can use real audio devices and plug-ins; they are separate from the regular tests.

## Source packaging

`tools/package_source.ps1` packages only source, tests, assets, public documentation, license texts and notices. It excludes build output, backups, SDK checkouts and user configuration/state files.
