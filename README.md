# CXEmulator

Run raw CPU code and supported executable formats through the shared xxemul engine.

## Run

```sh
CXEmulator --arch x86-32 --hex 'b8 2a 00 00 00 f4'
```

Use `CXEmulatorTUI` for the terminal interface or `CXEmulatorGUI` for the desktop interface. Use `--format` to select an executable loader, `--steps` to set the instruction limit, and `--trace` to show instructions.

## Build and package

Keep the required libraries in a sibling `_mylibs/` directory (`cdisasm`, `xxbyte`, `xxemul`, `xxfclib`, `xxwidgets`, `xxdebugscript`, and `xxdebug`). The Linux GUI requires GTK 3 development headers.

```sh
cmake -S . -B build -DBUILD_TESTING=OFF
cmake --build build --config Release
```

Run `bash packaging/linux.sh` on Linux or `packaging\windows.cmd` on Windows. The archive is written to `release/`.
