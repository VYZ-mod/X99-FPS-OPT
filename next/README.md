# `next/` project layout

This directory contains the active X99 FPS OPT source tree. The repository-level guides and historical reports remain in the repository root.

## Folders

| Folder | Contents |
| --- | --- |
| [`core/`](core/) | Shared C++ headers: platform detection, scheduling policies, profile formats, runtime, and optimization modules. |
| [`tools/`](tools/) | Windows GUI, command-line entry point, hook DLL, and supporting utilities. |
| [`project/`](project/) | Visual Studio solution/project and cross-compile/PGO build scripts. |
| [`tests/`](tests/) | C++ tests, Python integration contracts, test data, and test logs. |
| [`docs/`](docs/) | Engineering documentation specific to this source tree. |
| `artifacts/` | Build output directory, created by the build scripts as needed. |

## Build

- **Visual Studio:** open [`project/X99FPSOPT.sln`](project/X99FPSOPT.sln) and build `Release | x64`.
- **MinGW cross-build:** run `project/build_cross_static.sh` from a Bash shell with a supported MinGW cross-compiler installed.
- **Windows MinGW helper:** use the repository-root `COMPILAR_w64devkit.bat`.

The project files use paths relative to `next/`; keep the folders together when downloading or moving this directory.

## Tests

Python integration contracts can be run from this directory, for example:

```bash
python3 tests/test_a21_contract.py
```

Portable C++ tests include their shared headers from `../core/`.
