# AtlantisOS-Sonde Linux

RS41-Wettersonden-Decoder mit ncurses TUI – läuft direkt im Terminal (auch über SSH).

## Abhängigkeiten installieren

```bash
make deps
# oder manuell:
sudo apt install librtlsdr-dev libfftw3-dev libncurses-dev build-essential
```

## Bauen

```bash
make
```

## Starten

```bash
./atlantis_sonde
```

Mit Optionen:
```bash
./atlantis_sonde -f 403000000 -g 400 -d 0 -p 0
#                 ^Frequenz Hz  ^Gain/10dB ^Gerät ^PPM-Korrektur
```

| Option | Bedeutung | Standard |
|--------|-----------|---------|
| `-f`   | Mittenfrequenz in Hz | 403000000 |
| `-g`   | Verstärkung (in 1/10 dB, 0 = Auto) | 400 (= 40 dB) |
| `-d`   | RTL-SDR Geräteindex | 0 |
| `-p`   | PPM-Frequenzkorrektur | 0 |

## TUI-Bedienung

| Taste | Funktion |
|-------|----------|
| `q` / `ESC` | Beenden |
| `Ctrl+C` | Beenden |

## Anzeige

```
[SCAN 2/4]  403.000 MHz  BW:±1200kHz  Gain:40 dB          [q] quit
████████████████  Spektrum (farbige Balken)  ████████████████
-1.2M    -0.6M       0       +0.6M    +1.2M    (Frequenzskala)
░░░░░▒▒▒▒▓▓▓▓████  Wasserfall (Farb-Heatmap)  ████▓▓▓▒▒▒░░░░
──────────────────────────────────────────────────────────────
SONDE: S3450312 | Frame: 1234 | Bat: 2900mV
GPS: 48.1234N  11.4567E | ALT: 25340m
Speed: 12.3m/s  vV:2.1m/s | Kurs: 135  | SVs: 8
```

**Farben:**
- Spektrum: Blau → Cyan → Grün → Gelb → Rot (schwach → stark)
- Wasserfall: Schwarz → Blau → Cyan → Grün → Gelb → Rot → Weiß
- Peak-Marker: Magenta senkrechte Linie
- Status `[LOCK]`: Grün / `[SCAN]`: Cyan

## Systemvoraussetzungen

- Linux x86_64 (getestet auf Ubuntu/Debian)
- RTL-SDR Dongle (RTL2832U)
- Terminal mit Farb-Unterstützung (256-Farben empfohlen)
- Mindestgröße: 80×24 Zeichen

## Unterschiede zur RPi-Version

| | RPi-Version | Linux-Version |
|-|-------------|---------------|
| Display | SDL2 (800×480 Touchscreen) | ncurses (Terminal, adaptiv) |
| GUI | Vollbild SDL-Fenster | Shell-TUI, läuft auch per SSH |
| Abhängigkeiten | SDL2, SDL2_ttf | ncurses |
| Decoder/RTL/FFT | identisch | identisch |
