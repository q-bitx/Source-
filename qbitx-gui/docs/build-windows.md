# Building qbitx-gui for Windows (MinGW cross-compile on Linux/WSL)

Build a Windows `.exe` from Ubuntu or WSL using MinGW-w64 and Qt 6 (e.g. 6.6.3).

## Prerequisites

- **MinGW-w64** (Ubuntu/Debian): `sudo apt install mingw-w64 ninja-build cmake`
- **Qt 6.6.3** for MinGW and for host (e.g. install with [aqt](https://github.com/miurahr/aqtinstall)):
  - Target: `$HOME/Qt/6.6.3/mingw_64`
  - Host (for moc/rcc/uic): `$HOME/Qt/6.6.3/gcc_64`

## One-command build

From the project root:

```bash
./scripts/build-win.sh
```

Output: `build-win/qbitx-gui.exe` (PE32+ Windows executable).

## Manual configure + build

```bash
cmake -S . -B build-win -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DQt6_DIR=$HOME/Qt/6.6.3/mingw_64/lib/cmake/Qt6 \
  -DQT_HOST_PATH=$HOME/Qt/6.6.3/gcc_64 \
  -DQBITX_GUI_DISABLE_VULKAN=ON
cmake --build build-win -j$(nproc)
```

## Validation

- No host headers in compile commands:
  `ninja -C build-win -t commands | grep -F "/usr/include"` → should print nothing.
- Windows binary:
  `file build-win/qbitx-gui.exe` → `PE32+ executable (...) Windows`
- Application icon is embedded via `app_icon.rc` from `assets/qbitx_wallet_icon.ico`.
  Regenerate placeholder sizes with `python3 scripts/gen-wallet-icon.py` (requires Pillow).

## Installer icon

Build the installer from `installer/` with Inno Setup after bundling:

```bash
# SetupIconFile and shortcuts use assets/qbitx_wallet_icon.ico and {app}\qbitx-gui.exe
```

See `installer/qbitx-wallet.iss`.

## Custom Qt paths

Set before running the script or cmake:

- `QT_MINGW` / `Qt6_DIR`: Qt for MinGW (target).
- `QT_HOST` / `QT_HOST_PATH`: Qt for host (moc, rcc, uic).

## Core 0.4.2 bundle and installer

The bundle requires the official `qbitx-v0.4.2-windows-x64.zip` archive and checks its
published SHA-256. Missing or mismatched Core binaries must not be packaged.

```bash
CORE_ARCHIVE=/path/to/qbitx-v0.4.2-windows-x64.zip ./scripts/bundle-win.sh
```

Compile `installer/qbitx-wallet.iss` using Inno Setup 6 on Windows. The destination
page is always shown, including upgrades. Node and CLI binaries live beside
`qbitx-gui.exe`; automatic CLI detection follows the current application folder.
An explicit manual CLI path remains supported. Wallet/blockchain data stays in
the existing data directory when changing the installation destination.

Before distributing, check installation and upgrade to a custom path containing
spaces, launch/close, CLI version 0.4.2, and a send on a disposable test wallet.
After an ambiguous send failure, check history before retrying.


### Published Windows installer

The release GUI was built with Qt 6.6.3 (MinGW x64 target, Linux host tools),
`CMAKE_BUILD_TYPE=Release`, and `QBITX_GUI_DISABLE_VULKAN=ON`.
Strip the linked executable with `x86_64-w64-mingw32-strip --strip-unneeded`.

For the published payload, use the Qt and MinGW runtime files extracted from
`QBitX-Wallet-Setup-0.4.0.exe` (SHA-256
`bd8432abff1a6cb61c4ab07f3c5cecf6871bc843cb41c231d3225b51ee7c077e`).
Stage those files in `portable/` next to `installer/`, and replace
`qbitx-gui.exe` with the stripped build and `qbitx.exe` and `qbitx-cli.exe`
with the binaries from the official v0.4.2 x64 ZIP. Keep the icon under
`assets/` alongside those directories. Compile the checked-in
`installer/qbitx-wallet.iss` with Inno Setup 6. The installer build may embed
timestamps. Compare the bundled executables independently of the installer hash.
