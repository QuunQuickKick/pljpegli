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
2. `common/pltools-common/` を置き換える。
3. ファイルごとの SHA-256、バージョン、コミットを pin ファイルへ書く。
4. `tools/check-import.ps1` で新しいスナップショットを検証する。

`-Ref` でタグやコミットを指定できます。取り込んだ後は利用ツールのビルドと
E2E テストを実行し、スナップショットと pin ファイルの更新を 1 つのコミットに
まとめます。

## 検証

各ツールのビルドとリリースでは、`common/pltools-common/tools/check-import.ps1`
を呼んでください。引数なしで、スクリプト自身のディレクトリのスナップショットと
隣の pin ファイルを検証します。

- pin のスキーマ・プロジェクト名・コミット・バージョン
- 全ファイルの存在と SHA-256
- pin にない余分なファイルがないこと

失敗時は非ゼロで終了します。ツールの `build.ps1` から呼ぶ場合は、バージョン
チェックと同じ場所（ビルド開始前）に置きます。

## ツール側の CMake

```cmake
add_subdirectory(common/pltools-common)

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

## ライセンスと配布

- 共通コアは BSD-3-Clause。スナップショットに `LICENSE` を含めます。
- 各ツールの `THIRD_PARTY_NOTICES.md` と配布物の `licenses/` に共通コアの
  ライセンスと著作権表示を追加します。
- `plheic` では `LICENSE.common` を残し、対応ソースに固定コミットのスナップショットが
  含まれる状態を維持します。
- pin ファイルにはローカル環境の絶対パスを書かず、リモート URL がある場合だけ
  `repository` に記録します。

## 変更の流れ

1. 変更は必ず `plcommon` 正本で実装し、単体テストを追加する。
2. まず `plavif` に取り込んでビルドと E2E を確認する。
3. 問題がなければ残りのツールへ順に取り込む。
4. 不具合が判明したら、スナップショットを直接直さず正本で修正して新しい
   コミットを取り込む。
