# jpegli-tools — unofficial Windows x64 build

このフォルダは、Google の [jpegli](https://github.com/google/jpegli) 本家ツール
（`cjpegli.exe` / `djpegli.exe`）を Windows x64 向けにビルドした **非公式ビルド** です。

> **UNOFFICIAL BUILD**
> 本ビルドは Google LLC とは無関係の非公式ビルドであり、提携・承認・スポンサー関係はありません。
> `jpegli` / `Google` は Google LLC の商標またはプロジェクトです。
> 上流ソースは無改造でビルドしています。

## 上流の情報

- 上流プロジェクト: `google/jpegli`
- 正確な上流バージョン・コミット・日付・ソース URL は同梱の `VERSION.txt` を参照してください（`VERSION.txt` はビルド時にサブモジュールの状態から自動生成されます）。

## 同梱物

| ファイル | 内容 |
|---|---|
| `cjpegli.exe` | 本家 jpegli エンコーダ。入力: PPM/PNM/PFM/PAM/PGX/PNG/APNG/JPEG |
| `djpegli.exe` | 本家 jpegli デコーダ。出力: PNG/PPM/PFM/PGX/JPEG（`--bitdepth=16` で 16bit 出力も可） |
| `VERSION.txt` | 上流コミット・バージョン・日付・非公式表記 |
| `LICENSE` | この README などを含む pljpegli プロジェクトの BSD-3-Clause ライセンス |
| `THIRD_PARTY_NOTICES.md` | 依存ライブラリのライセンス一覧・著作権表示 |
| `licenses\` | 依存ライブラリのライセンス全文（11 ファイル） |

## 使い方

```powershell
# PNG を JPEG にエンコード（4:2:0、quality 90）
.\cjpegli.exe input.png output.jpg -q 90 --chroma_subsampling 420

# JPEG を JPEG に再エンコード（distance 1.0、4:4:4）
.\cjpegli.exe input.jpg output.jpg -d 1.0 --chroma_subsampling 444

# JPEG を 16bit PNG にデコード
.\djpegli.exe input.jpg output.png --bitdepth=16

# ヘルプ
.\cjpegli.exe -h
.\djpegli.exe -h
```

- PhotoLab 9 の「アプリケーションへエクスポート」と連携する場合は、別途配布しているメイン zip の `pljpegli.exe` を使用してください（`cjpegli.exe` は TIFF を読めないため）。
- より詳しい使い方は、pljpegli リポジトリの `docs\usage.md` を参照してください。

## ライセンス

- jpegli は BSD-3-Clause（Copyright (c) the JPEG XL Project Authors）、追加の特許許諾として `PATENTS` が適用されます。
- 依存ライブラリ（highway, lcms2, sjpeg, libpng, zlib, libjpeg-turbo, apngdis）のライセンスは `licenses\` と `THIRD_PARTY_NOTICES.md` を参照してください。
- 本ソフトウェアは Independent JPEG Group の成果物の一部に基づいています（"This software is based in part on the work of the Independent JPEG Group."）。
- 再配布する場合は `licenses\`・`THIRD_PARTY_NOTICES.md`・本ファイルを同梱してください。
