# 設定（`pljpegli.ini`）

`pljpegli.exe` と同じフォルダの `pljpegli.ini` を読み込みます。`#` / `;` で始まる行はコメントです。PhotoLab はオプションなしで exe を起動するため、この ini が設定の本体になります。コマンドライン引数は ini より優先されます。

## 設定項目

| キー | 既定値 | 説明 |
|---|---|---|
| `quality` | （未設定） | 画質 1〜100（libjpeg の quality に概ね対応）。`jpegli_quality_to_distance()` で距離に変換。90 は距離 1.0 相当。 |
| `distance` | `1.0` | Butteraugli 距離 0〜25。小さいほど高画質。1.0 = 視覚的にロスレス。`quality` と両方書いた場合は `quality` が優先。 |
| `chroma` | `444` | クロマサブサンプリング: `444`（最高画質・jpegli 既定）/ `440` / `422` / `420`（最小サイズ）。 |
| `progressive` | `2` | プログレッシブ段階 0〜2。0 = ベースライン（sequential）。 |
| `adaptive_quantization` | `true` | 適応量子化。通常は有効のまま。 |
| `keep_exif` | `true` | 元画像の EXIF を JPEG にコピー。TIFF はクラシック TIFF の IFD を直接解析し、IFD0 の未知タグ・Rating、ExifIFD / GPS / Interop の全タグ、MakerNote のバイト列を保持する（画像構造タグと IFD1 サムネイルは除く）。BigTIFF・解析失敗時は WIC 再構築にフォールバックして `note:` を出す。JPEG の APP1 上限（65,533 バイト）を超える場合は MakerNote → UserComment などの順で省略して `note:` を出す。 |
| `keep_icc` | `true` | 元画像の ICC プロファイルをそのまま埋め込む。 |
| `keep_xmp` | `true` | 元画像の XMP を JPEG APP1 セグメント（`http://ns.adobe.com/xap/1.0/\0` + XMP 本体）として埋め込む。XMP 本体 65,504 バイトまで。取得元は TIFF タグ 700、PNG の iTXt / tEXt / zTXt（`XML:com.adobe.xmp`、非圧縮・zlib 圧縮）、JPEG の標準 APP1 XMP。JPEG 入力の Extended XMP は生の APP1 として標準 XMP の直後へそのまま再格納する。65,504 バイト超はまず `<?xpacket end...?>` 直前のパディング空白だけを削って収め（`note:`）、それでも収まらない場合や壊れた PNG の圧縮テキスト XMP は警告してスキップする。BMP / GIF からは取得しない。 |
| `keep_iptc` | `true` | 元画像の IPTC-NAA（IIM）を JPEG の APP13 Photoshop IRB（8BIM 0x0404）として埋め込む。取得元は JPEG の APP13 Photoshop IRB、クラシック TIFF のタグ 34377 / 33723、PNG の iTXt / tEXt / zTXt `Raw profile type iptc`（非圧縮・zlib 圧縮の 16 進プロファイル）。1 つの APP13 に収まらない場合や IRB・プロファイルが壊れている場合は警告してスキップする。BMP / GIF からは取得しない。 |
| `outdir` | （空） | 出力先フォルダ。空 = 入力と同じフォルダ。環境変数（`%USERPROFILE%` など）展開可。相対パスは exe のフォルダ基準。存在しないフォルダは自動作成。 |
| `suffix` | `_jpegli` | 出力名に付ける接尾辞。PhotoLab の中間ファイル接尾辞（`temp_suffixes`）は常に除去してから付与。空にすると `元名.jpg`。パス区切り（`\` `/`）やファイル名に使えない文字（`: * ? " < > |`）は指定不可（ini では警告して無視、CLI ではエラー）。 |
| `temp_suffixes` | `_DxO, _openWith` | PhotoLab の中間ファイルと判定する接尾辞（カンマ・セミコロン・空白区切り、大文字小文字区別なし、長いものから照合）。ここに書いた一覧が既定値を置き換える。例: `temp_suffixes=_DxO, _openWith, _NewSuffix`。 |
| `overwrite` | `true` | 既存の出力ファイルを上書きする。`false` なら `-1`, `-2` … と連番を付ける（競合時は置換せずリトライ）。`true` でも既存ファイルが別プロセスに開かれている・読み取り専用等で置き換えできない場合は、短いリトライ後に `-1`, `-2` … の別名で保存して `note:` を出す（既存ファイルは変更しない）。同じ実行内の別入力や生成済み出力とは衝突させず、常に別名へ退避する。 |
| `delete_temp` | `true` | `temp_suffixes` に一致する中間ファイルを正常エンコード後に削除する。 |
| `log` | `true` | `%LOCALAPPDATA%\pljpegli\pljpegli.log` に追記（2MB を超えたら `.old` にローテーション）。 |
| `gui_errors` | `true` | コンソールなしで起動されたとき、エラーをメッセージボックスで表示する。 |
| `progress` | `true` | 進捗表示を有効にする。コンソールあり（ターミナル実行）の場合は 2 つ以上の入力で 1 行の進捗バー（例: `[##########----------]  50% ( 5/10)`）を表示（リダイレクト時は非表示）。コンソールがなく、標準出力・標準エラーがパイプやファイルへリダイレクトされていない場合（PhotoLab 起動時など）のみ、小さな最前面の進捗ウィンドウを表示し、1 ファイルでもアニメーションする不定形バーを出す（全ファイル完了で自動的に閉じる）。`--quiet` で無効。ログファイルには書かない。CLI の `--no-progress` でも無効にできる。 |
| `jobs` | `0` | 同時に処理する入力ファイル数。`0` は自動（既定。論理 CPU 数・上限 4・入力件数のうち最も小さい値）、`1` は逐次実行、2 以上は明示指定。複数入力のデコードとエンコードを並列化し、`pljpegli` 自体は画像単位の内部スレッドを持たない。CLI の `--jobs N` で上書きできる。 |

## おすすめ設定の目安

- **画質優先（既定）**: `distance=1.0`, `chroma=444`, `progressive=2`
- **写真配布用にサイズを抑えたい**: `distance=1.0`（または `quality=90`）, `chroma=420` → 既定より約 10〜20% 小さい（画像による。8.4MP の参考値では約 13% 減、写真サンプルでは約 20% 減）
- **さらに高画質**: `quality=95`, `chroma=444`（または `chroma=420`）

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

## 制限事項・補足

- 保持するメタデータは **ICC プロファイル・EXIF・XMP・IPTC** です。IPTC は JPEG APP13 Photoshop IRB（8BIM 0x0404）、クラシック TIFF のタグ 34377 / 33723、PNG の raw profile（`Raw profile type iptc`）から取得し、JPEG の APP13 Photoshop IRB として格納します。JUMBF / JPEG コメント / その他の PNG テキストチャンクはコピーしません。
- XMP の取得は、TIFF はタグ 700（WIC で取れなければクラシック TIFF の IFD0 を直接解析）、PNG は iTXt / tEXt / zTXt の `XML:com.adobe.xmp`（非圧縮・zlib 圧縮）、JPEG は標準 APP1 XMP です。JPEG 入力の Extended XMP は標準 XMP がある場合に限り、生の APP1 セグメントとして出力 JPEG へそのまま保持します。PNG の圧縮テキスト（iTXt / zTXt）は zlib で展開して保持し、壊れている場合は警告を出してスキップします。BMP / GIF 入力には EXIF / XMP / IPTC はありません（ICC は WIC が返す場合のみ保持）。
- 出力 JPEG のマーカー順は ICC（APP2）→ XMP（APP1、Extended XMP を含む）→ EXIF（APP1）→ IPTC（APP13）です。XMP 本体が 65,504 バイトを超える場合は、まずパディング空白を削って収め、それでも収まらない場合だけ警告してスキップします。
- pljpegli は XYB モードには対応していません（通常の YCbCr JPEG のみ）。XYB が必要な場合は本家 `cjpegli.exe --xyb` を直接使ってください（ただし XYB を正しく表示できるデコーダは限られます）。
- 色変換は行いません。出力 JPEG の色は PhotoLab のエクスポート設定（埋め込まれる ICC）に依存します。
- JPEG を入力にすると再圧縮になります（非可逆）。PhotoLab からは TIFF または PNG を渡してください。
- アルファチャンネル付きの PNG/TIFF は、アルファを合成せずに破棄して RGB としてエンコードします。
- JPEG の APP1 に収まらない EXIF（65,533 バイト超）は、TIFF 入力では MakerNote などから省略し、それでも収まらない場合や PNG eXIf の場合は EXIF 全体をスキップします。
- メタデータの警告（`note:`）はコンソールと `%LOCALAPPDATA%\pljpegli\pljpegli.log` に記録されます。
- PNG の圧縮テキスト XMP（iTXt / zTXt）は zlib で展開して保持します。展開結果が 16 MiB を超える場合や壊れている場合は警告してスキップします。
- 260 文字を超える長いパスは未対応です（Windows の `longPathAware` 未対応）。
- libjpeg-turbo は NASM なしでビルドしているため SIMD 無効です。これは `cjpegli.exe` の JPEG **入力デコード**のみに影響し、PNG 入力やエンコード性能には影響しません（`pljpegli.exe` は WIC でデコードします）。
- Windows x64 のみ対応です（ARM64 は未対応）。
- jpegli 本体のソースは無改造です。ビルド時に zlib の CMake が `third_party/zlib/zconf.h` を `zconf.h.included` にリネームしますが、これは zlib 側 CMake の標準動作で、`build.ps1` はビルド後に元へ戻します。
- ログには処理したファイルのフルパスが記録されます（`%LOCALAPPDATA%\pljpegli\pljpegli.log`、ローカル専用）。
