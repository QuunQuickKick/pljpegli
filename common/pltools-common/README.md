<!-- SPDX-License-Identifier: BSD-3-Clause -->
# pltools common core

DxO PhotoLab 向けの pltools ファミリーで共有する、BSD-3-Clause の共通コアです。
各ツールから独立した正本リポジトリとして、固定コミットのスナップショットで
取り込まれます。

## 方針

- コーデック固有の設定型、エンコーダーの初期化、CLI・INI の解釈、ヘルプ文言、
  品質表示は各ツールに置きます。
- 共通コアには、文字列・ファイル・パス・原子的書き込み、コンソールとログ、
  進捗表示、EXIF/XMP 補助、および今後追加する WIC デコード・複数ファイル処理の
  共通処理だけを置きます。
- GPL / LGPL のコードや、libheif / x265 などのコーデック固有依存は入れません。
  共通コアへ戻す変更は BSD-3-Clause で受け入れます。
- ソースコメントとログの文言は英語、ユーザー向けドキュメントは日本語です。
- 各ソースファイルの先頭に `SPDX-License-Identifier: BSD-3-Clause` を付けます。

## 現在のモジュール

| モジュール | 状態 | 内容 |
|---|---|---|
| base | 実装済み | 文字列・数値変換、ファイル I/O、パス、出力名、原子的書き込み |
| ui | 実装済み | コンソール出力・ログ・進捗バー・進捗ウィンドウ |
| metadata | 実装済み | JPEG/PNG/TIFF の EXIF/XMP 抽出（PNG の iTXt / tEXt / zTXt XMP を含む）、Extended XMP の取得、XMP パディング調整、TIFF からの直接 EXIF 抽出と WIC 再構築、EXIF 構造検証、Orientation、JPEG マーカー検査 |
| iptc | 実装済み | JPEG APP13 Photoshop IRB、TIFF タグ 34377 / 33723、PNG の iTXt / tEXt / zTXt `Raw profile type iptc` からの IPTC-NAA 抽出、JPEG APP13 ペイロード構築 |
| wic | 一部実装 | WIC ピクセル形式の深さ・グレースケール判定、PNG/TIFF ヘッダーからのグレースケール判定。デコード本体の共通化は今後 |
| job | 一部実装 | 同一バッチ内の入力・生成済み出力を保護する予約管理。処理ループ全体の共通化は今後 |

## 構成

- `include/pl/` — ツールが利用する公開ヘッダー
- `src/` — 実装
- `tests/` — 追加のサードパーティ依存を持たない CTest テストと取り込みスクリプトのテスト
- `docs/` — 設計と取り込み手順
- `tools/` — 固定コミットの取り込み・検証スクリプト

## ビルドとテスト

Windows 10/11 x64、Visual Studio 2022 Build Tools（CMake・Ninja を含む）が必要です。

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

取り込みスクリプトのテストは、変更をコミットした後に実行します。

```powershell
.\tests\test-import-scripts.ps1
```

ツールからは `add_subdirectory` で `plcommon` ターゲットをリンクします。
トップレベルでビルドした場合だけテストを有効にするため、取り込んだツールの
ビルドでテスト用実行ファイルは作られません。

公開ヘッダーは `std::wstring` / `std::vector` をやり取りするため、利用する
ツールと共通コアは同じ C/C++ ランタイム設定でコンパイルする必要があります。
pltools の各ツールは静的 CRT（`MultiThreaded`）を使用します。

## バージョンと取り込み

`VERSION` は共通コア自身の SemVer です。各ツールのバージョンとは連動しません。
ツールは [docs/integration.md](docs/integration.md) の手順で固定コミットを
取り込み、マニフェストに出所コミットとファイルハッシュを記録します。
テキストファイルは `.gitattributes` により LF に統一され、Windows と Unix の
どちらでチェックアウトしてもハッシュが一致します。

## ライセンス

BSD-3-Clause。`LICENSE` を参照してください。Windows SDK / WIC は OS の構成要素で、
このリポジトリには同梱しません。このリポジトリが同梱するサードパーティの
ソースコードはありません。

コントリビューションのルールは [CONTRIBUTING.md](CONTRIBUTING.md)、脆弱性の
報告方法は [SECURITY.md](SECURITY.md) を参照してください。
