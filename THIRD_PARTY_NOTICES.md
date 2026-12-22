# Third-party notices

`pljpegli.exe`, `cjpegli.exe` and `djpegli.exe` built by this project are
statically linked against the open-source components listed below. Their
license texts are bundled with binary distributions in `dist/licenses/` and
are also present in the corresponding source directories / submodules.

| Component | Revision | License | Copyright / project |
|---|---|---|---|
| **jpegli** | `c7d342c2` (v0.12.0) | BSD-3-Clause | Copyright (c) the JPEG XL Project Authors — https://github.com/google/jpegli |
| **Highway** | `271a9a0` | Apache-2.0 OR BSD-3-Clause (one contrib file under CC0-1.0) | Copyright (c) the Highway Authors / Google LLC — https://github.com/google/highway |
| **Little CMS 2** | `5176347` | MIT | Copyright (c) 2023 Marti Maria Saguer — https://github.com/mm2/Little-CMS |
| **sjpeg** | `94e0df6` | Apache-2.0 | Copyright (c) Google Inc. — https://github.com/webmproject/sjpeg |
| **libpng** | `872555f` | PNG Reference Library License v2 | Copyright (c) the PNG Reference Library Authors — http://www.libpng.org/pub/png/libpng.html |
| **zlib** | `51b7f2a` | zlib License | Copyright (c) Jean-loup Gailly and Mark Adler — https://zlib.net |
| **libjpeg-turbo** | 2.1.5.1 (`8ecba36`) | BSD-3-Clause, IJG License, zlib License | Copyright (c) libjpeg-turbo authors / Independent JPEG Group — https://github.com/libjpeg-turbo/libjpeg-turbo |
| **APNG Disassembler (apngdis)** | bundled with jpegli | zlib License | Copyright (c) 2010-2015 Max Stepin — http://apngdis.sourceforge.net |
| **skcms** | `96d9171` | BSD-3-Clause | Copyright (c) 2018 Google Inc. — https://github.com/google/skcms (submodule of jpegli; not linked into the binaries of this build, which use lcms2) |

## License files bundled in `dist/licenses/`

- `jpegli-LICENSE` — BSD-3-Clause license of jpegli
- `jpegli-PATENTS` — additional patent grant from the jpegli project
- `LICENSE.highway` — Apache-2.0 and BSD-3-Clause texts for Highway
- `LICENSE.lcms` — MIT license of Little CMS 2
- `LICENSE.sjpeg` — Apache-2.0 license of sjpeg
- `libpng-LICENSE` — PNG Reference Library License v2
- `zlib-LICENSE` — zlib License
- `libjpeg-turbo-LICENSE.md`, `libjpeg-turbo-README.ijg` — libjpeg-turbo licenses (BSD-3-Clause, IJG, zlib)
- `LICENSE.apngdis` — zlib License of APNG Disassembler

## Notes

- The jpegli source tree is used unmodified as a git submodule pinned to the
  revision above. Its `LICENSE` and `PATENTS` files are kept in the submodule.
- The pljpegli-specific code in this repository is licensed under the
  BSD-3-Clause license; see `LICENSE`.
- This software is based in part on the work of the Independent JPEG Group.
- `DxO` and `PhotoLab` are trademarks of DxO Labs. `Google` and `jpegli` are
  trademarks or projects of Google LLC. This is an unofficial project and is
  not affiliated with, sponsored by, or endorsed by DxO Labs or Google LLC.
