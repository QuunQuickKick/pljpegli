# 技術メモ

## `pljpegli.exe` の処理フロー

1. **起動・設定**
   - GUI サブシステムの exe（`wWinMain`）。PhotoLab から起動してもコンソールウィンドウを出さない。ターミナルやリダイレクトから起動された場合は親のコンソール／標準出力へ進捗を書き出す。
   - `CommandLineToArgvW` で引数を取得（PhotoLab は `"パス"` 形式で渡す）。
   - exe と同じフォルダの `pljpegli.ini` を読み込み、CLI 引数で上書きする。
   - ログは `%LOCALAPPDATA%\pljpegli\pljpegli.log` に追記（2MB で `.old` にローテーション）。コンソールがない状態でエラーになった場合はメッセージボックスを表示。
2. **デコード（`win_decode.cc`）**
   - ファイル先頭のマジックバイトで形式（TIFF / PNG / JPEG / BMP / GIF）を判定。
   - WIC で 1 フレーム目を読み込み、ネイティブのピクセル形式から 8/16bit・RGB/グレーを判定して `24bppRGB` / `48bppRGB` / `8bppGray` / `16bppGray` に変換。
   - 16bit 入力は 16bit のまま保持する。
   - **ICC**: `GetColorContexts` から取得（PNG の iCCP、TIFF のタグ 34675 へのフォールバックあり）。サイズ上限と `acsp` シグネチャを検証。
   - **EXIF**: JPEG は APP1 の `Exif\0\0` セグメント、PNG は `eXIf` チャンクを取得。TIFF は WIC のメタデータリーダーで IFD0・ExifIFD・GPS・Interop のタグを読み、EXIF APP1（TIFF 構造）を組み立て直す（`exif.cc`）。許可タグのホワイトリスト方式。
   - **XMP**（`exif.cc`）: JPEG は APP1 標準 XMP（`http://ns.adobe.com/xap/1.0/\0`）を 1 パスで EXIF と同時に取得（Extended XMP セグメントは検出時に警告、ペイロードは保持しない）。PNG は `iTXt` の `XML:com.adobe.xmp`（非圧縮のみ、圧縮は警告スキップ）。TIFF は WIC の `/ifd/{ushort=700}`（PROPVARIANT の型ゆれを吸収）→ 取得できなければクラシック TIFF の IFD0 タグ 700 を直接解析（リトル／ビッグ両対応、型 1/2/7。IFD0 とタグ値だけをシーク読み出しするためファイルサイズに依存しない）。上限 16 MiB、超過は警告スキップ。BMP / GIF は EXIF / XMP を取得しない。
   - メタデータは `WICDecodeMetadataCacheOnDemand` で読み、壊れた EXIF / XMP があっても画素のデコードは成功させる。メタデータの警告は `warnings` として `main.cc` に返し、`note: <file>: ...` として出力・ログ記録する。
3. **出力名の決定**
   - `temp_suffixes`（既定 `_DxO` / `_openWith`、ini で変更可）に一致する接尾辞を除去し、`元名 + suffix（既定 _jpegli） + .jpg` を生成。`元名.ARW_DxO` のように元の拡張子が残る場合も除去。
   - 出力先は入力と同じフォルダ、または `outdir`。
   - 出力候補が入力と同一ファイル（フルパス正規化＋ボリュームシリアル／ファイル ID で判定）になる場合は `_jpegli` を付けて回避。
4. **エンコード（`encode.cc`）**
   - libjpegli の C API を直接呼び出す。
   - 入力形式 `UINT8` / `UINT16`、サブサンプリング（444/440/422/420）、`quality` → 距離変換または `distance`、適応量子化、プログレッシブ段階、ハフマン最適化を設定。
   - ICC があれば CICP 転送関数タグを調べて反映し、`jpegli_write_icc_profile`（APP2）で埋め込む。XMP は APP1（`http://ns.adobe.com/xap/1.0/\0` 29 バイト + XMP 本体、合計 65,533 バイトまで）を `jpegli_write_marker` で埋め込み、上限超過は警告してスキップする。EXIF は `jpegli_write_marker`（APP1）で埋め込む。マーカー順は ICC → XMP → EXIF。
5. **書き込みと後片付け（`ProcessFile`）**
   - 出力先フォルダが無ければ作成。GUID ベースのランダムな一時名を `CREATE_NEW` で作成し、書き込み・`FlushFileBuffers` 後に `MoveFileExW` で本番ファイルへ移動（原子的置き換え）。
   - `overwrite=false` の場合は置換なしで移動し、`ERROR_ALREADY_EXISTS` なら `-1`, `-2` … とリトライ。10000 個尽きたらエラー。
   - 入力が中間ファイル（`temp_suffixes` 一致）で `delete_temp=true`、かつ入出力が同一ファイルでない場合に限り、書き込み成功後に元ファイルを削除。
   - 1 ファイルごとに「入力 → 出力、解像度、元形式、画質設定、サイズ、bpp、ICC/EXIF/XMP の有無（実際に埋め込まれたかの判定）、処理時間、temp removed」を出力。
6. **エラー時の動作**
   - 複数ファイルは 1 つ失敗しても残りを続行し、1 つでも失敗があれば終了コード 1（引数エラーは 2、成功は 0）。
   - ファイル処理ごと・`wWinMain` 全体で例外を捕捉し、異常終了しない。

## 安全性・堅牢性の設計

| 項目 | 内容 |
|---|---|
| 入出力の同一判定 | `GetFullPathNameW` による正規化比較に加え、既存ファイルは `GetFileInformationByHandle` のボリュームシリアル＋ファイル ID で比較（ハードリンク・シンボリックリンク・`.` や相対パスの別表記に対応） |
| 上書き | `--no-overwrite` は置換なし移動＋連番リトライ。`overwrite=true` でも入出力が同一ファイルになる場合は出力名を変える |
| 一時ファイル | GUID ベースのランダム名を `CREATE_NEW` で作成（予測可能な名前・既存ファイルの切り詰めを回避） |
| パス検証 | `suffix` にパス区切りや不正なファイル名文字を許可しない |
| サイズ上限 | 画素バッファ 2GiB、ICC は JPEG の 255 マーカー上限（約 16MB）＋`acsp` 検証、XMP は読み込み 16 MiB・JPEG APP1 出力は 65,504 バイト（超過は警告スキップ）、EXIF 1 エントリ 60KB、PNG eXIf 65KB 超はスキップ |
| メタデータ読み込み | JPEG/PNG のメタデータ（EXIF/XMP）スキャンはファイル先頭 64MB まで、EXIF と XMP を 1 回の読み込み・1 パスで取得。PNG iTXt は各フィールドを境界チェック付きで解析。TIFF タグ 700 は WIC の複数型とクラシック TIFF 直接解析（LE/BE）に対応。WIC の PROPVARIANT は null・巨大配列をガード |
| 例外安全 | `std::bad_alloc` やファイルシステム例外を捕捉してエラー報告 |
| 入力形式 | マジックバイトで形式を判定し、WIC のデコーダでデコード。RAW/DNG は非対応 |

## 各 exe の構成・リンク

| コンポーネント | ライセンス | `cjpegli.exe` / `djpegli.exe` | `pljpegli.exe` |
|---|---|---|---|
| jpegli（サブモジュール固定） | BSD-3-Clause ＋ PATENTS | ✓ | ✓ |
| Highway | Apache-2.0 または BSD-3-Clause | ✓ | ✓ |
| Little CMS 2 | MIT | ✓ | – |
| sjpeg | Apache-2.0 | ✓ | – |
| libpng | PNG Reference Library License v2 | ✓ | – |
| zlib | zlib License | ✓ | – |
| libjpeg-turbo 2.1.5.1 | IJG ＋ BSD-3-Clause ＋ zlib | ✓ | – |
| APNG Disassembler | zlib License | ✓ | – |
| skcms | BSD-3-Clause | –（未ビルド） | – |

- `pljpegli.exe` は jpegli と highway、および Windows 標準の WIC／システム DLL のみに依存。
- すべて x64・静的リンク（`/MT`）。`cjpegli.exe` / `djpegli.exe` は `KERNEL32.dll` のみ、`pljpegli.exe` は `KERNEL32` / `ole32` / `SHELL32` / `USER32` のみに依存。
- ライセンス全文は `dist\licenses\`（メイン zip）／`dist-tools\licenses\`（jpegli-tools zip）と `THIRD_PARTY_NOTICES.md` を参照。
- `cjpegli.exe` / `djpegli.exe` は本家 jpegli の非公式ビルドとして `jpegli-tools-<上流バージョン>-<コミット>-unofficial-windows-x64.zip` に分離して配布する。`pljpegli.exe` のメイン zip には含まれない。

## サブモジュールとパス除去

- `jpegli\` は google/jpegli を固定コミットで参照した git サブモジュール（現在の上流バージョン・コミットは `jpegli-tools` zip の `VERSION.txt` を参照）。ソースはリポジトリに含めず、`build.ps1` が必要なサブモジュールだけを `--depth 1` で取得する。
- ビルド時は `pljpegli\trim_paths.cmake` を `CMAKE_PROJECT_INCLUDE` で libjpeg-turbo・jpegli・pljpegli の全 CMake 構成に注入し、MSVC の `/d1trimfile:<リポジトリルート>` を適用する。これにより `__FILE__` にビルド環境の絶対パスが残らない。
- `tests\make_testdata.py` は合成画像・合成 ICC・合成 EXIF（GPS 含む）・合成 XMP を生成し、外部の著作物に依存しない。JPEG には SOI 直後に APP1 XMP を挿入し、PNG には非圧縮 iTXt（`XML:com.adobe.xmp`）を挿入、TIFF には extratag 700 を付与する。BMP / GIF の小画像も生成する。
