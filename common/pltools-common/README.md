# pltools common core

DxO PhotoLab 向けの pltools ファミリーで共有する、BSD-3-Clause の共通コアです。
各ツールから独立した正本リポジトリとして、固定コミットのスナップショットで
取り込まれます。

## 方針

- コーデック固有の設定型、エンコーダーの初期化、CLI・INI の解釈、ヘルプ文言、
  品質表示は各ツールに置きます。
- 共通コアには、文字列・ファイル・パス・原子的書き込み、コンソールとログ、
  進捗表示、WIC デコード、EXIF/XMP 補助、複数ファイル処理の共通処理だけを
  置きます。
- GPL / LGPL のコードや、libheif / x265 などのコーデック固有依存は入れません。
  共通コアへ戻す変更は BSD-3-Clause で受け入れます。
- ソースコメントとログの文言は英語、ユーザー向けドキュメントは日本語です。
- 各ファイルの先頭に `SPDX-License-Identifier: BSD-3-Clause` を付けます。

## 構成

- `include/pl/` — ツールが利用する公開ヘッダー
- `src/` — 実装
- `tests/` — 追加のサードパーティ依存を持たない CTest テスト
- `docs/` — 設計と取り込み手順
- `tools/` — 固定コミットの取り込み・検証スクリプト

## ビルドとテスト

Windows 10/11 x64、Visual Studio 2022 Build Tools（CMake・Ninja を含む）が必要です。

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

ツールからは `add_subdirectory` で `plcommon` ターゲットをリンクします。
トップレベルでビルドした場合だけテストを有効にするため、取り込んだツールの
ビルドでテスト用実行ファイルは作られません。

## バージョンと取り込み

`VERSION` は共通コア自身の SemVer です。各ツールのバージョンとは連動しません。
ツールは `docs/integration.md` の手順で固定コミットを取り込み、マニフェストに
出所コミットとファイルハッシュを記録します。

## ライセンス

BSD-3-Clause。`LICENSE` を参照してください。Windows SDK / WIC は OS の構成要素で、
このリポジトリには同梱しません。
