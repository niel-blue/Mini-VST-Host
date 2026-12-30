# VST2 compatibility

Mini VST Host uses one backend for all 64-bit VST2 DLLs. It does not select plug-ins by name or include plug-in-specific compatibility branches. Folder scanning checks the DLL's 64-bit format and required exports without loading the DLL. The selected plug-in is loaded only when opened.

The host provides the VST2 time callback on both the audio thread and other host threads, using a thread-local stopped snapshot outside audio processing. It does not read mutable audio-thread state from the editor or state-restoration threads.

VST2 audio uses the first two channels. Additional input channels are zeroed and additional output channels are discarded. State is stored in the host's `MiniVstHost.cfg` file.

The included fixture exercises time requests during initialization and state restoration, state save/load, editor lifecycle, audio processing, and stop/restart behavior. These automated checks do not guarantee compatibility with every third-party DLL or physical audio setup. A plug-in can fail because of its own initialization, dependencies, or unsupported behavior; the host does not modify plug-in DLLs.
