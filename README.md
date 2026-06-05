# MinMusicPlayer for Cardputer-Adv

Minimal microSD music player firmware for M5Stack Cardputer-Adv.

## Features

- Plays `.mp3`, `.wav`, and `.m4a` files from microSD.
- Uses M5GFX's Chinese efont for UTF-8 file and folder names.
- Default folder is `/Musics`.
- Recursively scans selected folders, so audio files inside subdirectories are included.
- Folder picker scans directories on the SD card, including nested directories.
- Minimal UI: current folder, song title, artist, optional embedded cover art, `current/total`, play state, shuffle state.
- Reads MP3 ID3 and M4A ilst title/artist/album metadata when present.
- Displays embedded MP3 JPEG/PNG cover art when the APIC frame can be decoded.
- Sequential and shuffle playback.

## Controls

- `Enter` or `Space`: pause/resume, or start playback if stopped.
- `.` or `>`: next track / next folder row.
- `;`, `:`, `,`, or `<`: previous track / previous folder row.
- `[` / `]`: volume down/up.
- `S`: toggle shuffle.
- `F`: open folder picker.
- `I`: show or hide key help.
- `Backspace` or `Esc`: leave folder picker.

## Build

```powershell
pio run
```

Flash with:

```powershell
pio run -t upload
```

If USB CDC upload becomes unstable after switching baud rate, use the slower
no-stub flashing helper:

```powershell
powershell -ExecutionPolicy Bypass -File tools\flash_serial.ps1 COM6
```

Monitor runtime diagnostics:

```powershell
powershell -ExecutionPolicy Bypass -File tools\monitor_serial.ps1 COM6 60
```

Upload a file to the microSD card over the debug serial link:

```powershell
powershell -ExecutionPolicy Bypass -File tools\upload_serial_file.ps1 COM6 sample.m4a /Musics/sample.m4a
```

Build installable binaries:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build_release.ps1
```

Outputs:

- `dist/minmusicplayer-cardputer-adv-app.bin`: app image for M5Launcher-style app install.
- `dist/minmusicplayer-cardputer-adv-merged.bin`: full image for flashing from `0x0`.

## SD Card

Create a folder named `/Musics` on the microSD card and place audio files inside it.

```text
/Musics
  song-1.mp3
  song-2.wav
  song-3.m4a
  Artist
    Album
      song-4.m4a
```

The player scans up to six directory levels below the selected folder.
