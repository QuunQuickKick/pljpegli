# pljpegli

Google の [jpegli](https://github.com/google/jpegli) を Windows x64 向けにビルドし、DxO PhotoLab 9 の「アプリケーションへエクスポート」から使えるようにした非公式ツールです。TIFF（8/16bit）を Windows 標準の WIC で読み、ICC プロファイル・EXIF・XMP・IPTC を保持したまま jpegli で JPEG にエンコードします。

> **非公式プロジェクトについて**
> 本プロジェクトは Google や DxO Labs とは無関係の非公式ツールであり、提携・承認・スポンサー関係はありません。
> DxO および PhotoLab は DxO Labs の商標、Google および jpegli は Google LLC の商標またはプロジェクトです。

**バージョン: 0.3.0** ／ Windows 10・11 x64 ／ ライセンス: BSD-3-Clause

## 特徴

- PhotoLab 9 の中間ファイル（`元名_DxO.tif`、`元名_openWith.tif`）を自動処理し、`元名_jpegli.jpg` を生成して中間 TIFF を削除
- 16bit TIFF / PNG を 16bit のまま jpegli に渡す（8bit に丸めない）
- ICC プロファイルと EXIF（カメラ・レンズ・露出・撮影日時・GPS など）を保持
- XMP を JPEG APP1 セグメントとして保持（TIFF タグ 700 / PNG iTXt（非圧縮・zlib 圧縮）/ JPEG APP1 XMP。Extended XMP のパススルー、パディング調整、`--no-xmp` で無効化）
- IPTC（IIM）を JPEG APP13 Photoshop IRB として保持（JPEG APP13 / TIFF タグ 34377・33723 / PNG raw profile から取得、`--no-iptc` で無効化）
- 複数入力の自動並列処理（`jobs=0` で自動、最大 4。`--jobs N` で調整可能）
- 進捗表示: ターミナルでは複数ファイル処理時に簡単な進捗バー、PhotoLab から起動された場合（コンソールなし）は小さな進捗ウィンドウを表示（`--no-progress` / `progress=false` で無効）
- 静的リンクの x64 バイナリ（VC++ ランタイム不要）。本家ツール `cjpegli.exe` / `djpegli.exe` は非公式ビルドとして別 zip で配布

## ダウンロード

GitHub の Releases から次の 2 つの zip がダウンロードできます。

- **`pljpegli-<version>-windows-x64.zip`** — PhotoLab 連携用のメイン配布物（`pljpegli.exe`、`pljpegli.ini`、ドキュメント、ライセンス）
- **`jpegli-tools-<jpegli-version>-<commit>-unofficial-windows-x64.zip`** — 本家 `cjpegli.exe` / `djpegli.exe` の**非公式** Windows ビルド（上流のバージョンとコミットはファイル名と `VERSION.txt` に記載）

メイン zip を展開し、`pljpegli.exe` と `pljpegli.ini` を同じフォルダに置いたまま使います。

## クイックスタート（PhotoLab 9）

1. zip を任意のフォルダ（例: `C:\Tools\jpegli\`）に展開する
2. PhotoLab 9 で画像を選択 → **「画像」→「エクスポート」→「アプリケーション…」**（英語 UI: Image → Export to → Application…）
3. **「参照 / Browse」** で `pljpegli.exe` を選択
4. 形式を **TIFF**、ビット深度を **16 ビット**、カラープロファイルを埋め込み、EXIF を含める設定にしてエクスポート
5. 元画像と同じフォルダに **`元名_jpegli.jpg`** が生成され、中間の `元名_DxO.tif` は自動削除されます

詳しい手順・注意点は [docs/usage.md](docs/usage.md) を参照してください。

## コマンドライン例

```powershell
# 既定設定でエンコード（photo.tif -> photo_jpegli.jpg）
.\dist\pljpegli.exe photo.tif

# 出力先と接尾辞を指定、4:2:0、quality 92
.\dist\pljpegli.exe -o D:\Export --suffix "" -q 92 --chroma 420 photo.tif

# PhotoLab の中間ファイルを処理（NZ6_1222_DxO.tif -> NZ6_1222_jpegli.jpg）
.\dist\pljpegli.exe NZ6_1222_DxO.tif
```

オプション一覧・終了コード・トラブルシューティングは [docs/usage.md](docs/usage.md)、設定ファイルは [docs/configuration.md](docs/configuration.md) を参照してください。

## ドキュメント

| ドキュメント | 内容 |
|---|---|
| [docs/usage.md](docs/usage.md) | PhotoLab 9 との連携手順、CLI リファレンス、トラブルシューティング |
| [docs/configuration.md](docs/configuration.md) | `pljpegli.ini` の設定項目、おすすめ設定、圧縮サイズの目安、制限事項 |
| [docs/build.md](docs/build.md) | ビルド・テスト手順、CI/CD、タグリリース運用、バージョン運用 |
| [docs/technical.md](docs/technical.md) | 処理フロー、安全性設計、依存・リンク構成、サブモジュールとパス除去 |
| [docs/jpegli-tools.md](docs/jpegli-tools.md) | 別 zip `jpegli-tools` の README（本家ツールの非公式ビルド、上流情報、使い方） |
| [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) | 依存ライブラリのライセンス一覧 |
| [LICENSE](LICENSE) | 本プロジェクトのライセンス（BSD-3-Clause） |

## ビルド

```powershell
git clone <repository-url> pljpegli
cd pljpegli
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt
.\build.ps1
```

- 必要なもの: Windows 10/11 x64、Visual Studio 2022 Build Tools（C++ x64、CMake、Ninja）、Git、PowerShell 5.1+、テスト用に Python 3
- `jpegli` はサブモジュールとして commit 固定で参照し、`build.ps1` が必要な分だけ取得します（リポジトリにソースは含めません）
- クリーンビルドは `-Clean`、テスト省略は `-SkipTests`。バージョンは `VERSION` ファイルで管理し、更新は `tools\release.ps1` で行います（[docs/build.md](docs/build.md) 参照）
- 詳細は [docs/build.md](docs/build.md) を参照してください

## ライセンス

- 本プロジェクトのコードは **BSD-3-Clause**（Copyright (c) 2026 QQK）です。[LICENSE](LICENSE) を参照してください。
- 共通コア（`common\pltools-common\`、[plcommon](https://github.com/QuunQuickKick/plcommon) の固定コミット取り込み）は BSD-3-Clause（Copyright (c) 2026 QQK）です。ライセンス全文は `dist\licenses\LICENSE.pltools-common` に同梱しています。
- jpegli は BSD-3-Clause（Copyright (c) the JPEG XL Project Authors）です。依存ライブラリのライセンスと著作権表示は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) および `dist\licenses\` を参照してください。
- 本ソフトウェアは Independent JPEG Group の成果物の一部に基づいています（"This software is based in part on the work of the Independent JPEG Group."）。
