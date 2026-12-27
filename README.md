# Kosha

*Kosha* (Sanskrit: a treasury, or the sheath that guards what is inside) is an offline, private watch: password vault, tasks, reminders and voice notes.

Smartwatch firmware (WatchOS v7.4) for the Waveshare ESP32-S3-Touch-AMOLED-2.06, with SecureVault running as an app.
More detail: [README_WATCHOS.md](README_WATCHOS.md).

<p align="center"><img src="docs/screens/hero.svg" width="780" alt="WatchOS watch faces"></p>

## Screens

Rendered by the firmware's own UI code on a PC, with sample data.

<table>
<tr><td align="center"><img src="docs/screens/watch-face.svg" width="180" alt="Watch face"><br>Watch face</td><td align="center"><img src="docs/screens/always-on.svg" width="180" alt="Always-on"><br>Always-on</td><td align="center"><img src="docs/screens/face-modular.svg" width="180" alt="Modular face"><br>Modular face</td><td align="center"><img src="docs/screens/face-rings.svg" width="180" alt="Rings face"><br>Rings face</td></tr>
<tr><td align="center"><img src="docs/screens/apps.svg" width="180" alt="Apps"><br>Apps</td><td align="center"><img src="docs/screens/lock.svg" width="180" alt="Lock screen"><br>Lock screen</td><td align="center"><img src="docs/screens/vault.svg" width="180" alt="Vault"><br>Vault</td><td align="center"><img src="docs/screens/voice-unlock.svg" width="180" alt="Voice unlock"><br>Voice unlock</td></tr>
<tr><td align="center"><img src="docs/screens/music.svg" width="180" alt="Music"><br>Music</td><td align="center"><img src="docs/screens/control-centre.svg" width="180" alt="Control centre"><br>Control centre</td><td align="center"><img src="docs/screens/timer.svg" width="180" alt="Quick timer"><br>Quick timer</td><td align="center"><img src="docs/screens/game-2048.svg" width="180" alt="2048"><br>2048</td></tr>
</table>

## Tasks and reminders

In the Tasks app, tap **+ New task** or **+ New reminder**; the bin icon deletes. Items added on the watch stay on the
watch. To sync with a Ventuno board, see [docs/VENTUNO_LINK.md](docs/VENTUNO_LINK.md).

## Build and flash (PlatformIO)

    pio run -e watchos -t upload
    pio run -e watchos -t flashmodel   # "Hi ESP" wake word model; needed once per board
    pio device monitor -e watchos

Always pass `-e watchos`.

## SD card

The first partition holds the vault. A second FAT32 or FAT16 partition holds music and voice notes.

## Third-party code

`components/`, `third_party/` and `models/` hold other authors' work under their own licences.
