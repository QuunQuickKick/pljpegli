# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
"""End-to-end tests for pljpegli.exe (run with the project venv).

    .venv\\Scripts\\python.exe tests\\run_tests.py
"""
from __future__ import annotations

import io
import os
import shutil
import struct
import subprocess
import sys
import zlib

from PIL import Image, ImageCms
import numpy as np
import tifffile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "tests", "data")
WORK = os.path.join(ROOT, "tests", "work")
EXE = os.path.join(ROOT, "build", "pljpegli", "pljpegli.exe")
INI = os.path.join(ROOT, "pljpegli", "pljpegli.ini")

passed = 0
failed = 0


def check(cond, msg):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print("FAIL:", msg)


def run(args, exe=EXE, cwd=None):
    p = subprocess.run(
        [exe] + args,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=cwd or ROOT,
    )
    out = p.stdout.decode("utf-8", "replace")
    err = p.stderr.decode("utf-8", "replace")
    return p.returncode, out, err


def profile_desc(icc):
    if not icc:
        return ""
    try:
        return ImageCms.getProfileDescription(
            ImageCms.ImageCmsProfile(io.BytesIO(icc))
        ).strip()
    except Exception:
        return "?"


def chroma_of(im):
    # im.layer: [(id, h, v, qtable), ...]; luma sampling factors (1,1)=444,
    # (1,2)=440, (2,1)=422, (2,2)=420.
    _, h, v, _ = im.layer[0]
    return {(1, 1): "444", (1, 2): "440", (2, 1): "422", (2, 2): "420"}.get(
        (h, v), f"?{h}x{v}"
    )


def main():
    if os.path.isdir(WORK):
        shutil.rmtree(WORK)
    os.makedirs(WORK)
    outdir = os.path.join(WORK, "out")
    os.makedirs(outdir)

    # --- Basic matrix of input formats ------------------------------------
    cases = [
        # file, expected mode, expected ICC substring, expect EXIF
        ("photo_srgb_16.tif", "RGB", "sRGB", True),
        ("photo_srgb_16_lzw.tif", "RGB", "sRGB", True),
        ("photo_srgb_16_deflate.tif", "RGB", "sRGB", True),
        ("photo_srgb_16_adobedeflate.tif", "RGB", "sRGB", True),
        ("photo_srgb_16_packbits.tif", "RGB", "sRGB", True),
        ("photo_srgb_8.tif", "RGB", "sRGB", True),
        ("photo_srgb_16.png", "RGB", "sRGB", True),
        ("photo_srgb_8.png", "RGB", "sRGB", True),
        ("photo_rgba_8.png", "RGB", "", False),
        ("photo_srgb.jpg", "RGB", "sRGB", True),
        # TIFFs always carry some IFD0 tags (Software etc.), so EXIF is rebuilt.
        ("photo_noicc_16.tif", "RGB", "", True),
        ("gray_16.tif", "L", "sRGB", True),
        ("photo_widegamut_16.tif", "RGB", "Test Wide Gamut RGB", True),
    ]
    for name, mode, icc_sub, want_exif in cases:
        src = os.path.join(DATA, name)
        stem = os.path.splitext(name)[0]
        rc, out, err = run(["-o", outdir, "--suffix", "_t", src])
        dst = os.path.join(outdir, stem + "_t.jpg")
        check(rc == 0, f"{name}: exit code {rc}, stderr={err!r}")
        if not os.path.exists(dst):
            check(False, f"{name}: output {dst} missing")
            continue
        with Image.open(dst) as im, Image.open(src) as s:
            check(im.size == s.size, f"{name}: size {im.size} != {s.size}")
            check(im.mode == mode, f"{name}: mode {im.mode} != {mode}")
            icc = im.info.get("icc_profile") or b""
            desc = profile_desc(icc)
            check(icc_sub in desc, f"{name}: ICC {desc!r} lacks {icc_sub!r}")
            exif = im.info.get("exif") or b""
            check(bool(exif) == want_exif, f"{name}: exif presence {bool(exif)} != {want_exif}")
            if want_exif and name not in ("photo_noicc_16.tif", "gray_16.tif"):
                ex = im.getexif()
                dto = ex.get_ifd(0x8769).get(36867)
                check(bool(dto), f"{name}: DateTimeOriginal missing in output EXIF")
                gps = ex.get_ifd(0x8825)
                check(gps.get(1) == "N" and gps.get(3) == "E",
                      f"{name}: GPS tags missing in output EXIF: {dict(gps)!r}")
                if name.startswith("photo_srgb_") and name.endswith(".tif"):
                    check(ex.get(271) == "TestMake" and ex.get(272) == "TestModel",
                          f"{name}: Make/Model not rebuilt from TIFF IFD0: {ex.get(271)!r} {ex.get(272)!r}")
                    check(ex.get(315) == "Test Photographer", f"{name}: Artist missing")
                    check(ex.get(33432) == "Copyright Test", f"{name}: Copyright missing")
        print(f"ok  {name:32s} -> {os.path.getsize(dst):>9,d} bytes")

    # 8-bit vs 16-bit sources: the 16-bit TIFF must be accepted and encoded.
    with Image.open(os.path.join(outdir, "photo_srgb_16_t.jpg")) as im:
        check(im.info.get("progressive") == 1, "default should be progressive")
        check(chroma_of(im) == "444", f"default chroma should be 444, got {chroma_of(im)}")

    # Wide-gamut ICC must survive byte-for-byte.
    with Image.open(os.path.join(DATA, "photo_widegamut_16.tif")) as s, Image.open(
        os.path.join(outdir, "photo_widegamut_16_t.jpg")
    ) as im:
        src_icc = s.info.get("icc_profile") or b""
        out_icc = im.info.get("icc_profile") or b""
        check(len(src_icc) > 0 and out_icc == src_icc,
              f"wide-gamut ICC changed: src={len(src_icc)} out={len(out_icc)}")

    # EXIF from JPEG input is copied verbatim.
    with Image.open(os.path.join(DATA, "photo_srgb.jpg")) as s, Image.open(
        os.path.join(outdir, "photo_srgb_t.jpg")
    ) as d:
        check(s.info.get("exif") == d.info.get("exif"), "JPEG EXIF not copied verbatim")

    # --- PhotoLab-style intermediate handling -----------------------------
    naming = os.path.join(WORK, "naming")
    os.makedirs(naming)
    temp_in = os.path.join(naming, "IMG_0001_openWith.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run([temp_in])
    check(rc == 0, f"openWith: exit {rc} {err}")
    check(os.path.exists(os.path.join(naming, "IMG_0001_jpegli.jpg")), "openWith: output name")
    check(not os.path.exists(temp_in), "openWith: temp file should be deleted")
    check("temp removed" in out, "openWith: progress should mention temp removed")

    temp_in = os.path.join(naming, "IMG_0002_openWith.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run(["--keep-temp", "--suffix", "", temp_in])
    check(rc == 0 and os.path.exists(temp_in), "keep-temp should keep input")
    check(os.path.exists(os.path.join(naming, "IMG_0002.jpg")), "empty suffix name")

    # Camera-style name: IMG_0003.ARW_openWith.tif -> IMG_0003_jpegli.jpg
    temp_in = os.path.join(naming, "IMG_0003.ARW_openWith.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run(["--keep-temp", temp_in])
    check(rc == 0 and os.path.exists(os.path.join(naming, "IMG_0003_jpegli.jpg")),
          "RAW-style openWith name handling")

    # Never overwrite the input itself when suffix is empty.
    copy_jpg = os.path.join(naming, "photo.jpg")
    shutil.copyfile(os.path.join(DATA, "photo_srgb.jpg"), copy_jpg)
    with open(copy_jpg, "rb") as f:
        before = f.read()
    rc, out, err = run(["--suffix", "", copy_jpg])
    check(rc == 0, f"self-overwrite guard: exit {rc} {err}")
    with open(copy_jpg, "rb") as f:
        check(f.read() == before, "input JPEG must not be modified")
    check(os.path.exists(os.path.join(naming, "photo_jpegli.jpg")), "self-overwrite fallback name")

    # Same check through a differently-spelled output directory: "-o ." with a
    # relative input must not overwrite "photo.jpg" with itself.
    alias = os.path.join(WORK, "alias")
    os.makedirs(alias)
    alias_in = os.path.join(alias, "photo.jpg")
    shutil.copyfile(os.path.join(DATA, "photo_srgb.jpg"), alias_in)
    with open(alias_in, "rb") as f:
        before = f.read()
    rc, out, err = run(["-o", ".", "--suffix", "", "photo.jpg"], cwd=alias)
    check(rc == 0, f"alias self-overwrite guard: exit {rc} {err}")
    with open(alias_in, "rb") as f:
        check(f.read() == before, "alias: input JPEG must not be modified")
    check(os.path.exists(os.path.join(alias, "photo_jpegli.jpg")),
          "alias: fallback output name missing")

    # PhotoLab 9 style: NZ6_0001_DxO.tif -> NZ6_0001_jpegli.jpg, temp removed.
    temp_in = os.path.join(naming, "NZ6_0001_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run([temp_in])
    check(rc == 0, f"DxO: exit {rc} {err}")
    check(os.path.exists(os.path.join(naming, "NZ6_0001_jpegli.jpg")), "DxO: output name")
    check(not os.path.exists(temp_in), "DxO: temp file should be deleted")
    check("temp removed" in out, "DxO: progress should mention temp removed")

    # PhotoLab may keep the original extension: NZ6_0002.ARW_DxO.tif.
    temp_in = os.path.join(naming, "NZ6_0002.ARW_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run([temp_in])
    check(rc == 0 and os.path.exists(os.path.join(naming, "NZ6_0002_jpegli.jpg")),
          "DxO with original extension: output name")
    check(not os.path.exists(temp_in), "DxO with original extension: temp deleted")

    temp_in = os.path.join(naming, "NZ6_0003_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), temp_in)
    rc, out, err = run(["--keep-temp", "--suffix", "", temp_in])
    check(rc == 0 and os.path.exists(temp_in), "DxO keep-temp should keep input")
    check(os.path.exists(os.path.join(naming, "NZ6_0003.jpg")), "DxO empty suffix name")

    # --- Overwrite / no-overwrite -----------------------------------------
    src = os.path.join(DATA, "photo_srgb_8.tif")
    ow = os.path.join(WORK, "overwrite")
    os.makedirs(ow)
    rc, _, err = run(["-o", ow, "--no-overwrite", src])
    rc2, _, err2 = run(["-o", ow, "--no-overwrite", src])
    check(rc == 0 and rc2 == 0, f"no-overwrite exits {rc},{rc2} {err} {err2}")
    names = sorted(os.listdir(ow))
    check(names == ["photo_srgb_8_jpegli-1.jpg", "photo_srgb_8_jpegli.jpg"], f"no-overwrite names {names}")
    rc, _, err = run(["-o", ow, "--overwrite", src])
    check(rc == 0 and sorted(os.listdir(ow)) == names, "overwrite keeps single set of names")

    # --- Options ------------------------------------------------------------
    opt = os.path.join(WORK, "opt")
    os.makedirs(opt)
    rc, out, err = run(["-o", opt, "--suffix", "", "-q", "85", "--chroma", "420",
                        "-p", "0", "--no-exif", "--no-icc", src])
    check(rc == 0, f"options: exit {rc} {err}")
    with Image.open(os.path.join(opt, "photo_srgb_8.jpg")) as im:
        check(chroma_of(im) == "420", f"chroma option: {chroma_of(im)}")
        check(im.info.get("progressive") is None or im.info.get("progressive") == 0,
              "progressive 0 should be sequential")
        check(not im.info.get("icc_profile"), "--no-icc should drop ICC")
        check(not im.info.get("exif"), "--no-exif should drop EXIF")
    rc, out, err = run(["-o", opt, "--suffix", "_d", "-d", "0.5", src])
    check(rc == 0 and os.path.getsize(os.path.join(opt, "photo_srgb_8_d.jpg")) >
          os.path.getsize(os.path.join(opt, "photo_srgb_8.jpg")), "distance 0.5 larger than q85")

    # --- Config file next to the exe ---------------------------------------
    exetest = os.path.join(WORK, "exetest")
    os.makedirs(exetest)
    shutil.copyfile(EXE, os.path.join(exetest, "pljpegli.exe"))
    with open(os.path.join(exetest, "pljpegli.ini"), "w", encoding="utf-8") as f:
        f.write(
            "quality=80\nchroma=420\nprogressive=1\nsuffix=_cfg\noutdir=cfgout\n"
            "overwrite=true\ndelete_temp=false\nkeep_exif=false\nlog=false\n"
        )
    cfg_in = os.path.join(exetest, "IMG_0010_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), cfg_in)
    rc, out, err = run([cfg_in], exe=os.path.join(exetest, "pljpegli.exe"))
    cfg_out = os.path.join(exetest, "cfgout", "IMG_0010_cfg.jpg")
    check(rc == 0, f"ini run exit {rc} {err}")
    check(os.path.exists(cfg_out), "ini outdir/suffix not applied")
    check(os.path.exists(cfg_in), "ini delete_temp=false not applied")
    with Image.open(cfg_out) as im:
        check(chroma_of(im) == "420", f"ini chroma: {chroma_of(im)}")
        check(not im.info.get("exif"), "ini keep_exif=false not applied")
    # CLI overrides ini
    rc, out, err = run(["--chroma", "444", "-d", "1.0", cfg_in],
                       exe=os.path.join(exetest, "pljpegli.exe"))
    check(rc == 0, f"ini+cli exit {rc} {err}")
    with Image.open(cfg_out) as im:
        check(chroma_of(im) == "444", f"CLI chroma override failed: {chroma_of(im)}")

    # --- Custom intermediate suffix via ini and CLI ------------------------
    custom = os.path.join(WORK, "custom")
    os.makedirs(custom)
    shutil.copyfile(EXE, os.path.join(custom, "pljpegli.exe"))
    with open(os.path.join(custom, "pljpegli.ini"), "w", encoding="utf-8") as f:
        f.write("temp_suffixes=_DxO; _MyTemp\nlog=false\n")
    # Custom suffix from the ini: stripped for the name and deleted.
    ci = os.path.join(custom, "SHOT_0001_MyTemp.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), ci)
    rc, out, err = run([ci], exe=os.path.join(custom, "pljpegli.exe"))
    check(rc == 0, f"custom suffix ini: exit {rc} {err}")
    check(os.path.exists(os.path.join(custom, "SHOT_0001_jpegli.jpg")),
          "custom suffix ini: output name")
    check(not os.path.exists(ci), "custom suffix ini: intermediate should be deleted")
    # Case-insensitive matching and nested suffix (e.g. _dxo_MYTEMP).
    ci = os.path.join(custom, "SHOT_0002_dxo_MYTEMP.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), ci)
    rc, out, err = run([ci], exe=os.path.join(custom, "pljpegli.exe"))
    check(rc == 0 and os.path.exists(os.path.join(custom, "SHOT_0002_jpegli.jpg")),
          "custom suffix ini: case-insensitive / nested")
    check(not os.path.exists(ci), "custom suffix ini: nested intermediate deleted")
    # The ini list replaces the defaults: _openWith alone is no longer special.
    ci = os.path.join(custom, "SHOT_0003_openWith.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), ci)
    rc, out, err = run(["--keep-temp", ci], exe=os.path.join(custom, "pljpegli.exe"))
    check(rc == 0 and os.path.exists(os.path.join(custom, "SHOT_0003_openWith_jpegli.jpg")),
          "ini temp_suffixes should replace defaults")
    # CLI --temp-suffix adds an arbitrary suffix.
    cli_dir = os.path.join(WORK, "cli_suffix")
    os.makedirs(cli_dir)
    ci = os.path.join(cli_dir, "FRAME_0001_XYZ.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), ci)
    rc, out, err = run(["--temp-suffix", "_XYZ", ci])
    check(rc == 0 and os.path.exists(os.path.join(cli_dir, "FRAME_0001_jpegli.jpg")),
          "CLI --temp-suffix: output name")
    check(not os.path.exists(ci), "CLI --temp-suffix: intermediate deleted")
    # CLI --temp-suffix combined with the ini list.
    ci = os.path.join(custom, "SHOT_0004_XYZ.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), ci)
    rc, out, err = run(["--temp-suffix", "_XYZ", ci], exe=os.path.join(custom, "pljpegli.exe"))
    check(rc == 0 and os.path.exists(os.path.join(custom, "SHOT_0004_jpegli.jpg")),
          "ini + CLI --temp-suffix: output name")
    check(not os.path.exists(ci), "ini + CLI --temp-suffix: intermediate deleted")

    # --- Multiple inputs & error handling ----------------------------------
    multi = os.path.join(WORK, "multi")
    os.makedirs(multi)
    rc, out, err = run(["-o", multi, "--suffix", "", os.path.join(DATA, "photo_srgb_8.tif"),
                        os.path.join(DATA, "photo_srgb_16.png"), os.path.join(DATA, "photo_srgb.jpg")])
    check(rc == 0, f"multi exit {rc} {err}")
    check(len(os.listdir(multi)) == 3, f"multi outputs {os.listdir(multi)}")

    rc, out, err = run([os.path.join(WORK, "does_not_exist.tif")])
    check(rc == 1 and "file not found" in err, f"missing file: rc={rc} err={err!r}")

    bad = os.path.join(WORK, "fake.dng")
    with open(bad, "wb") as f:
        f.write(b"not an image at all")
    rc, out, err = run([bad])
    check(rc == 1 and "cannot decode image" in err, f"unsupported file: rc={rc} err={err!r}")

    rc, out, err = run(["--chroma", "411", src])
    check(rc == 2 and "invalid chroma" in err, f"invalid option: rc={rc} err={err!r}")

    # --- Suffix validation -------------------------------------------------
    rc, out, err = run(["--suffix", "..\\evil", src])
    check(rc == 2 and "invalid suffix" in err, f"invalid CLI suffix: rc={rc} err={err!r}")
    rc, out, err = run(["--suffix", "a/b", src])
    check(rc == 2 and "invalid suffix" in err, f"invalid CLI suffix (slash): rc={rc} err={err!r}")

    badini = os.path.join(WORK, "badini")
    os.makedirs(badini)
    shutil.copyfile(EXE, os.path.join(badini, "pljpegli.exe"))
    with open(os.path.join(badini, "pljpegli.ini"), "w", encoding="utf-8") as f:
        f.write("suffix=sub/dir\nlog=false\n")
    bi = os.path.join(badini, "photo_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), bi)
    rc, out, err = run([bi], exe=os.path.join(badini, "pljpegli.exe"))
    check(rc == 0, f"invalid ini suffix: exit {rc} {err}")
    check("invalid suffix" in out, "invalid ini suffix should produce a warning")
    check(os.path.exists(os.path.join(badini, "photo_jpegli.jpg")),
          "invalid ini suffix should fall back to the default suffix")
    check(not os.path.exists(os.path.join(badini, "sub")),
          "invalid ini suffix must not create subdirectories")

    # --- Robustness against malformed / oversized metadata -----------------
    # (a) PNG with an oversized eXIf chunk: decode must still succeed and the
    #     EXIF must be skipped.
    big = os.path.join(WORK, "big_exif.png")
    w, h = 32, 32
    raw = b"".join(b"\x00" + b"\x80" * (w * 3) for _ in range(h))

    def png_chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    png = b"\x89PNG\r\n\x1a\n"
    png += png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += png_chunk(b"eXIf", b"II*\x00" + b"\x00" * 70000)
    png += png_chunk(b"IDAT", zlib.compress(raw))
    png += png_chunk(b"IEND", b"")
    with open(big, "wb") as f:
        f.write(png)
    rc, out, err = run(["-o", WORK, "--suffix", "_big", big])
    check(rc == 0 and os.path.exists(os.path.join(WORK, "big_exif_big.jpg")),
          f"oversized PNG eXIf: exit {rc} {err}")
    if os.path.exists(os.path.join(WORK, "big_exif_big.jpg")):
        with Image.open(os.path.join(WORK, "big_exif_big.jpg")) as im:
            check(not im.info.get("exif"), "oversized eXIf should be skipped")

    # (b) TIFF with a broken ExifIFD pointer: pixels must still be decoded.
    broken = os.path.join(WORK, "broken_exif.tif")
    with open(os.path.join(DATA, "photo_srgb_16.tif"), "rb") as f:
        tif = bytearray(f.read())
    bo = "<" if tif[:2] == b"II" else ">"
    ifd0 = struct.unpack_from(bo + "I", tif, 4)[0]
    n = struct.unpack_from(bo + "H", tif, ifd0)[0]
    patched = False
    for i in range(n):
        e = ifd0 + 2 + 12 * i
        if struct.unpack_from(bo + "H", tif, e)[0] == 34665:
            struct.pack_into(bo + "I", tif, e + 8, 0xFFFFFF00)
            patched = True
    with open(broken, "wb") as f:
        f.write(tif)
    rc, out, err = run(["-o", WORK, "--suffix", "_broken", broken])
    check(patched and rc == 0 and os.path.exists(os.path.join(WORK, "broken_exif_broken.jpg")),
          f"broken TIFF ExifIFD pointer should not block decoding: rc={rc} err={err!r}")

    # --- 16-bit input really uses 16-bit precision --------------------------
    prec = os.path.join(WORK, "precision")
    os.makedirs(prec)
    h, w = 800, 1200
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    r = (xx / (w - 1) * 65535).round().astype(np.uint16)
    g = (yy / (h - 1) * 65535).round().astype(np.uint16)
    b = ((xx + yy) / (w + h - 2) * 65535).round().astype(np.uint16)
    rgb16 = np.dstack([r, g, b])
    rgb8 = (rgb16 >> 8).astype(np.uint8)
    tifffile.imwrite(os.path.join(prec, "grad16.tif"), rgb16, photometric="rgb")
    tifffile.imwrite(os.path.join(prec, "grad8.tif"), rgb8, photometric="rgb")
    for name in ("grad16.tif", "grad8.tif"):
        rc, _, err = run(["-o", prec, "--suffix", "", "-d", "0.3", "--chroma", "444",
                          "--no-exif", os.path.join(prec, name)])
        check(rc == 0, f"precision {name}: rc={rc} {err}")
    with Image.open(os.path.join(prec, "grad16.jpg")) as im:
        a16 = np.asarray(im).astype(np.float64)
    with Image.open(os.path.join(prec, "grad8.jpg")) as im:
        a8 = np.asarray(im).astype(np.float64)
    ideal = rgb16.astype(np.float64) / 257.0
    mae16 = float(np.abs(a16 - ideal).mean())
    mae8 = float(np.abs(a8 - ideal).mean())
    check(mae16 < mae8 and not np.array_equal(a16, a8),
          f"16-bit path should beat 8-bit on a 16-bit gradient (mae16={mae16:.3f}, mae8={mae8:.3f})")
    print(f"ok  16-bit precision: MAE 16-bit={mae16:.3f} vs 8-bit={mae8:.3f}")

    # --- Log file ----------------------------------------------------------
    logp = os.path.join(os.environ.get("LOCALAPPDATA", ""), "pljpegli", "pljpegli.log")
    check(os.path.exists(logp), f"log file missing: {logp}")
    if os.path.exists(logp):
        with open(logp, encoding="utf-8", errors="replace") as f:
            txt = f.read()
        check("photo_srgb_16.tif" in txt, "log should contain processed files")

    print(f"\n{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
