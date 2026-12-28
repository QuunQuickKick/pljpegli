# ビルド・テスト・リリース

## 必要なもの

- Windows 10 / 11 x64
- Visual Studio 2022 Build Tools（C++ x64 ツールチェーン、CMake、Ninja 同梱のもの）または Visual Studio 2022
- Git、PowerShell 5.1 以上
- （テストを実行する場合のみ）Python 3

## ビルド手順

```powershell
# リポジトリを取得（jpegli はサブモジュール。build.ps1 が必要なものを初期化します）
git clone <repository-url> pljpegli
cd pljpegli

# テストも実行する場合は Python 仮想環境を用意
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt

# サブモジュール初期化〜ビルド〜dist 作成〜テストまで自動
.\build.ps1

# バージョンを指定してビルド（0.2.0 / v0.2.0 のどちらでも可）
.\build.ps1 -Version 0.2.0

# クリーンビルド
.\build.ps1 -Clean

# テストをスキップしてビルドのみ
.\build.ps1 -SkipTests
```

### `build.ps1` の引数

| 引数 | 説明 |
|---|---|
| `-Version <ver>` | `pljpegli.exe` のバージョンを上書き（既定は `pljpegli\CMakeLists.txt` の `PLJPEGLI_VERSION` = `0.2.0`）。先頭の `v` は除去され、SemVer 形式を検証 |
| `-Clean` | `build\`、`deps\`、`dist\` を削除してからビルド |
| `-SkipTests` | Python テストを実行しない |

### `build.ps1` が行うこと

1. ルートの `jpegli` サブモジュール（未初期化なら）と、その中で必要なサブモジュール（highway / lcms / skcms / libpng / zlib / libjpeg-turbo / sjpeg）を `--depth 1` で初期化（testdata と googletest は未使用のため省略）。
2. libjpeg-turbo を静的ライブラリとして `deps\libjpeg-turbo` にビルド（`/MT`、`WITH_SIMD=OFF`、`ENABLE_SHARED=OFF`）。
3. jpegli を `build\jpegli` で CMake + Ninja 構成し、`cjpegli` / `djpegli` をビルド。
   - `JPEGLI_STATIC=ON`（`/MT`、静的実行ファイル）、`JPEGLI_BUNDLE_LIBPNG=ON`、`BUILD_TESTING=OFF`、Doxygen/Man/JNI/Benchmark/DevTools/Fuzzers/OpenEXR は OFF、`JPEGLI_ENABLE_SJPEG=ON`、`JPEGLI_ENABLE_SKCMS=OFF`（lcms2 を使用）、`AWK=FALSE`（libpng は同梱の prebuilt `pnglibconf.h` を使用）。
   - `JPEG_LIBRARY` / `JPEG_INCLUDE_DIR` に 2. の libjpeg-turbo を指定（cjpegli の JPEG 入力対応）。
4. `pljpegli\` の `pljpegli.exe` を `build\pljpegli` でビルド（jpegli-static.lib と hwy.lib、WIC をリンク）。`-Version` 指定時は環境変数 `PLJPEGLI_VERSION_OVERRIDE` でバージョンを渡す（既定値は `pljpegli\CMakeLists.txt` の `PLJPEGLI_VERSION`。CMake のキャッシュに古いバージョンが残らない）。
5. 配布用フォルダを 2 つ作成する。
   - `dist\`（メイン: `pljpegli.exe` 用）— `pljpegli.exe`・`pljpegli.ini`・`README.md`・`docs\`・`LICENSE`・`THIRD_PARTY_NOTICES.md`・`licenses\`（`jpegli-LICENSE` / `jpegli-PATENTS` / `LICENSE.highway` の 3 ファイル）
   - `dist-tools\`（`jpegli-tools` zip: 本家ツールの非公式ビルド）— `cjpegli.exe`・`djpegli.exe`・`docs\jpegli-tools.md` からコピーした `README.md`・`VERSION.txt`・`LICENSE`・`THIRD_PARTY_NOTICES.md`・`licenses\`（全 11 ファイル）
   - `VERSION.txt` と `build\jpegli-version.txt`（CI の zip 名用、`<jpegli-version>-<short-commit>` 形式）は、サブモジュールの上流コミット（フルハッシュ・日付）と `jpegli\lib\CMakeLists.txt` のバージョンから生成する。

- 2〜4 の CMake 構成では `pljpegli\trim_paths.cmake` を `CMAKE_PROJECT_INCLUDE` で注入し、MSVC の `/d1trimfile:<リポジトリルート>` を全コンパイルに適用します。これにより `__FILE__` にビルド環境の絶対パスが残りません（リポジトリには特定のユーザー名やパスをハードコードしません）。
- 新しい CMake（4 系以降）では、古い `cmake_minimum_required` を持つ third_party（libjpeg-turbo など）がエラーになるため、全構成に `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` を渡しています（古い CMake では無視されます）。
- ビルドログは `build\*.log` に出力されます（Git 管理外）。
- ビルド後、zlib の CMake がリネームした `third_party/zlib/zconf.h` を元に戻し、`jpegli` サブモジュールをクリーンに保ちます。

## テスト

`.venv`（`tests\requirements.txt` のパッケージ入り）がある場合、`build.ps1` は最後に `tests\run_tests.py` を実行します。手動で実行する場合:

```powershell
# 合成テスト画像を tests\data に生成（外部写真は不要）
.\.venv\Scripts\python.exe tests\make_testdata.py

# ローカルの JPEG 写真を画素ソースに使いたい場合（任意）
.\.venv\Scripts\python.exe tests\make_testdata.py --samples C:\path\to\photos

# テスト実行
.\.venv\Scripts\python.exe tests\run_tests.py
```

- `tests\make_testdata.py` は合成画像（1800×1200、sRGB ICC、GPS を含む EXIF、合成の広色域 ICC プロファイル「Test Wide Gamut RGB」）を生成します。DxO のサンプル写真など外部の素材には依存しません。
- 生成される `tests\data\` と `tests\work\` は Git 管理外です（`.gitignore` 済み）。
- テスト内容: 16bit/8bit TIFF（無圧縮・LZW・Deflate/ZIP・PackBits）、16bit/8bit PNG、RGBA PNG、JPEG、BMP / GIF（画素のみの入力）、グレースケール 16bit、合成ワイドガマット ICC、ICC/EXIF 保持（GPS 含む）、EXIF の各値、XMP 保持（TIFF タグ 700・ビッグエンディアン TIFF・PNG 非圧縮 iTXt・JPEG APP1 標準 XMP）、XMP のみの画像、APP1 の XMP → EXIF の順序、圧縮 iTXt / Extended XMP / 70KB XMP の警告・スキップ、`--no-xmp` と ini `keep_xmp=false`、`_DxO` / `_openWith` / 任意接尾辞（ini の `temp_suffixes`・CLI の `--temp-suffix`）の命名・削除・`--keep-temp`、上書き/連番、`--no-overwrite`、パス別名での自己上書き防止、不正な `suffix` の拒否、壊れた EXIF ポインタ・巨大 eXIf を持つ画像の耐性、各オプション、ini 読み込みと CLI 上書き、複数ファイル、エラー処理、Unicode パス、16bit 精度が 8bit より優れること、ログ出力。

## ディレクトリ構成

```
pljpegli\
├─ .gitignore
├─ .github\workflows\build.yml  GitHub Actions（ビルド・テスト・タグリリース）
├─ LICENSE                      本プロジェクトのライセンス（BSD-3-Clause）
├─ THIRD_PARTY_NOTICES.md       依存ライブラリのライセンス一覧
├─ README.md                    入口ドキュメント
├─ build.ps1                    ビルドスクリプト
├─ docs\                        詳細ドキュメント（usage / configuration / build / technical / jpegli-tools）
├─ jpegli\                      google/jpegli（git サブモジュール、commit 固定）
├─ pljpegli\                    pljpegli のソース
│  ├─ CMakeLists.txt
│  ├─ pljpegli.ini
│  ├─ trim_paths.cmake          ビルド時の絶対パス除去
│  └─ src\ (main.cc, win_decode.cc, exif.cc, encode.cc, common.cc ...)
├─ tests\
│  ├─ make_testdata.py          合成テスト画像の生成
│  ├─ run_tests.py              エンドツーエンドテスト
│  └─ requirements.txt          テスト用 Python パッケージ
├─ dist\                        メイン配布物（pljpegli 用、Git 管理外。Releases で配布）
├─ dist-tools\                  jpegli-tools 配布物（本家ツールの非公式ビルド、Git 管理外）
├─ build\ deps\ .venv\          ビルド・テスト生成物（Git 管理外）
└─ tests\data\ tests\work\      生成テストデータ（Git 管理外）
```

## CI/CD（GitHub Actions）

`.github\workflows\build.yml` が以下を実行します。

- **トリガー**: `main` への push、Pull Request、`v*` タグの push、手動実行（`workflow_dispatch`）
- **build ジョブ（`windows-latest`）**
  1. チェックアウト（サブモジュールは取得せず、`build.ps1` に取得させる）
  2. Python 3.13 のセットアップと `.venv` へのテスト依存インストール
  3. タグビルド時は `v` を除いたバージョンを取得し、`pljpegli\CMakeLists.txt` の `PLJPEGLI_VERSION` と一致するか検証
  4. `.\build.ps1 -Version <ver>`（タグ以外は既定値）でビルド＋テスト
  5. `dist\*` を `pljpegli-<version>-windows-x64.zip`、`dist-tools\*` を `jpegli-tools-<jpegli-version>-<short-commit>-unofficial-windows-x64.zip` に圧縮し、artifact `release-zips` として保存
- **release ジョブ（`v*` タグのみ、`ubuntu-latest`、`contents: write`）**
  - artifact をダウンロードし、`gh release create` で GitHub Release を作成（`--generate-notes`）して 2 つの zip を添付。タグに `-` が含まれる場合（例: `v0.2.0-beta.1`）は Pre-release として作成

### タグリリース運用

```powershell
# 1. バージョンを更新してコミット（現在は 0.2.0 で設定済み）
#    pljpegli\CMakeLists.txt の PLJPEGLI_VERSION を更新
git add -A
git commit -m "Release v0.2.0"

# 2. 注釈付きタグを作成して push
git tag -a v0.2.0 -m "pljpegli v0.2.0"
git push origin main
git push origin v0.2.0
```

- タグを push すると CI がビルド・テスト・zip 作成を行い、Releases に `v0.2.0` と次の 2 つの zip が作成されます。
  - `pljpegli-0.2.0-windows-x64.zip`（メイン: `pljpegli.exe` / `pljpegli.ini` / `README.md` / `docs\` / `LICENSE` / `THIRD_PARTY_NOTICES.md` / `licenses\` 3 ファイル）
  - `jpegli-tools-<jpegli-version>-<short-commit>-unofficial-windows-x64.zip`（本家ツールの非公式ビルド: `cjpegli.exe` / `djpegli.exe` / `README.md` / `VERSION.txt` / `LICENSE` / `THIRD_PARTY_NOTICES.md` / `licenses\` 11 ファイル）
- タグ名と `PLJPEGLI_VERSION` が一致しない場合はビルドジョブが失敗します。
- `jpegli-tools` の zip 名は、ビルド時の上流バージョン（`jpegli\lib\CMakeLists.txt`）と上流コミット短縮 8 桁から自動生成されます（実際の値は `build\jpegli-version.txt` と `VERSION.txt` を参照）。

## バージョン運用

SemVer の `0.y.z`（初期開発）で運用します。

- 現在のバージョン: **0.2.0**（XMP 対応を追加）
- `0.1.1` — バグ修正・ドキュメントのみ
- `0.2.0` — オプション追加、設定キー追加、出力名や挙動の変更（0.x では破壊的変更も minor 側で吸収）。XMP 保持（`keep_xmp` / `--no-xmp`）を追加
- `1.0.0` — CLI オプション・`pljpegli.ini` のキー・出力命名規則が固まり、実運用を経てから
- ローカルビルドの既定バージョンは `pljpegli\CMakeLists.txt` の `PLJPEGLI_VERSION`。CI ではタグから `-Version` で上書きし、両者の一致を検証します。
- `jpegli-tools` zip のバージョン表記は pljpegli のバージョンではなく、上流 jpegli のバージョン＋コミット（`<jpegli-version>-<short-commit>`）を使います。上流コミットを更新すると自動で変わります。
