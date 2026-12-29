<!-- SPDX-License-Identifier: BSD-3-Clause -->
# 共通コアの取り込み

各ツールは `plcommon` の固定コミットを `common/pltools-common/` に丸ごと取り込み、
`common/pltools-common.pin.json` に出所とハッシュを記録します。取り込んだコピーは
手編集しません。

## 取り込み手順

`plcommon` 側で変更をコミットしてから実行します。

```powershell
# plcommon リポジトリのルートで
.\tools\sync-consumer.ps1 -ConsumerRoot ..\plavif
```

スクリプトは次を行います。

1. 指定コミットを `git archive` で書き出す（未コミットの変更は含まない）。
2. リポジトリ専用の `.github/` を除く。
3. ファイルごとの SHA-256、バージョン、コミットから pin を生成し、ツールへ
   書き込む前に一時ディレクトリ上で検証する。
4. 検証に通った場合だけ `common/pltools-common/` を置き換え、pin ファイルを
   書く。
5. 設置後に `tools/check-import.ps1` でもう一度検証する。

`-Ref` でタグやコミットを指定できます。取り込んだ後は利用ツールのビルドと
E2E テストを実行し、スナップショットと pin ファイルの更新を 1 つのコミットに
まとめます。

pin の `repository` には公開リモートの HTTPS / SSH / `git@` URL だけを記録し、
ローカルパスやファイルシステム上のリモートは記録しません。リモートが未設定の
間は空文字になります。

## 検証

各ツールのビルドとリリースでは、`common/pltools-common/tools/check-import.ps1`
を呼んでください。引数なしで、スクリプト自身のディレクトリのスナップショットと
隣の pin ファイルを検証します。

- pin のスキーマ・プロジェクト名・コミット・バージョン・公開 URL
- 全ファイルの存在と SHA-256
- pin にない余分なファイルがないこと
- 必須ファイルと公開ヘッダーが含まれること
- パスがスナップショット外へ出ないこと

失敗時は非ゼロで終了します。ツールの `build.ps1` から呼ぶ場合は、バージョン
チェックと同じ場所（ビルド開始前）に置きます。

## ツール側の CMake

```cmake
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common/pltools-common"
                 "${CMAKE_CURRENT_BINARY_DIR}/pltools-common")

add_executable(plavif WIN32
  src/main.cc
  src/encode.cc
)
target_link_libraries(plavif PRIVATE plcommon)
```

共通コアの公開ヘッダーは `include/pl/`、名前空間は `pl` です。共通コアは
WIC などのリンク依存とコンパイル定義をターゲットの利用要件として公開するため、
ツール側で重複指定する必要はありません。トップレベルで共通コアをビルドした
ときだけテストが有効になり、`add_subdirectory` では作られません。

共通コアは静的 CRT（`MultiThreaded`）でコンパイルされます。利用するツールも
同じランタイム設定にしてください。

## ライセンスと配布

- 共通コアは BSD-3-Clause。スナップショットに `LICENSE` を含めます。
- 各ツールの `THIRD_PARTY_NOTICES.md` と配布物の `licenses/` に共通コアの
  ライセンスと著作権表示を追加します。
- `plheic` では `LICENSE.common` を残し、対応ソースに固定コミットのスナップショットが
  含まれる状態を維持します。
- pin ファイルにはローカル環境の絶対パスを書かず、公開リモート URL がある場合だけ
  `repository` に記録します。

## 変更の流れ

1. 変更は必ず `plcommon` 正本で実装し、単体テストを追加する。
2. `.\tests\test-import-scripts.ps1` で取り込みと検証の動作を確認する。
3. まず `plavif` に取り込んでビルドと E2E を確認する。
4. 問題がなければ残りのツールへ順に取り込む。
5. 不具合が判明したら、スナップショットを直接直さず正本で修正して新しい
   コミットを取り込む。
