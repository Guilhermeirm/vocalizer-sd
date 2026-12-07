VOCALIZER FOR SPEECH DISPATCHER (ORCA) - version 1.0

WHAT IT IS
A Speech Dispatcher output module that runs Nuance Vocalizer Expressive 2.2 voices natively on Linux (x86_64), without Wine, with low latency. The voice engine runs in a separate sandboxed process (Landlock and seccomp). If it crashes, the module says so and falls back to espeak-ng.

IMPORTANT: this package does NOT include the Nuance voices or driver (licensing). You must have your own legitimate copy of the files.

INSTALLATION
1. Install the package:  sudo apt install ./vocalizer-sd_1.0_amd64.deb
2. Unpack your voice files into a folder, for example ~/vocalizer.
3. Run, as a normal user (no sudo):  vocalizer-sd-setup ~/vocalizer
   It configures only your account and speaks a test sentence.
4. In Orca (Preferences, Voice) choose the "vocalizer" synthesizer. Restart Orca if it was already running.

UNINSTALL
vocalizer-sd-setup --desinstalar
sudo apt remove vocalizer-sd

PRIVACY AND SECURITY
- Logging is OFF by default. If you enable LogFile and LogText for diagnostics, the log records what you type, including passwords. The file is created readable only by you (mode 0600). Turn it off and delete it afterwards.
- The setup changes no system files; everything lives in your home folder.

TUNING
File: ~/.config/speech-dispatcher/modules/vocalizer.conf (commented). After editing, restart with:  pkill -x speech-dispatch; pkill -x sd_vocalizer  and restart Orca.
Optional real-time scheduling (lower latency): see GUIA-ORCA.pt.txt (Portuguese).

TROUBLESHOOTING
- No sound: check the last line of the setup test and the newest report in ~/.cache/vocalizer-sd.
- More details: /usr/share/doc/vocalizer-sd/GUIA-ORCA.pt.txt and RELATORIO-ANALISE.txt (Portuguese).

WHAT'S NEW IN 1.0
- Speech Dispatcher PAUSE is now real (as in RHVoice and ibmtts): speech continues to the next index mark, stops there and reports 704 PAUSE; before it behaved as STOP.
- Protected key names now come from Orca itself (keynames.py and its pt_BR, pt, es, ca, en translations).
- ModHoldMs (default 700): "left shift", "left control"... finish speaking when Orca cuts them without saying anything else.
- ChunkMin (default 0, off): for long utterances the first part is sent to the engine alone so audio starts earlier.
- See ORCA-ANALISE.txt (Portuguese) and ORCA-ISSUE-EN.txt: what Orca does with keys (Ctrl/Alt combinations are never echoed by Orca; Shift+Tab's Tab is not echoed either, per current Orca code).

LATENCY
With the LogFile option on (leave LogText off: only timings and events are logged), the module records its own timings. analisar_latencia.py, installed in /usr/share/doc/vocalizer-sd/, reads the log and prints median, p95 and p99. Cuts reported as "deferred on purpose" wait for ModHoldMs/MinPlayMs (key-name protection); they are not slowness.
Reference measurement (VMware VM, Ubuntu 26.04, USB DAC passed through, real-time on, 159 utterances): request to first audio in queue 5.3 ms median; engine 5.0 ms; delay to the sound card 72 ms median (about 230 ms with VMware's virtual sound card); immediate cut 9.4 ms median. Virtual machine numbers, not real hardware.
