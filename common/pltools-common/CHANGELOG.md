<!-- SPDX-License-Identifier: BSD-3-Clause -->
# 変更履歴

共通コアの公開ヘッダーと振る舞いの変更は SemVer に従います。ツールは固定コミットを
明示的に更新します。

## 0.10.3 - 2026-12-30

### 修正

- TIFF の ExifIFD に Interop IFD ポインタ（40965）だけが含まれる場合、
  IFD0 の ExifIFD ポインタ（34665）が再構築されず Interop が失われる不具合を
  修正。Interop ポインタを追加してから IFD0 の ExifIFD ポインタ要否を判定する
  ようにした。
- Interop のみの ExifIFD を持つ TIFF の回帰テストを追加。

## 0.10.2 - 2026-12-30

### 修正

- PNG の `eXIf` チャンクを JPEG APP1 の 65,533 バイト上限ではなく
  `kMaxExifBytes`（16 MiB）まで保持するようにした。これにより AVIF / JPEG XL /
  WebP / HEIF では 64KB 超の PNG EXIF も保持できる。16 MiB を超える場合は
  警告してスキップする。JPEG 出力では従来どおり APP1 上限でスキップする。
- 64KB 超の PNG eXIf を保持する回帰テストを追加。

## 0.10.1 - 2026-12-30

### 修正

- PNG の zlib 展開で、ハフマンブロックの先読みバイトが後続の非圧縮ブロックで
  失われる不具合を修正。非圧縮ブロックへ移る際に未消費の完全なバイトを
  読み戻すようにした。
- 動的ハフマンのコード長繰り返し（symbol 16）で直前の長さが 0 の場合に
  前回の非ゼロ長を使っていた不具合を修正。
- LZ77 の後方参照コピーで、`push_back` による再確保時の参照無効化を避ける
  よう 1 バイトずつ値を取り出して追加するようにした。
- TIFF の IPTC 抽出で、片方のタグが上限超過でももう片方の有効なタグ
  （34377 / 33723）を採用できるようにした。
- 上記の回帰テストを追加。

## 0.10.0 - 2026-12-30

### 追加

- PNG の XMP 抽出を `iTXt` に加えて `tEXt` と `zTXt`（zlib 圧縮）の
  `XML:com.adobe.xmp` にも対応させた。
- PNG の IPTC raw profile 抽出を `tEXt` と `zTXt` の `Raw profile type iptc` にも対応させた。
- 上記の単体テストを追加。

### 変更

- 圧縮 PNG テキスト XMP の破損警告を
  `compressed PNG text XMP is corrupted; XMP was skipped` に統一した。

## 0.9.0 - 2026-12-30

### 変更

- `ExtractMetadataFromJpegFile()` の Extended XMP 取得で、各セグメントの GUID・
  全長・オフセットの整合性と、標準 XMP に `HasExtendedXMP` と一致する GUID が
  あることを検証し、オフセット順に並べて返すようにした。不正なセグメントは
  標準 XMP のみ保持して警告する。
- 上記の検証・並べ替え・不整合ケースの単体テストを追加。

## 0.8.0 - 2026-12-30

### 追加

- `pl/iptc.h` に `ExtractIptcFromPngFile()` を追加。PNG の iTXt キーワード
  `Raw profile type iptc`（ImageMagick 形式の 16 進プロファイル、非圧縮または
  zlib 圧縮）から IPTC-NAA データを抽出する。上限は 16 MiB。
- PNG の raw profile IPTC の単体テストを追加。

## 0.7.0 - 2026-12-30

### 追加

- `pl/iptc.h` と IPTC モジュールを追加。JPEG の APP13 Photoshop IRB
  （8BIM 0x0404）とクラシック TIFF のタグ 34377 / 33723 から IPTC-NAA (IIM)
  データを抽出し、JPEG APP13 用の最小限の Photoshop IRB ペイロードを構築する。
  上限は 16 MiB、1 つの APP13 ペイロードは 65,533 バイトまで。
- IPTC モジュールの単体テストを追加。

## 0.6.0 - 2026-12-30

### 追加

- PNG の zlib 圧縮 iTXt XMP（`XML:com.adobe.xmp`）に対応。`plcommon` 内の
  最小限の zlib/DEFLATE 展開処理（`src/inflate.cc`）で展開し、上限 16 MiB で
  出力を制限する。展開結果が上限を超える場合は警告してスキップし、壊れた圧縮
  データは `compressed PNG iTXt XMP is corrupted; XMP was skipped` と警告する。
- 固定ハフマン・動的ハフマン・非圧縮ブロック・破損データに対する単体テストを追加。

### 変更

- PNG の圧縮 iTXt XMP を「非対応」としてスキップしていた挙動を廃止した。

## 0.5.0 - 2026-12-30

### 追加

- `pl/exif.h` に `FitXmpPacketByTrimmingPadding()` を追加。XMP パケットが
  上限を超える場合に、末尾の `<?xpacket end...?>` 直前のパディング空白だけを
  削って収める。内容は変更しない。
- `ExtractMetadataFromJpegFile()` に任意の `extended_xmp` 出力引数を追加。
  JPEG の Extended XMP APP1 セグメントを生のペイロードのまま取得でき、
  JPEG から JPEG へのバイトそのままの再格納に使える。省略時は従来どおり
  Extended XMP を警告して無視する。

### 変更

- 上記の XMP 補助処理の単体テストを追加。

## 0.4.0 - 2026-12-30

### 追加

- `pl/exif.h` に `ExtractExifFromTiffFile()` と `TiffExifStatus` を追加。
  クラシック TIFF の IFD を直接読み、IFD0 の未知タグ・Rating、
  ExifIFD / GPS / Interop の全タグ、MakerNote のバイト列を保持した
  EXIF APP1 ペイロードを構築する。画像構造タグと IFD1 サムネイルは除外する。
- 上限超過時は MakerNote → UserComment などの順で縮退し、`warnings` に理由を返す。
- BigTIFF や壊れた TIFF は `kUnsupported` / `kMalformed` を返し、呼び出し側で
  WIC 再構築へフォールバックできるようにした。

### 変更

- 上記の直接 TIFF 抽出に対する単体テストを追加。

## 0.3.0 - 2026-12-30

### 追加

- `pl/wic.h` を追加。WIC ピクセル形式のグレースケール・高ビット深度判定と、
  PNG/TIFF のヘッダーからグレースケール入力を判定する `ProbeWicGrayscaleHint()`
  を提供する。16bit BGRA/PBGR 系とパックド 10bit 形式も高ビット深度として扱う。
- `pl/job.h` を追加。同一バッチの入力と生成済み出力をパスおよびファイル ID で
  予約し、出力候補との衝突を判定する `OutputReservations` を提供する。
- `pl/exif.h` に `IsValidExifTiff()` / `IsValidExifPayload()` を追加。TIFF ヘッダー
  だけでなく IFD0 の範囲と次 IFD ポインターまで検証する。
- `pl/console.h` に `ShowMessageBox()` を追加。GUI 起動時の致命的エラー表示を
  共通化する。

### 変更

- 上記の共通ヘルパーに対する単体テストを追加。

## 0.2.1 - 2026-12-29

### 変更

- テキストファイルを LF に統一する `.gitattributes` を追加し、Windows / Unix の
  チェックアウトでスナップショットのハッシュが一致するようにした。
- 取り込みスクリプトを強化: リポジトリ専用ファイルの除外、書き込み前検証、
  危険な出力先の拒否、ローカルパスを pin に記録しないこと、公開 URL の検証。
- 検証スクリプトを強化: 必須ファイル、公開ヘッダー、パス形式、リポジトリ URL を
  検証するようにした。
- 取り込みスクリプトの自動テストを追加。
- GitHub Actions の CI、コントリビューション文書、セキュリティポリシーを追加。
- `.gitignore` とドキュメントのライセンス表示を整備。

## 0.2.0 - 2026-12-29

### 追加

- EXIF/XMP メタデータモジュール（`pl/exif.h`）を追加。JPEG/PNG/TIFF からの抽出、
  TIFF からの EXIF 再構築、JPEG マーカー検査、Orientation 取得を含む。
  従来のツール内コピーにあった関数をすべて共通コアへ移した。
- メタデータモジュールの単体テストを追加。

## 0.1.0 - 2026-12-29

### 追加

- 文字列・ファイル I/O・パス・出力名・原子的書き込みの基本ヘルパー。
- コンソール出力・ログ・進捗バー・進捗ウィンドウ。
- 固定コミットを取り込む同期スクリプトと、マニフェスト検証スクリプト。
- CTest による単体テスト。
