# RFLog

RFLog is a Qt-based desktop application for managing amateur radio logs with a strong focus on **offline geographic visualization**.

The software is designed to work entirely without an Internet connection, making it suitable for portable operations, remote locations, and field use. All data — including callsigns, locators, and maps — is handled locally.

RFLog aims to combine radio log management with map-based analysis in a lightweight desktop application, without relying on online services or external APIs.

**Website:** https://www.in3kgw.it/rflog.html (screenshots, databases updated daily, callsign upload)

## Download

Ready-made packages, built automatically by GitHub Actions on every change ([release](https://github.com/DoppiaZeta/RFLog/releases/tag/ultima)):

- [RFLog-x86_64.AppImage](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-x86_64.AppImage): any recent Linux on a PC (Ubuntu 22.04+, Mint, Fedora, Arch...): `chmod +x RFLog-x86_64.AppImage` and run it; [aarch64](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-aarch64.AppImage) for ARM 64-bit (Ubuntu 24.04+)
- [rflog_amd64.deb](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/rflog_amd64.deb): Debian 13 and derivatives, x86-64 PC
- [rflog_arm64.deb](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/rflog_arm64.deb): Debian 13 and derivatives on ARM 64-bit (Raspberry Pi OS trixie)
- [RFLog-windows-x64.zip](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-windows-x64.zip): Windows 10/11 64-bit, unzip and start `RFLog.exe`
- [RFLog-macos.dmg](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-macos.dmg): macOS 13+ (Apple Silicon and Intel); not signed by Apple, so the first time right-click RFLog and choose Open

On Linux: `sudo apt install ./rflog_amd64.deb`, then run `rflog`.


## Requirements (Debian/Ubuntu)

Install the required packages:

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential \
  qt6-base-dev \
  qt6-base-dev-tools \
  libqt6sql6-sqlite \
  xz-utils
```

> `xz-utils` is required to decompress `.lzma` database files.

## Build

From this directory:

```bash
qmake6 RFLog.pro
make -j"$(nproc)"
```

The `RFLog` executable will be generated in the current directory.

## Required Databases

Before starting the application, make sure the databases are present **in the same directory as the executable**:

1. **nominativi.db.lzma**
   - Decompress the file in the same directory as the executable.
   - Example:
     ```bash
     unxz -k nominativi.db.lzma
     ```

2. **locatori.db.lzma**
   - Decompress the file in the same directory as the executable.
   - Example:
     ```bash
     unxz -k locatori.db.lzma
     ```
   - If the directory still holds the old `locatori_fine.db` and `locatori.db` is missing,
     RFLog converts it by itself on first start (about a minute) and writes a report
     to `conversione_locatori.log`. The conversion can also be run by hand with
     `tools/convertidb` (`convertidb locatori_fine.db locatori.db`).
   - The distributed `locatori.db` uses English place names where they exist (Lombardy,
     Milan, Bavaria...), taken from GeoNames with `tools/nomiinglesi/nomi_inglesi.py`;
     the automatic conversion from the old file does not apply them.

## Run

```bash
./RFLog
```
