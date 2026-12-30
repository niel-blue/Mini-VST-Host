[日本語](README.md) | [English](README_EN.md)

# Mini VST Host

A lightweight standalone VST host for Windows x64. It loads VST2 and VST3 plug-ins and provides SOLO mode for one plug-in and MULTI mode for a serial chain.

<p><img width="300" alt="Mini VST Host dark theme" src="assets/screenshots/mini-vst-host-multi-dark.png" /> <img width="300" alt="Mini VST Host light theme" src="assets/screenshots/mini-vst-host-multi-light.png" /></p>

Both themes show the same nine plug-ins in MULTI mode, with Audio-Bridge and MediaPlayer VST set to MIX. The dark theme is on the left and the light theme is on the right.

## Features

- Load one plug-in in SOLO mode or process several plug-ins from top to bottom in MULTI mode
- Add and reorder rows, scroll the list, open each plug-in editor, and adjust per-plug-in output gain
- Set each MULTI row to ON, BYPASS, or MIX
- MIX adds that row's incoming signal to its processed output and sends the sum to the next row. No automatic level adjustment is applied
- Supports 64-bit VST2 DLLs and VST3 plug-ins. Registered folders are scanned recursively
- WASAPI and optional ASIO input/output. With ASIO, the final chain signal can also be sent to an additional WASAPI output
- Dark and light themes, with separate saved window sizes for SOLO and MULTI

The MULTI signal path runs from input through each row in order to output. It does not provide arbitrary branching or parallel routing. To prevent accidental removal, the first click on a delete button arms it; clicking the same button again within 2.5 seconds removes the plug-in.

## Requirements and limitations

- Windows x64
- VST2 support is limited to 64-bit DLLs. 32-bit VST2, MIDI, and tempo synchronization are not supported
- VST3 main audio buses support mono and stereo. Arbitrary multichannel routing is not supported
- Plug-ins run inside the host process. A faulty plug-in can terminate the host

## Storage

Host preferences and plug-in state managed by the host are stored together in `MiniVstHost.cfg` beside the executable. The host does not write its preferences to the Windows Registry or AppData. It reads registry entries to discover ASIO drivers. Storage performed by third-party plug-ins depends on each plug-in. The executable directory must be writable.

## Build

Visual Studio 2022 C++ tools, the Windows SDK, and CMake 3.25 or later are required. The first CMake configuration obtains the pinned VST3 SDK revision, so Git and an internet connection are also required. ASIO is disabled by default.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target mini_vst_host
ctest --test-dir build -C Release --output-on-failure
```

To use a local VST3 SDK, configure with `-DVST3SDK_ROOT="C:/SDK/vst3sdk"`. The pinned revision is `9fad9770f2ae8542ab1a548a68c1ad1ac690abe0`.

To enable ASIO, provide a separately obtained ASIO SDK under its applicable license terms.

```powershell
cmake -S . -B build-asio -G "Visual Studio 17 2022" -A x64 -DMINI_ENABLE_ASIO=ON -DASIO_SDK_ROOT="C:/SDK/ASIOSDK"
cmake --build build-asio --config Release --target mini_vst_host
```

## License

Original Mini VST Host code is released under the GNU General Public License version 3 only (GPL-3.0-only). See [LICENSE](LICENSE). Notices for third-party code and SDKs are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and the accompanying license texts. VST, VST3, and ASIO are trademarks of Steinberg Media Technologies GmbH. No VST plug-ins or ASIO drivers are included.
