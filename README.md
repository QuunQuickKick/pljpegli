# pljpegli — jpegli for Windows + DxO PhotoLab 9 連携（非公式）

Google の [jpegli](https://github.com/google/jpegli)（libjpeg より高圧縮・高画質な JPEG エンコーダ/デコーダ）を Windows x64 向けにビルドし、DxO PhotoLab 9 の「アプリケーションへエクスポート（Export to application）」からそのまま使えるようにしたツールです。

> **非公式プロジェクトについて**
> 本プロジェクトは Google や DxO Labs とは無関係の非公式ツールであり、提携・承認・スポンサー関係はありません。
> DxO および PhotoLab は DxO Labs の商標、Google および jpegli は Google LLC の商標またはプロジェクトです。

## 配布物（`dist\` / GitHub Releases）

| ファイル | 内容 |
|---|---|
| `pljpegli.exe` | **PhotoLab 連携用フロントエンド**。TIFF(8/16bit)・PNG(8/16bit)・JPEG・BMP・GIF を Windows 標準の WIC で読み、libjpegli で JPEG にエンコード。ICC プロファイルと EXIF を保持。PhotoLab の中間ファイル（`_DxO` / `_openWith`）を自動処理。 |
| `cjpegli.exe` | 本家 jpegli エンコーダ。入力: PPM/PNM/PFM/PAM/PGX/**PNG/APNG/JPEG**。 |
| `djpegli.exe` | 本家 jpegli デコーダ。出力: PNG/PPM/PFM/PGX/JPEG（`--bitdepth=16` で 16bit 出力も可）。 |
| `pljpegli.ini` | `pljpegli.exe` の設定ファイル（exe と同じフォルダに置いて使用）。 |
| `licenses\` | jpegli（`jpegli-LICENSE` / `jpegli-PATENTS`）と依存ライブラリのライセンス全文（`skcms-LICENSE` を含む 11 ファイル）。 |
| `README.md` / `LICENSE` / `THIRD_PARTY_NOTICES.md` | このファイル、本プロジェクトの BSD-3-Clause ライセンス、依存ライブラリのライセンス一覧。 |

- すべて x64・静的リンク（`/MT`）。`cjpegli.exe` / `djpegli.exe` は `KERNEL32.dll` のみ、`pljpegli.exe` は Windows 標準のシステム DLL（`KERNEL32` / `ole32` / `SHELL32` / `USER32`）のみに依存し、**VC++ ランタイムのインストールは不要**です。
- 対象 OS: Windows 10 / 11 x64。
- ビルド元: jpegli `c7d342c2`（2026-11-18、v0.12.0）。
- 依存: highway / lcms2 / sjpeg / libpng / zlib はサブモジュールから静的リンク。JPEG 入力用に libjpeg-turbo 2.1.5.1 を静的ビルドして同梱（SIMD 無効）。
- ビルド時に MSVC の `/d1trimfile` でソースパスをトリムしており、バイナリにビルド環境の絶対パスは含まれません。
- GitHub Releases から zip をダウンロードするか、下記「ビルド方法」で `build.ps1` を実行して `dist\` を生成してください。

## なぜ `pljpegli.exe` が必要か

- 本家 `cjpegli.exe` は **TIFF を読めません**（PNG/JPEG/PNM 等のみ）。
- DxO PhotoLab の「アプリケーションへエクスポート」は、編集結果を中間ファイル（**TIFF 8/16bit**、JPEG、DNG など）として元画像の隣に書き出し、そのパスを引用符付きで外部アプリに渡します。PhotoLab 9 では中間ファイル名は **`元名_DxO.tif`** です（一部のバージョン・経路では `元名_openWith.tif`）。
- 画質を最優先するなら PhotoLab からは **16bit TIFF** を渡すのが最適ですが、`cjpegli.exe` では読めないため、WIC でデコードして libjpegli に直接渡す `pljpegli.exe` を用意しました。
  - 16bit 入力は 16bit のまま jpegli に渡します（8bit に丸めません）。
  - ICC プロファイルは色変換せずそのまま JPEG に埋め込みます（sRGB / Adobe RGB / Display P3 / ProPhoto など何でも可）。
  - EXIF（カメラ・レンズ・露出・撮影日時・著作権など）を保持します。
  - PhotoLab が渡す `"パス"` 形式の引数（スペースや日本語を含むパス、複数ファイル）に対応します。

## DxO PhotoLab 9 での設定手順

1. Releases の zip を展開するか `build.ps1` で `dist` フォルダを作成し、任意の場所に置きます（例: `C:\Tools\jpegli\`）。`pljpegli.exe` と `pljpegli.ini` は同じフォルダに置いたままにしてください。
2. PhotoLab 9 を起動します。
3. 画像を選択し、メニュー **「画像」→「エクスポート」→「アプリケーション…」**（英語 UI: **Image → Export to → Application…**）を選びます（右クリック → エクスポート → アプリケーション… でも可）。
4. 「Export to Application」ダイアログで **「参照 / Browse」** をクリックし、`pljpegli.exe` を選択します。
5. エクスポート設定を行います。
   - **形式（Format）: TIFF**
   - **ビット深度: 16 ビット** を推奨（8 ビットでも動作します）
   - **圧縮**: 「なし」「ZIP（Deflate）」「LZW」のいずれも WIC で読めます（PackBits も可）。お好みで。
   - **カラープロファイル**: 埋め込む設定にしてください（sRGB / Adobe RGB / 作業用プロファイルなど。pljpegli は変換せずそのまま保持します）。
   - **メタデータ**: EXIF を含める設定にしてください。
   - 解像度・リサイズ・ウォーターマークなどはお好みで。
6. 「エクスポート」を実行します。
   - PhotoLab が元画像と同じフォルダに `元名_DxO.tif` を作成します。
   - 続けて `pljpegli.exe` が起動し、同じフォルダに `元名_jpegli.jpg` を生成します。
   - 正常終了後、中間ファイル `元名_DxO.tif` は自動削除されます。
   - 例: `NZ6_1222.ARW` → `NZ6_1222_DxO.tif` → **`NZ6_1222_jpegli.jpg`**
7. 出力された JPEG は PhotoLab のカタログにも表示されます。ICC プロファイルと EXIF が入っているので、そのまま閲覧・共有・現像に使えます。

### 注意点

- 形式に **JPEG** を選ぶと「PhotoLab の JPEG 圧縮 → jpegli で再圧縮」となり世代劣化します。**TIFF（できれば 16bit）を渡してください**。PNG を選べる場合も PNG で構いません。
- 形式に **DNG** や「元ファイル（未処理）」を選ぶと、pljpegli は読めずエラーメッセージを表示します（WIC が RAW/DNG を解釈できないため）。TIFF / PNG / JPEG を選んでください。
- 中間ファイルは元画像の隣に作られるため、書き込み権限のあるフォルダで使用してください。
- 出力ファイル名を `元名.jpg` にしたい場合は `pljpegli.ini` の `suffix=` を空にしてください（既存の同名ファイルを上書きする可能性があるので注意）。
- 中間ファイルを残したい場合は `delete_temp=false` にしてください。
- **`delete_temp=true`（既定）は `temp_suffixes` に一致するファイルを削除します。** 通常の写真ファイルでも、名前が `_DxO` / `_openWith`、または ini や `--temp-suffix` で追加した接尾辞で終わっていると中間ファイルとみなされ、エンコード成功後に削除されます。心当たりがある場合は `delete_temp=false` または `--keep-temp` を使用してください。
- 出力先を分けたい場合は `outdir=D:\Export\JPEG` のように指定してください。
- ログ `%LOCALAPPDATA%\pljpegli\pljpegli.log` には処理したファイルのフルパスが記録されます（ローカル専用）。
- アルファチャンネル付きの PNG/TIFF は、アルファを合成せずに破棄して RGB としてエンコードします。
- エラー時、PhotoLab から起動された場合（コンソールなし）はメッセージボックスを表示し、`%LOCALAPPDATA%\pljpegli\pljpegli.log` に記録します。
- このツールは PhotoLab 本体・設定・カタログには一切書き込みません。PhotoLab への登録は上記ダイアログの「参照」で exe を選ぶだけです。

## `pljpegli.ini` 設定項目

`pljpegli.exe` と同じフォルダの `pljpegli.ini` を読み込みます。`#` / `;` で始まる行はコメントです。PhotoLab はオプションなしで exe を起動するため、この ini が設定の本体になります。コマンドライン引数は ini より優先されます。

| キー | 既定値 | 説明 |
|---|---|---|
| `quality` | （未設定） | 画質 1〜100（libjpeg の quality に概ね対応）。`jpegli_quality_to_distance()` で距離に変換。90 は距離 1.0 相当。 |
| `distance` | `1.0` | Butteraugli 距離 0〜25。小さいほど高画質。1.0 = 視覚的にロスレス。`quality` と両方書いた場合は `quality` が優先。 |
| `chroma` | `444` | クロマサブサンプリング: `444`（最高画質・jpegli 既定）/ `440` / `422` / `420`（最小サイズ）。 |
| `progressive` | `2` | プログレッシブ段階 0〜2。0 = ベースライン（sequential）。 |
| `adaptive_quantization` | `true` | 適応量子化。通常は有効のまま。 |
| `keep_exif` | `true` | 元画像の EXIF を JPEG にコピー。 |
| `keep_icc` | `true` | 元画像の ICC プロファイルをそのまま埋め込む。 |
| `outdir` | （空） | 出力先フォルダ。空 = 入力と同じフォルダ。環境変数（`%USERPROFILE%` など）展開可。相対パスは exe のフォルダ基準。存在しないフォルダは自動作成。 |
| `suffix` | `_jpegli` | 出力名に付ける接尾辞。PhotoLab の中間ファイル接尾辞（`temp_suffixes`）は常に除去してから付与。空にすると `元名.jpg`。パス区切り（`\` `/`）やファイル名に使えない文字（`: * ? " < > |`）は指定不可（ini では警告して無視、CLI ではエラー）。 |
| `temp_suffixes` | `_DxO, _openWith` | PhotoLab の中間ファイルと判定する接尾辞（カンマ・セミコロン・空白区切り、大文字小文字区別なし、長いものから照合）。ここに書いた一覧が既定値を置き換える。例: `temp_suffixes=_DxO, _openWith, _NewSuffix`。 |
| `overwrite` | `true` | 既存の出力ファイルを上書きする。`false` なら `-1`, `-2` … と連番を付ける。 |
| `delete_temp` | `true` | `temp_suffixes` に一致する中間ファイルを正常エンコード後に削除する。 |
| `log` | `true` | `%LOCALAPPDATA%\pljpegli\pljpegli.log` に追記（2MB を超えたら `.old` にローテーション）。 |
| `gui_errors` | `true` | コンソールなしで起動されたとき、エラーをメッセージボックスで表示する。 |

### おすすめ設定の目安

- **画質優先（既定）**: `distance=1.0`, `chroma=444`, `progressive=2`
- **写真配布用にサイズを抑えたい**: `distance=1.0`（または `quality=90`）, `chroma=420` → 既定より約 13% 小さい
- **さらに高画質**: `quality=95`, `chroma=444`（または `chroma=420`）

## コマンドラインでの使い方

```powershell
# 既定設定でエンコード（photo.tif -> photo_jpegli.jpg）
.\dist\pljpegli.exe photo.tif

# 出力先と接尾辞を指定、4:2:0、quality 92
.\dist\pljpegli.exe -o D:\Export --suffix "" -q 92 --chroma 420 photo.tif

# PhotoLab 9 の中間ファイルを想定（NZ6_1222_DxO.tif -> NZ6_1222_jpegli.jpg、中間ファイル削除）
.\dist\pljpegli.exe NZ6_1222_DxO.tif

# 旧形式の中間ファイル名（IMG_0001_openWith.tif -> IMG_0001_jpegli.jpg）も同様
.\dist\pljpegli.exe IMG_0001_openWith.tif

# 中間ファイルを残す / EXIF・ICC を入れない / 上書きしない
.\dist\pljpegli.exe --keep-temp --no-exif --no-icc --no-overwrite photo.tif

# ヘルプ・バージョン
.\dist\pljpegli.exe --help
.\dist\pljpegli.exe --version
```

主なオプション: `-q/--quality N`、`-d/--distance D`、`--chroma 444|440|422|420`、`-p/--progressive N`、`--no-adaptive-quantization`、`--no-exif`、`--no-icc`、`-o/--out DIR`、`--suffix STR`、`--temp-suffix STR`（中間ファイル接尾辞を追加、複数指定可）、`--overwrite` / `--no-overwrite`、`--delete-temp` / `--keep-temp`、`--config PATH`、`--quiet`、`--verbose`、`--no-gui`。

### 中間ファイル接尾辞のカスタマイズ（互換性）

PhotoLab が将来別の接尾辞（例: `_NewSuffix`）を使うようになった場合でも、再ビルドせずに `pljpegli.ini` だけで対応できます。

```ini
# 既定値 "_DxO, _openWith" を置き換える（カンマ・セミコロン・空白区切り）
temp_suffixes=_DxO, _openWith, _NewSuffix
```

- 照合は大文字小文字を区別せず、ファイル名（拡張子を除いた部分）の末尾で行います。`_NewSuffix_openWith` のように入れ子になっていても順に除去されます。
- `temp_suffixes` に一致するファイルは中間ファイルとして扱われ、出力名から接尾辞が除かれ、`delete_temp=true` なら正常エンコード後に削除されます。
- コマンドラインから追加する場合は `--temp-suffix _NewSuffix` を使います（ini の一覧に追記されます。複数回指定可）。

本家ツールもそのまま使えます:

```powershell
.\dist\cjpegli.exe input.png output.jpg -q 90 --chroma_subsampling 420
.\dist\cjpegli.exe input.jpg output.jpg -d 1.0 --chroma_subsampling 444
.\dist\djpegli.exe input.jpg output.png --bitdepth=16
```

## 圧縮サイズの目安

8.4MP（3543×2362、sRGB）の写真で計測した参考値です（ICC/EXIF なしの条件で比較）。

| エンコーダ / 設定 | サイズ |
|---|---:|
| **jpegli** `-d 1.0 --chroma 444`（pljpegli 既定） | 2.49 MB |
| **jpegli** `-q 90 --chroma 420`（= `-d 1.0` 4:2:0） | 2.16 MB |
| **jpegli** `-d 2.0 --chroma 420` | 1.37 MB |
| **jpegli** `-d 0.5 --chroma 444` | 3.82 MB |
| **jpegli** `-q 95 --chroma 444` | 3.60 MB |
| **jpegli** `-q 95 --chroma 420` | 3.27 MB |
| libjpeg-turbo `cjpeg -quality 90 -sample 2x2` (4:2:0) | 2.80 MB |
| libjpeg-turbo `cjpeg -quality 95 -sample 2x2` (4:2:0) | 4.01 MB |
| libjpeg-turbo `cjpeg -quality 90 -sample 1x1` (4:4:4) | 3.46 MB |

同程度の主観画質で libjpeg-turbo より 2 割前後小さくなります。8.4MP の 16bit TIFF の処理時間は一般的なデスクトップ CPU で 0.2〜0.3 秒程度です。

## ビルド方法

### 必要なもの

- Windows 10 / 11 x64
- Visual Studio 2022 Build Tools（C++ x64 ツールチェーン、CMake、Ninja 同梱のもの）または Visual Studio 2022
- Git、PowerShell 5.1 以上
- （テストを実行する場合のみ）Python 3

### 手順

```powershell
# リポジトリを取得（jpegli はサブモジュール。build.ps1 が必要なものを初期化します）
git clone <repository-url> pljpegli
cd pljpegli

# テストも実行する場合は Python 仮想環境を用意
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt

# サブモジュール初期化〜ビルド〜dist 作成〜テストまで自動
.\build.ps1

# クリーンビルド
.\build.ps1 -Clean

# テストをスキップしてビルドのみ
.\build.ps1 -SkipTests
```

`build.ps1` は以下を行います。

1. ルートの `jpegli` サブモジュール（未初期化なら）と、その中で必要なサブモジュール（highway / lcms / skcms / libpng / zlib / libjpeg-turbo / sjpeg）を `--depth 1` で初期化（testdata と googletest は未使用のため省略）。
2. libjpeg-turbo を静的ライブラリとして `deps\libjpeg-turbo` にビルド（`/MT`、`WITH_SIMD=OFF`、`ENABLE_SHARED=OFF`）。
3. jpegli を `build\jpegli` で CMake + Ninja 構成し、`cjpegli` / `djpegli` をビルド。
   - `JPEGLI_STATIC=ON`（`/MT`、静的実行ファイル）、`JPEGLI_BUNDLE_LIBPNG=ON`、`BUILD_TESTING=OFF`、Doxygen/Man/JNI/Benchmark/DevTools/Fuzzers/OpenEXR は OFF、`JPEGLI_ENABLE_SJPEG=ON`。
   - `JPEG_LIBRARY` / `JPEG_INCLUDE_DIR` に 2. の libjpeg-turbo を指定（cjpegli の JPEG 入力対応）。
4. `pljpegli\` の `pljpegli.exe` を `build\pljpegli` でビルド（jpegli-static.lib と hwy.lib、WIC をリンク）。
5. `dist\` に実行ファイル・`pljpegli.ini`・`README.md`・`LICENSE`・`THIRD_PARTY_NOTICES.md`・`licenses\`（jpegli-LICENSE / jpegli-PATENTS と依存ライブラリのライセンス全文、`skcms-LICENSE` を含む 11 ファイル）をまとめる。

- 2〜4 の CMake 構成では `pljpegli\trim_paths.cmake` を `CMAKE_PROJECT_INCLUDE` で注入し、MSVC の `/d1trimfile:<リポジトリルート>` を全コンパイルに適用します。これにより `__FILE__` にビルド環境の絶対パスが残りません（リポジトリには特定のユーザー名やパスをハードコードしません）。
- ビルドログは `build\*.log` に出力されます（Git 管理外）。

### テスト

`.venv`（`tests\requirements.txt` のパッケージ入り）がある場合、`build.ps1` は最後に `tests\run_tests.py` を実行します。手動で実行する場合:

```powershell
# 合成テスト画像を tests\data に生成（外部写真は不要）
.\.venv\Scripts\python.exe tests\make_testdata.py

# ローカルの JPEG 写真を画素ソースに使いたい場合（任意）
.\.venv\Scripts\python.exe tests\make_testdata.py --samples C:\path\to\photos

# テスト実行（173 項目）
.\.venv\Scripts\python.exe tests\run_tests.py
```

- `tests\make_testdata.py` は合成画像（1800×1200、sRGB ICC、GPS を含む EXIF、合成の広色域 ICC プロファイル「Test Wide Gamut RGB」）を生成します。DxO のサンプル写真など外部の素材には依存しません。
- 生成される `tests\data\` と `tests\work\` は Git 管理外です（`.gitignore` 済み）。

テスト内容: 16bit/8bit TIFF（無圧縮・LZW・Deflate/ZIP・PackBits）、16bit/8bit PNG、RGBA PNG、JPEG、グレースケール 16bit、合成ワイドガマット ICC、ICC/EXIF 保持（GPS 含む）、EXIF の各値、`_DxO` / `_openWith` / 任意接尾辞（ini の `temp_suffixes`・CLI の `--temp-suffix`）の命名・削除・`--keep-temp`、上書き/連番、`--no-overwrite`、パス別名での自己上書き防止、不正な `suffix` の拒否、壊れた EXIF ポインタ・巨大 eXIf を持つ画像の耐性、各オプション、ini 読み込みと CLI 上書き、複数ファイル、エラー処理、Unicode パス、16bit 精度が 8bit より優れること、ログ出力。

### ディレクトリ構成

```
pljpegli\
├─ .gitignore
├─ LICENSE                    本プロジェクトのライセンス（BSD-3-Clause）
├─ THIRD_PARTY_NOTICES.md     依存ライブラリのライセンス一覧
├─ README.md                  このファイル
├─ build.ps1                  ビルドスクリプト
├─ jpegli\                    google/jpegli（git サブモジュール、commit 固定）
├─ pljpegli\                  pljpegli のソース
│  ├─ CMakeLists.txt
│  ├─ pljpegli.ini
│  ├─ trim_paths.cmake        ビルド時の絶対パス除去
│  └─ src\ (main.cc, win_decode.cc, exif.cc, encode.cc, common.cc ...)
├─ tests\
│  ├─ make_testdata.py        合成テスト画像の生成
│  ├─ run_tests.py            エンドツーエンドテスト
│  └─ requirements.txt        テスト用 Python パッケージ
├─ dist\                      配布用バイナリ（Git 管理外。Releases で配布）
├─ build\ deps\ .venv\        ビルド・テスト生成物（Git 管理外）
└─ tests\data\ tests\work\    生成テストデータ（Git 管理外）
```

## 制限事項・補足

- 保持するメタデータは **ICC プロファイルと EXIF** です。XMP / IPTC はコピーしません（PhotoLab の TIFF に含まれていても出力 JPEG には入りません）。
- pljpegli は XYB モードには対応していません（通常の YCbCr JPEG のみ）。XYB が必要な場合は本家 `cjpegli.exe --xyb` を直接使ってください（ただし XYB を正しく表示できるデコーダは限られます）。
- 色変換は行いません。出力 JPEG の色は PhotoLab のエクスポート設定（埋め込まれる ICC）に依存します。
- JPEG を入力にすると再圧縮になります（非可逆）。PhotoLab からは TIFF または PNG を渡してください。
- libjpeg-turbo は NASM なしでビルドしているため SIMD 無効です。これは `cjpegli.exe` の JPEG **入力デコード**のみに影響し、PNG 入力やエンコード性能には影響しません（`pljpegli.exe` は WIC でデコードします）。
- Windows x64 のみ対応です（ARM64 は未対応）。
- jpegli 本体のソースは無改造です。ビルド時に zlib の CMake が `third_party/zlib/zconf.h` を `zconf.h.included` にリネームしますが、これは zlib 側 CMake の標準動作です。

## トラブルシューティング

- **PhotoLab でエクスポートしても何も起きない / エラーが出る**: `%LOCALAPPDATA%\pljpegli\pljpegli.log` を確認してください。PhotoLab から起動された場合はエラー時にメッセージボックスも表示されます。
- **「cannot decode image」と出る**: エクスポート形式が DNG・RAW・「元ファイル（未処理）」になっていないか確認し、TIFF / PNG / JPEG に変更してください。
- **出力が元画像と同じフォルダに出て困る**: `pljpegli.ini` の `outdir=` に出力先フォルダを指定してください。
- **既存の `_jpegli.jpg` を上書きしたくない**: `overwrite=false` にしてください。
- **中間の `_DxO.tif` を残したい**: `delete_temp=false` にしてください。
- **以前のバージョンで作られた `元名_DxO.tif` が残っている**: 旧版は `_DxO` を中間ファイルと認識していませんでした。新版に差し替えて再エクスポートすると `元名_jpegli.jpg` が作られ、`元名_DxO.tif` は削除されます。旧版が作った `元名_DxO_jpegli.jpg` は不要であれば手動で削除してください。

## ライセンス

- 本プロジェクトのコード（`pljpegli\`、`build.ps1`、`tests\` など）は **BSD-3-Clause** ライセンスです（Copyright (c) 2026 QQK）。全文は [`LICENSE`](LICENSE) を参照してください。
- jpegli は BSD-3-Clause ライセンスです（Copyright (c) the JPEG XL Project Authors、追加の特許許諾 `PATENTS` を含む）。jpegli のソースは無改造のサブモジュールとして同梱しています。
- 依存ライブラリ（highway, lcms2, sjpeg, libpng, zlib, libjpeg-turbo, apngdis）のライセンスと著作権表示は [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) および `dist\licenses\` を参照してください。バイナリを再配布する場合は `licenses\` を同梱してください。
- 本ソフトウェアは Independent JPEG Group の成果物の一部に基づいています（"This software is based in part on the work of the Independent JPEG Group."）。
- 実行ファイルは MSVC でビルドし、Microsoft C/C++ ランタイムを静的リンクしています（Visual Studio ライセンスの範囲内）。
- テスト用の Python パッケージ（Pillow, numpy, tifffile, imagecodecs）はテスト専用で、バイナリには含まれません。
