# Plants vs. Zombies for Pixel Neko OS (64-bit Native Port)

Native 64-bit C++20 port of Plants vs. Zombies (based on `PvZ-Portable`, LGPL-3.0-or-later) for **Pixel Neko OS**, packaged as an isolated private Git Submodule (`games/pvz`) so the main OS repository remains 100% permissively licensed.

## Features
- **Zero copyrighted assets shipped**: Bring your own legally obtained PC GOTY `main.pak`.
  - Automatically checks `C:\GAME\pvz\main.pak`, saved path in `C:\GAME\pvz\pvz.ini`, and mounted removable/data drives (`D:\..Z:\`).
  - If not found, opens a bilingual Pixel Neko prompt window + native file dialog (`pxe_file_dialog_run`) so you can select `main.pak` from anywhere and persist the path to `pvz.ini`.
- **SSE2 Software Renderer + `libsdl_pxe`**: Zero OpenGL dependency, 800×600 native ARGB32 frame presentation + `F11` / `Alt+Enter` fullscreen toggle.
- **Full Audio Pipeline**:
  - `.mo3` dynamic multi-channel BGM via custom MO3→IT unpacker + `libxmp` (30-channel drum/hi-hat mixing).
  - `.ogg` (`stb_vorbis`), `.au` (Sun µ-law/A-law/PCM), `.wav`, and `.mp3` (`minimp3`) SFX + 32-voice user-space mixer routed through Pixel Neko OS's 8-channel kernel audio mixer.
- **Native Options & Hidden Levels**:
  - Native checkboxes in the Options dialog (`Hidden Levels`, `Unlock Modes`, `Run Background`) persisted to `pvz.ini`.
  - Exposes all 13 hidden Mini-Games (`Limbo Page`) and all 4 hidden Survival Endless modes (`Day/Night/Fog/Roof Endless`).
- **Built-in GOTY Trainer & Standalone 5-Tab Native Trainer (`pvz_trainer.pxe`)**:
  - Hotkeys: `Ctrl+F1` (+1000 Sun), `Ctrl+F2` (No Cooldown), `Ctrl+F3` (3× Wall-nut/Tall-nut), `Ctrl+F4` (3× Pumpkin), `Ctrl+F5` (Fast Cob Cannon), `Ctrl+F6` (Fast Chomper), `Ctrl+F7` (Auto-Collect), `Ctrl+F8` (Boost Resources), `Ctrl+F9` (Overlap Plant), `Ctrl+F10` (Run in Background), `Ctrl+F11` (+$1000 Coins), `Ctrl+F12` (+100m Tree of Wisdom), `Ctrl+NUM0` (Ultimate Nuke), `Ctrl+NUM1..4` (Quick Jumps), `Ctrl+NUM9` (Vase X-Ray).
  - Standalone `pvz_trainer.pxe` communicates via shared memory (`0x50565A31`) and includes an offline PopCap `main.pak` unpack/pack tool (Tab 5).

## Build
From the `pixel-neko-os` root directory:
```bash
make BUILD_PVZ=1 iso
```
