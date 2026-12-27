# CXEmulator

Run raw CPU code and supported executable formats through the shared xxemul engine.

## Run

```sh
CXEmulator --arch x86-32 --hex 'b8 2a 00 00 00 f4'
```

Use `CXEmulatorTUI` for the terminal interface or `CXEmulatorGUI` for the desktop interface. Use `--format` to select an executable loader, `--steps` to set the instruction limit, and `--trace` to show instructions.

## System emulators

| Project | Runs |
| --- | --- |
| [CXAtariSTEmulator](https://github.com/horsicq/CXAtariSTEmulator) | Atari ST programs and floppy disk images |
| [CXNetBSDEmulator](https://github.com/horsicq/CXNetBSDEmulator) | NetBSD programs for i386 and amd64 |
| [CXOpenBSDEmulator](https://github.com/horsicq/CXOpenBSDEmulator) | OpenBSD programs for i386 and amd64 |

## Build and package

Initialize the pinned dependencies under `dep/`. The Linux GUI requires GTK 3 development headers.

```sh
git submodule update --init --recursive
cmake -S . -B build -DBUILD_TESTING=OFF
cmake --build build --config Release
```

The maintained layout also works with a sibling `_mylibs/` directory.

Run `bash packaging/linux.sh` on Linux or `packaging\windows.cmd` on Windows. The archive is written to `release/`.
