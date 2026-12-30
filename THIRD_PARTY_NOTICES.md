# Third-party notices

Mini VST Host includes or derives portions of Windows audio and host infrastructure from Beatrice Forge Standalone. Its applicable MIT notice is retained in `licenses/Beatrice-MIT.txt`. No Beatrice inference library, model or proprietary engine is included.

The VST3 SDK is obtained separately at the revision pinned by CMake. Notices for its root, base, pluginterfaces and public.sdk are retained in `licenses/`. The complete dependency checkout retains its individual source notices. VSTGUI is not linked into this host; editors supplied by third-party plug-ins remain part of those plug-ins.

Optional ASIO builds compile the separately supplied SDK's `host/pc/asiolist.cpp` and use SDK interfaces. The existing ASIO 2.3.4 configuration uses the GPLv3 option in the SDK's dual-license notice. See `licenses/ASIO-SDK.txt` and `licenses/GPL-3.0.txt`. The SDK and ASIO drivers are not included in this source package.

VST and ASIO are trademarks of Steinberg Media Technologies GmbH. Third-party VST plug-ins and device drivers are not distributed with this project.
The minimal VST2 interoperability layout/opcodes in `src/plugin/vst2_abi.h` were checked/adapted against the independently developed VeSTige interface by Javier Serrano Polo (Copyright 2006), distributed under GPL-2.0-or-later. This adaptation is distributed under GPL-3.0-only. Reference: https://github.com/falkTX/Carla/blob/main/source/includes/vestige/vestige.h . No Steinberg VST2 SDK is included or required. See `licenses/VeSTige.txt`.
