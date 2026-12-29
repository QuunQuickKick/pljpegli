<!-- SPDX-License-Identifier: BSD-3-Clause -->
# コントリビューション

pltools common core への変更は BSD-3-Clause で受け入れます。

## ルール

- GPL / LGPL のコード、および libheif / x265 などコーデック固有のコードや依存を
  持ち込まないでください。`plheic` 側の GPL コードからコピーしないでください。
- 追加するファイルには `SPDX-License-Identifier: BSD-3-Clause` と著作権表示を
  付けます。
- ソースコメント、CLI、ログの文言は英語、ユーザー向けドキュメントは日本語に
  します。
- 環境固有の絶対パス、ローカルユーザー名、認証情報、ビルド生成物を含めないで
  ください。
- C++ の公開ヘッダーは `include/pl/` に置き、実装の詳細を漏らさないようにします。
- 振る舞いを変更する場合は `tests/test_main.cc` にテストを追加し、バージョンと
  `CHANGELOG.md` を更新します。
- 取り込みスクリプトを変更する場合は `.\tests\test-import-scripts.ps1` を実行
  します。
- コミット前に `git status` と `git diff --cached` を確認し、`build/` などの
  生成物が含まれていないことを確認してください。

## テスト

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
.\tests\test-import-scripts.ps1
```

取り込みスクリプトのテストは、テスト対象の変更をコミットした後に実行します。
