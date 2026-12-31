# Third-party notices

`pljpegli.exe`, `cjpegli.exe` and `djpegli.exe` built by this project are
statically linked against the open-source components listed below. Their
license texts are bundled with the binary distributions and are also present
in the corresponding source directories / submodules.

- `pljpegli.exe` is distributed in `pljpegli-<version>-windows-x64.zip`
  together with the license files in `dist/licenses/` (jpegli, Highway, and
  the vendored pltools common core).
- `cjpegli.exe` and `djpegli.exe` are distributed in the separate, unofficial
  `jpegli-tools-<jpegli-version>-<commit>-unofficial-windows-x64.zip` together
  with all license files in `dist-tools/licenses/` and a `VERSION.txt` that
  records the upstream jpegli version and commit.

## Components linked into the binaries

| Component | Revision | License | Copyright / project | Used by |
|---|---|---|---|---|
| **jpegli** | `c7d342c2` (v0.12.0) | BSD-3-Clause (+ `PATENTS` additional patent grant) | Copyright (c) the JPEG XL Project Authors — https://github.com/google/jpegli | all three executables |
| **Highway** | `271a9a0` | Apache-2.0 OR BSD-3-Clause (one contrib file under CC0-1.0) | Copyright (c) the Highway Authors / Google LLC — https://github.com/google/highway | all three executables |
| **Little CMS 2** | `5176347` | MIT | Copyright (c) 2023 Marti Maria Saguer — https://github.com/mm2/Little-CMS | `cjpegli.exe`, `djpegli.exe` |
| **sjpeg** | `94e0df6` | Apache-2.0 | Copyright (c) Google Inc. — https://github.com/webmproject/sjpeg | `cjpegli.exe`, `djpegli.exe` |
| **libpng** | `872555f` | PNG Reference Library License v2 | Copyright (c) the PNG Reference Library Authors — http://www.libpng.org/pub/png/libpng.html | `cjpegli.exe`, `djpegli.exe` |
| **zlib** | `51b7f2a` | zlib License | Copyright (c) Jean-loup Gailly and Mark Adler — https://zlib.net | `cjpegli.exe`, `djpegli.exe` |
| **libjpeg-turbo** | 2.1.5.1 (`8ecba36`) | BSD-3-Clause, IJG License, zlib License | Copyright (c) libjpeg-turbo authors / Independent JPEG Group — https://github.com/libjpeg-turbo/libjpeg-turbo | `cjpegli.exe`, `djpegli.exe` (JPEG input decoding) |
| **APNG Disassembler (apngdis)** | bundled with jpegli | zlib License | Copyright (c) 2010-2015 Max Stepin — http://apngdis.sourceforge.net | `cjpegli.exe`, `djpegli.exe` (PNG/APNG decoding) |

`pljpegli.exe` additionally uses Windows Imaging Component (WIC) and other
Windows system DLLs provided by the operating system; those are not
redistributed with this project.

### Not linked into the binaries of this build

- **skcms** (`96d9171`, BSD-3-Clause, Copyright (c) 2018 Google Inc.,
  https://github.com/google/skcms) is a submodule of jpegli, but this build
  uses lcms2 instead (`JPEGLI_ENABLE_SKCMS=OFF`). Its license is still included
  in `dist-tools/licenses/skcms-LICENSE` for completeness.
- Only the core `lcms/src` sources (MIT) are compiled. The GPL-licensed lcms
  plugins (`third_party/lcms/plugins/`) and the `utils/` tools are not built
  or linked. The `contrib/` directories of libpng and zlib are not built either.

## Test-only dependencies (not part of the distributed binaries)

`tests/requirements.txt` installs packages into a local Python virtual
environment for generating synthetic test images and running the test-suite.
They are not linked into or distributed with the executables:

- Pillow — MIT-CMU License
- numpy — BSD-3-Clause (with 0BSD, MIT, Zlib and CC0-1.0 components)
- tifffile — BSD-3-Clause
- imagecodecs — BSD-3-Clause (its wheels bundle additional codecs under their
  own permissive licenses)

## License files bundled with the binaries

### Main zip (`pljpegli-<version>-windows-x64.zip`, for `pljpegli.exe`)

`pljpegli.exe` links jpegli and Highway as third-party libraries, and contains
pljpegli's own code plus the vendored pltools common core (both BSD-3-Clause).
`dist/licenses/` contains:

- `jpegli-LICENSE` — BSD-3-Clause license of jpegli
- `jpegli-PATENTS` — additional patent grant from the jpegli project
- `LICENSE.highway` — Apache-2.0, BSD-3-Clause and CC0-1.0 texts for Highway
- `LICENSE.pltools-common` — BSD-3-Clause license of the vendored pltools common core

### jpegli-tools zip (`jpegli-tools-<jpegli-version>-<commit>-unofficial-windows-x64.zip`, for `cjpegli.exe` / `djpegli.exe`)

`dist-tools/licenses/` contains all 11 files:

- `jpegli-LICENSE` — BSD-3-Clause license of jpegli
- `jpegli-PATENTS` — additional patent grant from the jpegli project
- `LICENSE.highway` — Apache-2.0, BSD-3-Clause and CC0-1.0 texts for Highway
- `LICENSE.lcms` — MIT license of Little CMS 2
- `LICENSE.sjpeg` — Apache-2.0 license of sjpeg
- `libpng-LICENSE` — PNG Reference Library License v2
- `zlib-LICENSE` — zlib License
- `libjpeg-turbo-LICENSE.md`, `libjpeg-turbo-README.ijg` — libjpeg-turbo licenses (BSD-3-Clause, IJG, zlib)
- `LICENSE.apngdis` — zlib License of APNG Disassembler
- `skcms-LICENSE` — BSD-3-Clause license of skcms (not linked in this build)

Both zips also include `LICENSE` and this `THIRD_PARTY_NOTICES.md`.

## Notes

- The jpegli source tree is used unmodified as a git submodule pinned to the
  revision above. Its `LICENSE` and `PATENTS` files are kept in the submodule.
- The pljpegli-specific code in this repository is licensed under the
  BSD-3-Clause license, Copyright (c) 2026 QQK; see `LICENSE`. Generic helpers
  come from the separate **pltools common core** project
  (https://github.com/QuunQuickKick/plcommon), also BSD-3-Clause, Copyright (c)
  2026 QQK, vendored at a fixed commit under `common/pltools-common/` (see
  `common/pltools-common.pin.json`). Its license text is bundled as
  `licenses/LICENSE.pltools-common`.
- XMP metadata is copied as raw bytes by this project's own code; no
  third-party XMP toolkit or SDK is used.
- This software is based in part on the work of the Independent JPEG Group.
- The executables are built with MSVC and statically link the Microsoft C/C++
  runtime; redistribution of that runtime is covered by the Microsoft Visual
  Studio license terms and requires no separate open-source notice.
- `DxO` and `PhotoLab` are trademarks of DxO Labs. `Google` and `jpegli` are
  trademarks or projects of Google LLC. This is an unofficial project and is
  not affiliated with, sponsored by, or endorsed by DxO Labs or Google LLC.
