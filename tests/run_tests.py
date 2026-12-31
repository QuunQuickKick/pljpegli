# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
"""End-to-end tests for pljpegli.exe (run with the project venv).

    .venv\\Scripts\\python.exe tests\\run_tests.py
"""
from __future__ import annotations

import ctypes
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

import make_testdata

XMP = make_testdata.synthetic_xmp()


def xmp_of_size(n):
    head = b'<x:xmpmeta xmlns:x="adobe:ns:meta/">'
    tail = b"</x:xmpmeta>"
    return head + b" " * (n - len(head) - len(tail)) + tail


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


def check_tiff_metadata(ex, label):
    """Checks tags that the direct TIFF EXIF extraction must preserve."""
    check(ex.get(271) == "TestMake", f"{label}: Make missing")
    ifd = ex.get_ifd(0x8769)

    def tag(t, default=None):
        v = ex.get(t)
        return ifd.get(t, default) if v is None else v

    check(tag(18246) == 0, f"{label}: RatingPercent not preserved")
    check(tag(18249) == 4, f"{label}: Rating not preserved")
    check(tag(65000) == make_testdata.RICH_UNKNOWN_TAG,
          f"{label}: unknown IFD0 tag not preserved")
    check(ifd.get(42036) == "Test Lens 50mm f/1.8",
          f"{label}: LensModel not preserved")
    check(ifd.get(37510) == make_testdata.RICH_USER_COMMENT,
          f"{label}: UserComment not preserved")
    check(ifd.get(37500) == make_testdata.RICH_MAKER_NOTE,
          f"{label}: MakerNote not preserved byte-for-byte")
    gps = ex.get_ifd(0x8825)
    check(gps.get(18) == "WGS-84", f"{label}: GPSMapDatum not preserved")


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


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def jpeg_segments(path):
    """Returns [(marker, payload_bytes), ...] for JPEG marker segments."""
    data = read_bytes(path)
    segs = []
    if len(data) < 4 or data[0] != 0xFF or data[1] != 0xD8:
        return segs
    pos = 2
    while pos + 4 <= len(data):
        if data[pos] != 0xFF:
            pos += 1
            continue
        while pos < len(data) and data[pos] == 0xFF:
            pos += 1
        if pos >= len(data):
            break
        marker = data[pos]
        pos += 1
        if marker in (0x00, 0x01, 0xD8) or 0xD0 <= marker <= 0xD7:
            continue
        if marker in (0xD9, 0xDA):
            break
        if pos + 2 > len(data):
            break
        length = (data[pos] << 8) | data[pos + 1]
        if length < 2 or pos + length > len(data):
            break
        segs.append((marker, data[pos + 2:pos + length]))
        pos += length
    return segs


def jpeg_xmp(path):
    prefix = b"http://ns.adobe.com/xap/1.0/\x00"
    for marker, payload in jpeg_segments(path):
        if marker == 0xE1 and payload.startswith(prefix):
            return payload[len(prefix):]
    return b""


def jpeg_app1_order(path):
    """Returns 'xmp', 'exif' entries in the order the APP1 segments appear."""
    order = []
    for marker, payload in jpeg_segments(path):
        if marker != 0xE1:
            continue
        if payload.startswith(b"http://ns.adobe.com/xap/1.0/\x00"):
            order.append("xmp")
        elif payload.startswith(b"http://ns.adobe.com/xmp/extension/\x00"):
            order.append("xmp_ext")
        elif payload.startswith(b"Exif\x00\x00"):
            order.append("exif")
    return order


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

    # --- Version reporting -------------------------------------------------
    version_file = os.path.join(ROOT, "VERSION")
    check(os.path.exists(version_file), "VERSION file missing")
    expected_version = (
        read_bytes(version_file).decode("utf-8").strip()
        if os.path.exists(version_file) else ""
    )
    rc, out, err = run(["--version"])
    check(rc == 0 and out.startswith(f"pljpegli {expected_version} "),
          f"--version should report pljpegli {expected_version}: {out!r}")
    rc, out, err = run(["--help"])
    check(rc == 0 and "--no-progress" in out,
          f"--help should document --no-progress: {out!r}")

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
        # Pixel-only input formats: no EXIF/XMP/ICC metadata.
        ("photo_srgb_8.bmp", "RGB", "", False),
        ("photo_srgb_8.gif", "RGB", "", False),
    ]
    pixel_only = ("photo_srgb_8.bmp", "photo_srgb_8.gif")
    for name, mode, icc_sub, want_exif in cases:
        src = os.path.join(DATA, name)
        stem = os.path.splitext(name)[0]
        rc, out, err = run(["-o", outdir, "--suffix", "_t", src])
        dst = os.path.join(outdir, stem + "_t.jpg")
        check(rc == 0, f"{name}: exit code {rc}, stderr={err!r}")
        if not os.path.exists(dst):
            check(False, f"{name}: output {dst} missing")
            continue
        want_xmp = name != "photo_rgba_8.png" and name not in pixel_only
        with Image.open(dst) as im, Image.open(src) as s:
            check(im.size == s.size, f"{name}: size {im.size} != {s.size}")
            check(im.mode == mode, f"{name}: mode {im.mode} != {mode}")
            icc = im.info.get("icc_profile") or b""
            desc = profile_desc(icc)
            check(icc_sub in desc, f"{name}: ICC {desc!r} lacks {icc_sub!r}")
            exif = im.info.get("exif") or b""
            check(bool(exif) == want_exif, f"{name}: exif presence {bool(exif)} != {want_exif}")
            xmp = jpeg_xmp(dst)
            check(xmp == (XMP if want_xmp else b""),
                  f"{name}: XMP mismatch ({len(xmp)} bytes, expected "
                  f"{len(XMP) if want_xmp else 0})")
            check(("XMP yes" if want_xmp else "XMP no") in out,
                  f"{name}: progress XMP flag incorrect: {out!r}")
            if name == "photo_srgb_16.tif":
                order = jpeg_app1_order(dst)
                check(order[:2] == ["xmp", "exif"],
                      f"APP1 marker order should be XMP then EXIF: {order}")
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
                    check_tiff_metadata(ex, name)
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

    # Existing output held open by another process (no delete sharing):
    # overwrite retries briefly, then saves under the next -1, -2 ... name.
    lock_dir = os.path.join(WORK, "locked")
    os.makedirs(lock_dir)
    rc, _, err = run(["-o", lock_dir, "--suffix", "_lk", src])
    check(rc == 0, f"locked setup: rc={rc} {err}")
    locked_out = os.path.join(lock_dir, "photo_srgb_8_lk.jpg")
    check(os.path.exists(locked_out), "locked setup output missing")
    if os.path.exists(locked_out):
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.CreateFileW.restype = ctypes.c_void_p
        k32.CreateFileW.argtypes = [
            ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
            ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
        k32.CloseHandle.argtypes = [ctypes.c_void_p]
        lock = k32.CreateFileW(locked_out, 0x80000000, 0x1, None, 3, 0, None)
        check(lock not in (None, 0, 0xFFFFFFFFFFFFFFFF), "cannot open lock handle")
        try:
            rc, out, err = run(["-o", lock_dir, "--suffix", "_lk", src])
            check(rc == 0, f"locked overwrite fallback: rc={rc} err={err!r}")
            alt = os.path.join(lock_dir, "photo_srgb_8_lk-1.jpg")
            check(os.path.exists(alt),
                  f"locked overwrite should write -1 name: {os.listdir(lock_dir)}")
            check("could not be replaced" in out,
                  f"locked overwrite note missing: {out!r}")
            check(os.path.exists(locked_out) and
                  os.path.getsize(locked_out) > 0,
                  "locked existing output must be left untouched")
            check("->_lk-1.jpg" in out or "_lk-1.jpg" in out,
                  f"progress should show the fallback name: {out!r}")
            # A second run while the original is still locked must not
            # overwrite -1; it moves on to -2.
            rc, out2, err2 = run(["-o", lock_dir, "--suffix", "_lk", src])
            check(rc == 0, f"second locked fallback: rc={rc} err={err2!r}")
            alt2 = os.path.join(lock_dir, "photo_srgb_8_lk-2.jpg")
            check(os.path.exists(alt2) and os.path.exists(alt),
                  f"second locked fallback should write -2: {os.listdir(lock_dir)}")
            check("->_lk-2.jpg" in out2 or "_lk-2.jpg" in out2,
                  f"second note should show -2: {out2!r}")
        finally:
            k32.CloseHandle(lock)

    # A read-only existing output also falls back to a unique name and is
    # left untouched.
    ro_dir = os.path.join(WORK, "readonly")
    os.makedirs(ro_dir)
    rc, _, err = run(["-o", ro_dir, "--suffix", "_ro", src])
    check(rc == 0, f"readonly setup: rc={rc} {err}")
    ro_base = os.path.join(ro_dir, "photo_srgb_8_ro.jpg")
    check(os.path.exists(ro_base), "readonly setup output missing")
    if os.path.exists(ro_base):
        before = read_bytes(ro_base)
        os.chmod(ro_base, 0o444)
        try:
            rc, out, err = run(["-o", ro_dir, "--suffix", "_ro", src])
            check(rc == 0, f"readonly overwrite fallback: rc={rc} err={err!r}")
            check(os.path.exists(os.path.join(ro_dir, "photo_srgb_8_ro-1.jpg")),
                  f"readonly fallback should write -1: {os.listdir(ro_dir)}")
            check(read_bytes(ro_base) == before,
                  "readonly existing output must be left untouched")
            check("could not be replaced" in out,
                  f"readonly note missing: {out!r}")
        finally:
            os.chmod(ro_base, 0o666)

    # --- Options ------------------------------------------------------------
    opt = os.path.join(WORK, "opt")
    os.makedirs(opt)
    rc, out, err = run(["-o", opt, "--suffix", "", "-q", "85", "--chroma", "420",
                        "-p", "0", "--no-exif", "--no-icc", "--no-xmp", src])
    check(rc == 0, f"options: exit {rc} {err}")
    p_opt = os.path.join(opt, "photo_srgb_8.jpg")
    with Image.open(p_opt) as im:
        check(chroma_of(im) == "420", f"chroma option: {chroma_of(im)}")
        check(im.info.get("progressive") is None or im.info.get("progressive") == 0,
              "progressive 0 should be sequential")
        check(not im.info.get("icc_profile"), "--no-icc should drop ICC")
        check(not im.info.get("exif"), "--no-exif should drop EXIF")
        check(jpeg_xmp(p_opt) == b"", "--no-xmp should drop XMP")
    check("EXIF no" in out and "XMP no" in out and "ICC no" in out,
          f"progress should report metadata skipped: {out!r}")
    # --no-xmp alone keeps ICC and EXIF.
    rc, out, err = run(["-o", opt, "--suffix", "_nx", "--no-xmp", src])
    p_nx = os.path.join(opt, "photo_srgb_8_nx.jpg")
    check(rc == 0 and os.path.exists(p_nx), f"--no-xmp alone: rc={rc} {err}")
    if os.path.exists(p_nx):
        with Image.open(p_nx) as im:
            check(not jpeg_xmp(p_nx) and (im.info.get("exif") or b"") and
                  (im.info.get("icc_profile") or b""),
                  "--no-xmp should drop only XMP")
        check("XMP no" in out, f"--no-xmp should be reflected in log: {out!r}")
    rc, out, err = run(["-o", opt, "--suffix", "_d", "-d", "0.5", src])
    check(rc == 0 and os.path.getsize(os.path.join(opt, "photo_srgb_8_d.jpg")) >
          os.path.getsize(p_opt), "distance 0.5 larger than q85")

    # --- Config file next to the exe ---------------------------------------
    exetest = os.path.join(WORK, "exetest")
    os.makedirs(exetest)
    shutil.copyfile(EXE, os.path.join(exetest, "pljpegli.exe"))
    with open(os.path.join(exetest, "pljpegli.ini"), "w", encoding="utf-8") as f:
        f.write(
            "quality=80\nchroma=420\nprogressive=1\nsuffix=_cfg\noutdir=cfgout\n"
            "overwrite=true\ndelete_temp=false\nkeep_exif=false\nkeep_xmp=false\n"
            "log=false\nprogress=false\n"
        )
    cfg_in = os.path.join(exetest, "IMG_0010_DxO.tif")
    shutil.copyfile(os.path.join(DATA, "IMG_0001_openWith.tif"), cfg_in)
    rc, out, err = run([cfg_in], exe=os.path.join(exetest, "pljpegli.exe"))
    cfg_out = os.path.join(exetest, "cfgout", "IMG_0010_cfg.jpg")
    check(rc == 0, f"ini run exit {rc} {err}")
    check(os.path.exists(cfg_out), "ini outdir/suffix not applied")
    check(os.path.exists(cfg_in), "ini delete_temp=false not applied")
    check("xmp off" in out, f"ini keep_xmp=false should be reported: {out!r}")
    check("config:" not in out, f"ini progress=false should parse cleanly: {out!r}")
    with Image.open(cfg_out) as im:
        check(chroma_of(im) == "420", f"ini chroma: {chroma_of(im)}")
        check(not im.info.get("exif"), "ini keep_exif=false not applied")
        check(jpeg_xmp(cfg_out) == b"", "ini keep_xmp=false not applied")
        check(bool(im.info.get("icc_profile")), "ini keep_icc default should keep ICC")
    # CLI overrides ini
    rc, out, err = run(["--chroma", "444", "-d", "1.0", cfg_in],
                       exe=os.path.join(exetest, "pljpegli.exe"))
    check(rc == 0, f"ini+cli exit {rc} {err}")
    with Image.open(cfg_out) as im:
        check(chroma_of(im) == "444", f"CLI chroma override failed: {chroma_of(im)}")

    # Shipped default ini parses without warnings.
    shipped = os.path.join(WORK, "shipped")
    os.makedirs(shipped)
    p_shipped = os.path.join(shipped, "photo_srgb_8_ini.jpg")
    rc, out, err = run(["--quiet", "--keep-temp", "-o", shipped, "--suffix", "_ini",
                        "--config", INI, os.path.join(DATA, "photo_srgb_8.tif")])
    check(rc == 0 and os.path.exists(p_shipped), f"shipped ini: rc={rc} {err}")
    check("config:" not in out, f"shipped ini should have no warnings: {out!r}")
    with open(INI, encoding="utf-8") as f:
        ini_text = f.read()
    for needle in ("distance=1.0", "chroma=444", "progressive=2",
                   "keep_exif=true", "keep_icc=true", "keep_xmp=true",
                   "keep_iptc=true", "jobs=0"):
        check(needle in ini_text, f"shipped ini should contain {needle!r}")
    if os.path.exists(p_shipped):
        check(jpeg_xmp(p_shipped) == XMP, "shipped ini default should keep XMP")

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
    check(sorted(os.listdir(multi)) == [
        "photo_srgb.jpg", "photo_srgb_16.jpg", "photo_srgb_8.jpg"
    ], f"multi outputs {os.listdir(multi)}")
    check("\r" not in out.replace("\r\n", "\n"),
          "redirected stdout must not contain progress bar characters")

    # Multiple files with parallel input processing.
    par_seq = os.path.join(WORK, "multi_par_seq")
    par = os.path.join(WORK, "multi_parallel")
    os.makedirs(par_seq)
    os.makedirs(par)
    par_inputs = [os.path.join(DATA, "photo_srgb_8.tif"),
                  os.path.join(DATA, "photo_srgb_16.png"),
                  os.path.join(DATA, "photo_srgb.jpg")]
    rc, _, err = run(["--jobs", "1", "-o", par_seq, "--suffix", ""] + par_inputs)
    check(rc == 0, f"parallel baseline exit {rc} {err}")
    rc, out, err = run(["--jobs", "4", "-o", par, "--suffix", ""] + par_inputs)
    check(rc == 0, f"parallel multi exit {rc} {err}")
    check(sorted(os.listdir(par)) == [
        "photo_srgb.jpg", "photo_srgb_16.jpg", "photo_srgb_8.jpg"
    ], f"parallel multi outputs {os.listdir(par)}")
    for name in ("photo_srgb.jpg", "photo_srgb_16.jpg", "photo_srgb_8.jpg"):
        check(read_bytes(os.path.join(par, name)) ==
              read_bytes(os.path.join(par_seq, name)),
              f"parallel output differs from sequential: {name}")

    # Parallel jobs must still allocate unique names for colliding outputs.
    dupdir = os.path.join(WORK, "multi_parallel_dup")
    os.makedirs(dupdir)
    dup_tif = os.path.join(dupdir, "same_stem.tif")
    dup_png = os.path.join(dupdir, "same_stem.png")
    shutil.copyfile(os.path.join(DATA, "photo_srgb_8.tif"), dup_tif)
    shutil.copyfile(os.path.join(DATA, "photo_srgb_16.png"), dup_png)
    dupe_out = os.path.join(WORK, "multi_parallel_dup_out")
    os.makedirs(dupe_out)
    rc, out, err = run(["--jobs", "4", "-o", dupe_out, "--suffix", "",
                        dup_tif, dup_png])
    check(rc == 0, f"parallel duplicate-name exit {rc} {err}")
    check(sorted(os.listdir(dupe_out)) == [
        "same_stem-1.jpg", "same_stem.jpg"
    ], f"parallel duplicate-name outputs {os.listdir(dupe_out)}")

    # --no-progress is accepted and leaves redirected output unchanged.
    multi_np = os.path.join(WORK, "multi_np")
    os.makedirs(multi_np)
    rc, out, err = run(["-o", multi_np, "--suffix", "_np", "--no-progress",
                        "--no-exif", "--no-icc", "--no-xmp",
                        os.path.join(DATA, "photo_srgb_8.tif"),
                        os.path.join(DATA, "photo_srgb_16.png")])
    check(rc == 0, f"--no-progress multi exit {rc} {err}")
    check(sorted(os.listdir(multi_np)) == [
        "photo_srgb_16_np.jpg", "photo_srgb_8_np.jpg"
    ], f"--no-progress outputs {os.listdir(multi_np)}")
    check("\r" not in out.replace("\r\n", "\n") and "config:" not in out,
          f"--no-progress output should be plain: {out!r}")

    # Detached (no console inherited) multi-file run: the progress-window path
    # used when launched from PhotoLab must not block or break processing.
    det = os.path.join(WORK, "detached")
    os.makedirs(det)
    p_det = subprocess.run(
        [EXE, "-o", det, "--suffix", "_det", "--no-exif", "--no-icc",
         "--no-xmp", os.path.join(DATA, "photo_srgb_8.tif"),
         os.path.join(DATA, "photo_srgb_16.png")],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        creationflags=0x00000008)  # DETACHED_PROCESS
    check(p_det.returncode == 0 and
          sorted(os.listdir(det)) == ["photo_srgb_16_det.jpg", "photo_srgb_8_det.jpg"],
          f"detached multi-file run failed: rc={p_det.returncode} {os.listdir(det)}")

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

    # (c) TIFF with a MakerNote that does not fit the JPEG APP1 budget: only
    #     the MakerNote is dropped, other EXIF tags survive, and a note is
    #     logged.
    big_mn = os.path.join(WORK, "big_makernote.tif")
    _, _, rich_exif = make_testdata.synthetic_source()
    big_ex = Image.Exif()
    big_ex.load(rich_exif)
    big_ex.get_ifd(0x8769)[37500] = (
        b"Nikon\x00\x02\x00\x00\x00" + b"\x55" * 70000)
    tifffile.imwrite(big_mn, np.zeros((48, 64, 3), np.uint8),
                     photometric="rgb", compression=None,
                     extratags=make_testdata.tiff_extratags(XMP))
    make_testdata.inject_exif_into_tiff(big_mn, big_ex.tobytes())
    rc, out, err = run(["-o", WORK, "--suffix", "_bigmn", big_mn])
    p_bigmn = os.path.join(WORK, "big_makernote_bigmn.jpg")
    check(rc == 0 and os.path.exists(p_bigmn),
          f"oversized MakerNote: rc={rc} err={err!r}")
    check("MakerNote was omitted because EXIF exceeds the 65533-byte limit" in out,
          f"oversized MakerNote note missing: {out!r}")
    if os.path.exists(p_bigmn):
        with Image.open(p_bigmn) as im:
            ex = im.getexif()
            ifd = ex.get_ifd(0x8769)
            check(ifd.get(42036) == "Test Lens 50mm f/1.8",
                  "LensModel should survive MakerNote trimming")
            check(ifd.get(37510) == make_testdata.RICH_USER_COMMENT,
                  "UserComment should survive MakerNote trimming")
            check(37500 not in ifd, "oversized MakerNote should be omitted")
            check(ex.get(18249) == 4,
                  "Rating should survive MakerNote trimming")
            check(ex.get_ifd(0x8825).get(18) == "WGS-84",
                  "GPSMapDatum should survive MakerNote trimming")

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

    # --- XMP metadata handling across formats -------------------------------
    xmpdir = os.path.join(WORK, "xmp")
    os.makedirs(xmpdir)

    # (a) PNG with XMP only (no EXIF, no ICC)
    xmp_only_png = os.path.join(xmpdir, "xmp_only.png")
    Image.fromarray(np.zeros((48, 64, 3), np.uint8), "RGB").save(xmp_only_png)
    make_testdata.inject_png_itxt(xmp_only_png, "XML:com.adobe.xmp", XMP)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_only", xmp_only_png])
    p = os.path.join(xmpdir, "xmp_only_only.jpg")
    check(rc == 0 and os.path.exists(p), f"XMP-only PNG: rc={rc} {err}")
    if os.path.exists(p):
        with Image.open(p) as im:
            check(jpeg_xmp(p) == XMP, "XMP-only PNG should carry XMP")
            check(not im.info.get("exif"), "XMP-only PNG should not gain EXIF")
            check(not im.info.get("icc_profile"), "XMP-only PNG should not gain ICC")
        check("XMP yes" in out and "EXIF no" in out, f"XMP-only log: {out!r}")

    # (b) PNG with compressed iTXt XMP: inflated and preserved
    comp_png = os.path.join(xmpdir, "xmp_compressed.png")
    Image.fromarray(np.zeros((48, 64, 3), np.uint8), "RGB").save(comp_png)
    make_testdata.inject_png_itxt(comp_png, "XML:com.adobe.xmp", XMP,
                                  compressed=True)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_comp", comp_png])
    p = os.path.join(xmpdir, "xmp_compressed_comp.jpg")
    check(rc == 0 and os.path.exists(p), f"compressed PNG XMP: rc={rc} {err}")
    if os.path.exists(p):
        check(jpeg_xmp(p) == XMP,
              "compressed PNG XMP should be inflated and preserved")
        check("XMP yes" in out, f"compressed XMP log should be XMP yes: {out!r}")
        check("corrupted" not in out, f"valid compressed XMP warned: {out!r}")
        with Image.open(p) as im:
            check(im.size == (64, 48), "compressed XMP output size")

    # (b2) PNG with a corrupted compressed iTXt XMP: warning, XMP skipped
    bad_comp = os.path.join(xmpdir, "xmp_compressed_bad.png")
    shutil.copyfile(comp_png, bad_comp)
    bd = bytearray(read_bytes(bad_comp))
    ppos = 8
    while ppos + 12 <= len(bd):
        ln = struct.unpack_from(">I", bd, ppos)[0]
        typ = bytes(bd[ppos + 4:ppos + 8])
        if typ == b"iTXt":
            bd[ppos + 8 + ln - 1] ^= 0xFF
            break
        ppos += 12 + ln
    with open(bad_comp, "wb") as f:
        f.write(bd)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_compbad", bad_comp])
    p_bad = os.path.join(xmpdir, "xmp_compressed_bad_compbad.jpg")
    check(rc == 0 and os.path.exists(p_bad),
          f"corrupted compressed PNG XMP: rc={rc} {err}")
    check("compressed PNG text XMP is corrupted; XMP was skipped" in out,
          f"corrupted compressed XMP warning missing: {out!r}")
    if os.path.exists(p_bad):
        check(jpeg_xmp(p_bad) == b"", "corrupted compressed XMP should be skipped")
        check("XMP no" in out,
              f"corrupted compressed XMP log should be XMP no: {out!r}")

    # (c) Large XMP (> 64 KB): pljpegli warns and skips it
    big_xmp = (b'<x:xmpmeta xmlns:x="adobe:ns:meta/">' +
               (b"<!-- padding -->" * 4200) + b"</x:xmpmeta>")
    check(len(big_xmp) > 65504, "test XMP should exceed the JPEG APP1 limit")
    big_png = os.path.join(xmpdir, "xmp_big.png")
    make_testdata.write_png16(big_png, np.zeros((48, 64, 3), np.uint8), b"", b"",
                              big_xmp)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_big", big_png])
    p = os.path.join(xmpdir, "xmp_big_big.jpg")
    check(rc == 0 and os.path.exists(p), f"large XMP: rc={rc} {err}")
    check("XMP data is too large for a JPEG APP1 segment" in out,
          f"large XMP warning missing: {out!r}")
    if os.path.exists(p):
        check(jpeg_xmp(p) == b"", "oversized XMP should be skipped in JPEG output")
        check("XMP no" in out, f"large XMP log should be XMP no: {out!r}")
        with Image.open(p) as im:
            check(im.size == (64, 48), "large XMP output should still be encoded")

    # (c2) XMP size boundary for the JPEG APP1 segment (65,504 accepted,
    # 65,505 skipped)
    for n in (65504, 65505):
        xd = xmp_of_size(n)
        bp = os.path.join(xmpdir, f"xmp_{n}.png")
        make_testdata.write_png16(bp, np.zeros((16, 16, 3), np.uint8), b"", b"", xd)
        rc, out, err = run(["-o", xmpdir, "--suffix", f"_{n}", bp])
        p2 = os.path.join(xmpdir, f"xmp_{n}_{n}.jpg")
        check(rc == 0 and os.path.exists(p2), f"XMP boundary {n}: rc={rc} {err}")
        if os.path.exists(p2):
            if n == 65504:
                check(jpeg_xmp(p2) == xd,
                      "65,504-byte XMP should fit in one APP1 segment")
                check("XMP yes" in out and "too large" not in out,
                      f"65,504-byte XMP should not warn: {out!r}")
            else:
                check(jpeg_xmp(p2) == b"", "65,505-byte XMP should be skipped")
                check("XMP data is too large for a JPEG APP1 segment" in out and
                      "XMP no" in out,
                      f"65,505-byte XMP should warn and log XMP no: {out!r}")

    # (d) JPEG with Extended XMP segments: segments are passed through to
    # the JPEG output byte-for-byte after the main XMP APP1 segment.
    ext_jpg = os.path.join(xmpdir, "xmp_extended.jpg")
    shutil.copyfile(os.path.join(DATA, "photo_srgb.jpg"), ext_jpg)
    ext_ns = b"http://ns.adobe.com/xmp/extension/\x00"
    ext_guid = b"0" * 32
    ext_main = (
        b'<?xpacket begin="\xef\xbb\xbf" id="W5M0MpCehiHzreSzNTczkc9d"?>'
        b'<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF '
        b'xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" '
        b'xmlns:xmpNote="http://ns.adobe.com/xmp/note/">'
        b'<rdf:Description rdf:about="" xmpNote:HasExtendedXMP="' +
        ext_guid + b'"/></rdf:RDF></x:xmpmeta><?xpacket end="w"?>')
    ext_main_payload = b"http://ns.adobe.com/xap/1.0/\x00" + ext_main
    ext_main_seg = (b"\xff\xe1" +
                    struct.pack(">H", len(ext_main_payload) + 2) +
                    ext_main_payload)
    split = len(XMP) // 2
    ext_payload1 = (ext_ns + ext_guid +
                    struct.pack(">II", len(XMP), 0) + XMP[:split])
    ext_payload2 = (ext_ns + ext_guid +
                    struct.pack(">II", len(XMP), split) + XMP[split:])
    ext_seg1 = (b"\xff\xe1" + struct.pack(">H", len(ext_payload1) + 2) +
                ext_payload1)
    ext_seg2 = (b"\xff\xe1" + struct.pack(">H", len(ext_payload2) + 2) +
                ext_payload2)
    jb = read_bytes(ext_jpg)
    with open(ext_jpg, "wb") as f:
        # Put the second chunk before the first: the output must be sorted.
        f.write(jb[:2] + ext_main_seg + ext_seg2 + ext_seg1 + jb[2:])
    rc, out, err = run(["-o", xmpdir, "--suffix", "_ext", ext_jpg])
    p = os.path.join(xmpdir, "xmp_extended_ext.jpg")
    check(rc == 0 and os.path.exists(p), f"Extended XMP JPEG: rc={rc} {err}")
    check("Extended XMP is not supported" not in out,
          f"Extended XMP should be passed through without warning: {out!r}")
    if os.path.exists(p):
        check(jpeg_xmp(p) == ext_main,
              "Extended XMP JPEG should keep the main XMP")
        ext_out = [payload for marker, payload in jpeg_segments(p)
                   if marker == 0xE1 and payload.startswith(ext_ns)]
        check(ext_out == [ext_payload1, ext_payload2],
              "Extended XMP segments should be preserved byte-for-byte and "
              "in offset order")
        order = jpeg_app1_order(p)
        check(order[:3] == ["xmp", "xmp_ext", "xmp_ext"] and
              order[3:] == ["exif"],
              f"Extended XMP markers should follow the main XMP: {order}")
        with Image.open(p) as im:
            check((im.info.get("exif") or b"") != b"",
                  "Extended XMP JPEG should keep EXIF")

    # (d2) XMP exceeding the APP1 limit only because of packet padding:
    # whitespace before <?xpacket end?> is trimmed so the XMP content survives.
    begin = b'<?xpacket begin="\xef\xbb\xbf" id="W5M0MpCehiHzreSzNTczkc9d"?>'
    body = (b'<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF '
            b'xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
            b'<rdf:Description rdf:about="" '
            b'xmlns:dc="http://purl.org/dc/elements/1.1/">'
            b"<dc:title>padded</dc:title></rdf:Description></rdf:RDF>"
            b"</x:xmpmeta>")
    end = b'<?xpacket end="w"?>'
    padded = begin + body + b" " * 66000 + end
    check(len(padded) > 65504, "padded XMP should exceed the APP1 limit")
    pad_len = 65504 - len(begin) - len(body) - len(end)
    expected = begin + body + b" " * pad_len + end
    padded_png = os.path.join(xmpdir, "xmp_padded.png")
    make_testdata.write_png16(padded_png, np.zeros((16, 16, 3), np.uint8),
                              b"", b"", padded)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_padded", padded_png])
    p_pad = os.path.join(xmpdir, "xmp_padded_padded.jpg")
    check(rc == 0 and os.path.exists(p_pad),
          f"padded XMP: rc={rc} {err}")
    check("XMP padding was trimmed to fit the JPEG APP1 segment" in out,
          f"padded XMP note missing: {out!r}")
    if os.path.exists(p_pad):
        check(jpeg_xmp(p_pad) == expected,
              "padded XMP should keep its content and only trim padding")
        check("XMP yes" in out and "too large" not in out,
              f"padded XMP should be embedded: {out!r}")

    # (d3) IPTC metadata (Photoshop APP13 / TIFF tag 33723)
    def app13_segment(payload):
        return b"\xff\xed" + struct.pack(">H", len(payload) + 2) + payload

    iptc_data = (b"\x1c\x02\x05\x00\x05Title" +
                 b"\x1c\x02\x78\x00\x07Caption")
    iptc_irb = (b"Photoshop 3.0\x00" + b"8BIM" + b"\x04\x04" + b"\x00\x00" +
                struct.pack(">I", len(iptc_data)) + iptc_data +
                (b"\x00" if len(iptc_data) % 2 else b""))
    iptc_jpg = os.path.join(xmpdir, "iptc_src.jpg")
    raw_jpg = read_bytes(os.path.join(DATA, "photo_srgb.jpg"))
    with open(iptc_jpg, "wb") as f:
        f.write(raw_jpg[:2] + app13_segment(iptc_irb) + raw_jpg[2:])
    rc, out, err = run(["-o", xmpdir, "--suffix", "_iptc", iptc_jpg])
    p_iptc = os.path.join(xmpdir, "iptc_src_iptc.jpg")
    check(rc == 0 and os.path.exists(p_iptc),
          f"IPTC JPEG: rc={rc} {err}")
    check("iptc on" in out and "IPTC yes" in out,
          f"IPTC should be reported as on: {out!r}")
    if os.path.exists(p_iptc):
        app13 = [pl for marker, pl in jpeg_segments(p_iptc) if marker == 0xED]
        check(app13 == [iptc_irb],
              "IPTC APP13 payload should be preserved through Photoshop IRB")
        check(jpeg_xmp(p_iptc) == XMP,
              "IPTC output should also keep the main XMP")
        with Image.open(p_iptc) as im:
            check(im.size == (1800, 1200), "IPTC output size")

    rc, out, err = run(["-o", xmpdir, "--suffix", "_noiptc", "--no-iptc",
                        iptc_jpg])
    p_noiptc = os.path.join(xmpdir, "iptc_src_noiptc.jpg")
    check(rc == 0 and os.path.exists(p_noiptc),
          f"--no-iptc: rc={rc} {err}")
    check("iptc off" in out and "IPTC no" in out,
          f"--no-iptc should be reported: {out!r}")
    if os.path.exists(p_noiptc):
        check(not [pl for marker, pl in jpeg_segments(p_noiptc)
                   if marker == 0xED],
              "--no-iptc should drop the APP13 segment")

    cfg_iptc = os.path.join(xmpdir, "iptc_off.ini")
    with open(cfg_iptc, "w", encoding="utf-8") as f:
        f.write("keep_iptc=false\n")
    rc, out, err = run(["--config", cfg_iptc, "-o", xmpdir,
                        "--suffix", "_iniptc", iptc_jpg])
    p_iniptc = os.path.join(xmpdir, "iptc_src_iniptc.jpg")
    check(rc == 0 and os.path.exists(p_iniptc),
          f"ini keep_iptc=false: rc={rc} {err}")
    check("IPTC no" in out, f"ini keep_iptc=false not applied: {out!r}")
    if os.path.exists(p_iniptc):
        check(not [pl for marker, pl in jpeg_segments(p_iniptc)
                   if marker == 0xED],
              "ini keep_iptc=false should drop the APP13 segment")

    iptc_tif = os.path.join(xmpdir, "iptc.tif")
    tifffile.imwrite(iptc_tif, np.zeros((48, 64, 3), np.uint8),
                     photometric="rgb",
                     extratags=[(33723, "B", len(iptc_data), iptc_data, True)])
    rc, out, err = run(["-o", xmpdir, "--suffix", "_iptc", iptc_tif])
    p_tif = os.path.join(xmpdir, "iptc_iptc.jpg")
    check(rc == 0 and os.path.exists(p_tif),
          f"IPTC TIFF tag 33723: rc={rc} {err}")
    if os.path.exists(p_tif):
        app13 = [pl for marker, pl in jpeg_segments(p_tif) if marker == 0xED]
        check(app13 == [iptc_irb],
              "TIFF tag 33723 should be copied into a JPEG APP13 IRB")

    iptc_png = os.path.join(xmpdir, "iptc_raw.png")
    Image.fromarray(np.zeros((24, 32, 3), np.uint8), "RGB").save(iptc_png)
    profile_text = ("\niptc\n%8d\n%s\n" %
                    (len(iptc_data), iptc_data.hex())).encode("ascii")
    make_testdata.inject_png_itxt(iptc_png, "Raw profile type iptc",
                                  profile_text, compressed=True)
    rc, out, err = run(["-o", xmpdir, "--suffix", "_iptc", iptc_png])
    p_png = os.path.join(xmpdir, "iptc_raw_iptc.jpg")
    check(rc == 0 and os.path.exists(p_png),
          f"PNG raw profile IPTC: rc={rc} {err}")
    if os.path.exists(p_png):
        app13 = [pl for marker, pl in jpeg_segments(p_png) if marker == 0xED]
        check(app13 == [iptc_irb],
              "PNG raw profile IPTC should be copied into a JPEG APP13 IRB")

    # (e) Big-endian TIFF with tag 700 XMP
    be_tif = os.path.join(xmpdir, "xmp_be.tif")
    be_rgb = np.zeros((32, 48, 3), dtype=np.uint8)
    be_rgb[..., 0] = 200
    tifffile.imwrite(be_tif, be_rgb, photometric="rgb", byteorder=">",
                     extratags=[(700, "B", len(XMP), XMP, True)])
    rc, out, err = run(["-o", xmpdir, "--suffix", "_be", be_tif])
    p = os.path.join(xmpdir, "xmp_be_be.jpg")
    check(rc == 0 and os.path.exists(p), f"big-endian TIFF XMP: rc={rc} {err}")
    if os.path.exists(p):
        check(jpeg_xmp(p) == XMP,
              f"big-endian TIFF XMP mismatch ({len(jpeg_xmp(p))} bytes)")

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
