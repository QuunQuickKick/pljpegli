# 使い方

`pljpegli.exe` は、DxO PhotoLab 9 の「アプリケーションへエクスポート」から渡された画像を jpegli で JPEG に変換するツールです。TIFF（8/16bit）・PNG（8/16bit）・JPEG・BMP・GIF を Windows 標準の WIC で読み、ICC プロファイル・EXIF・XMP・IPTC を保持したままエンコードします。

## なぜ `pljpegli.exe` が必要か

- 本家 `cjpegli.exe` は **TIFF を読めません**（PNG/JPEG/PNM 等のみ）。
- PhotoLab の「アプリケーションへエクスポート」は、編集結果を中間ファイル（**TIFF 8/16bit**、JPEG、DNG など）として元画像の隣に書き出し、そのパスを引用符付きで外部アプリに渡します。PhotoLab 9 では中間ファイル名は **`元名_DxO.tif`** です（一部のバージョン・経路では `元名_openWith.tif`）。
- 画質を最優先するなら PhotoLab からは **16bit TIFF** を渡すのが最適ですが、`cjpegli.exe` では読めないため、WIC でデコードして libjpegli に直接渡す `pljpegli.exe` を用意しました。
  - 16bit 入力は 16bit のまま jpegli に渡します（8bit に丸めません）。
  - ICC プロファイルは色変換せずそのまま JPEG に埋め込みます（sRGB / Adobe RGB / Display P3 / ProPhoto など何でも可）。
  - EXIF（カメラ・レンズ・露出・撮影日時・著作権・GPS など）を保持します。
  - XMP（TIFF タグ 700 / PNG の iTXt（非圧縮・zlib 圧縮）/ JPEG の標準 APP1 XMP）を JPEG APP1 セグメントとして保持します。
  - IPTC（JPEG の APP13 Photoshop IRB / TIFF タグ 34377・33723）を JPEG の APP13 Photoshop IRB（8BIM 0x0404）として保持します。
  - PhotoLab が渡す `"パス"` 形式の引数（スペースや日本語を含むパス、複数ファイル）に対応します。

## DxO PhotoLab 9 での設定手順

1. Releases の zip を展開するか `build.ps1` で `dist` フォルダを作成し、任意の場所に置きます（例: `C:\Tools\jpegli\`）。`pljpegli.exe` と `pljpegli.ini` は同じフォルダに置いたままにしてください。
2. PhotoLab 9 を起動します。
3. 画像を選択し、メニュー **「画像」→「エクスポート」→「アプリケーション…」**（英語 UI: **Image → Export to → Application…**）を選びます（右クリック → エクスポート → アプリケーション… でも可）。
4. 「Export to Application」ダイアログで **「参照 / Browse」** をクリックし、`pljpegli.exe` を選択します。
5. エクスポート設定を行います。
   - **形式（Format）: TIFF**
   - **ビット深度: 16 ビット** を推奨（8 ビットでも動作します）
   - **圧縮**: 「なし」「ZIP（Deflate）」「LZW」のいずれも WIC で読めます（PackBits も可）。お好みで。
   - **カラープロファイル**: 埋め込む設定にしてください（sRGB / Adobe RGB / 作業用プロファイルなど。pljpegli は変換せずそのまま保持します）。
   - **メタデータ**: EXIF を含める設定にしてください。
   - 解像度・リサイズ・ウォーターマークなどはお好みで。
6. 「エクスポート」を実行します。
   - PhotoLab が元画像と同じフォルダに `元名_DxO.tif` を作成します。
   - 続けて `pljpegli.exe` が起動し、同じフォルダに `元名_jpegli.jpg` を生成します。
   - 正常終了後、中間ファイル `元名_DxO.tif` は自動削除されます。
   - 例: `NZ6_1222.ARW` → `NZ6_1222_DxO.tif` → **`NZ6_1222_jpegli.jpg`**
7. 出力された JPEG は PhotoLab のカタログにも表示されます。ICC プロファイル・EXIF・XMP・IPTC が入っているので、そのまま閲覧・共有・現像に使えます。

### 注意点

- 進捗表示は実行環境によって切り替わります（不要な場合は `--no-progress` または `pljpegli.ini` の `progress=false`、`--quiet` で無効化）。
  - ターミナルから 2 つ以上のファイルをまとめて処理したとき: コンソールに `[##########----------]  50% ( 5/10)` のようなファイル単位の進捗バーを 1 行で更新表示（リダイレクト時は表示されません）。
  - PhotoLab から起動されたとき（コンソールなし）: 小さな最前面の進捗ウィンドウ（タイトル `pljpegli <version>`）を表示し、全ファイル完了で自動的に閉じます。1 ファイルだけの場合も表示され、処理中はアニメーションする不定形バーになります。標準出力・標準エラーがパイプやファイルへリダイレクトされている場合（CI など）は表示されません。
- 形式に **JPEG** を選ぶと「PhotoLab の JPEG 圧縮 → jpegli で再圧縮」となり世代劣化します。**TIFF（できれば 16bit）を渡してください**。PNG を選べる場合も PNG で構いません。
- 形式に **DNG** や「元ファイル（未処理）」を選ぶと、pljpegli は読めずエラーメッセージを表示します（WIC が RAW/DNG を解釈できないため）。TIFF / PNG / JPEG を選んでください。
- 中間ファイルは元画像の隣に作られるため、書き込み権限のあるフォルダで使用してください。
- 出力ファイル名を `元名.jpg` にしたい場合は `pljpegli.ini` の `suffix=` を空にしてください（既存の同名ファイルを上書きする可能性があるので注意）。
- `overwrite=true`（既定）でも、既存の出力ファイルが別のアプリで開かれている・読み取り専用になっているなどで置き換えられない場合は、エラーにせず `-1`, `-2` … を付けた別名（例: `NZ6_0018_jpegli-1.jpg`）で保存し、`note:` をログに出します。既存ファイルはそのまま残ります。不要な別名ファイルが増えないよう、出力ファイルを開いたままにせず、再エクスポート前に確認してください。
- 中間ファイルを残したい場合は `delete_temp=false` にしてください。
- **`delete_temp=true`（既定）は `temp_suffixes` に一致するファイルを削除します。** 通常の写真ファイルでも、名前が `_DxO` / `_openWith`、または ini や `--temp-suffix` で追加した接尾辞で終わっていると中間ファイルとみなされ、エンコード成功後に削除されます。心当たりがある場合は `delete_temp=false` または `--keep-temp` を使用してください。
- 出力先を分けたい場合は `outdir=D:\Export\JPEG` のように指定してください。
- XMP は JPEG の APP1 セグメントに格納します。1 セグメントの上限（XMP 本体 65,504 バイト）を超える場合は、まず `<?xpacket end...?>` 直前のパディング空白だけを削り、それでも収まらないときは警告（`note:`）を出してスキップします。JPEG 入力の Extended XMP は、標準 XMP がある場合に限り標準 XMP の直後へそのまま再格納します。PNG の圧縮テキスト XMP（iTXt / zTXt）は zlib で展開して保持します（壊れている場合は警告してスキップ）。BMP / GIF 入力には XMP はありません。
- ログ `%LOCALAPPDATA%\pljpegli\pljpegli.log` には処理したファイルのフルパスが記録されます（ローカル専用）。
- アルファチャンネル付きの PNG/TIFF は、アルファを合成せずに破棄して RGB としてエンコードします。
- エラー時、PhotoLab から起動された場合（コンソールなし）はメッセージボックスを表示し、`%LOCALAPPDATA%\pljpegli\pljpegli.log` に記録します。
- このツールは PhotoLab 本体・設定・カタログには一切書き込みません。PhotoLab への登録は上記ダイアログの「参照」で exe を選ぶだけです。

## コマンドラインでの使い方

```powershell
# 既定設定でエンコード（photo.tif -> photo_jpegli.jpg）
.\dist\pljpegli.exe photo.tif

# 出力先と接尾辞を指定、4:2:0、quality 92
.\dist\pljpegli.exe -o D:\Export --suffix "" -q 92 --chroma 420 photo.tif

# PhotoLab 9 の中間ファイルを想定（NZ6_1222_DxO.tif -> NZ6_1222_jpegli.jpg、中間ファイル削除）
.\dist\pljpegli.exe NZ6_1222_DxO.tif

# 旧形式の中間ファイル名（IMG_0001_openWith.tif -> IMG_0001_jpegli.jpg）も同様
.\dist\pljpegli.exe IMG_0001_openWith.tif

# 中間ファイルを残す / EXIF・ICC・XMP を入れない / 上書きしない
.\dist\pljpegli.exe --keep-temp --no-exif --no-icc --no-xmp --no-overwrite photo.tif

# ヘルプ・バージョン
.\dist\pljpegli.exe --help
.\dist\pljpegli.exe --version
```

### オプション一覧

| オプション | 説明 |
|---|---|
| `-q, --quality N` | 画質 1〜100（距離に変換。90 は距離 1.0 相当） |
| `-d, --distance D` | Butteraugli 距離 0〜25（小さいほど高画質、既定 1.0） |
| `--chroma 444\|440\|422\|420` | クロマサブサンプリング（既定 444） |
| `-p, --progressive N` | プログレッシブ段階 0〜2（既定 2） |
| `--no-adaptive-quantization` | 適応量子化を無効化 |
| `--no-exif` / `--no-icc` / `--no-xmp` / `--no-iptc` | EXIF / ICC / XMP / IPTC を埋め込まない |
| `-o, --out DIR` | 出力先ディレクトリ（既定: 入力と同じフォルダ） |
| `--suffix STR` | 出力名に付ける接尾辞（既定 `_jpegli`）。パス区切りや不正なファイル名文字は指定不可 |
| `--temp-suffix STR` | 中間ファイル接尾辞を追加（複数回指定可） |
| `--overwrite` / `--no-overwrite` | 既存出力を上書き（既定）／連番 `-1`, `-2` … を付ける |
| `--delete-temp` / `--keep-temp` | 中間ファイルを削除（既定）／残す |
| `--jobs N` | 同時に処理する入力ファイル数（既定 `0` = 自動、`1` = 逐次） |
| `--config PATH` | 既定の `pljpegli.ini` の代わりに指定ファイルを読む |
| `--quiet` / `--verbose` | 出力を抑制／詳細表示 |
| `--no-gui` | エラー時もメッセージボックスを出さない |
| `--no-progress` | 進捗バー／進捗ウィンドウを表示しない（ini の `progress=false` と同じ。`--quiet` でも無効） |
| `-h, --help` / `--version` | ヘルプ／バージョン表示 |

終了コード: `0` 成功、`1` 処理エラー、`2` 引数・設定エラー。

### 中間ファイル接尾辞のカスタマイズ（互換性）

PhotoLab が将来別の接尾辞（例: `_NewSuffix`）を使うようになった場合でも、再ビルドせずに `pljpegli.ini` だけで対応できます。

```ini
# 既定値 "_DxO, _openWith" を置き換える（カンマ・セミコロン・空白区切り）
temp_suffixes=_DxO, _openWith, _NewSuffix
```

- 照合は大文字小文字を区別せず、ファイル名（拡張子を除いた部分）の末尾で行います。`_NewSuffix_openWith` のように入れ子になっていても順に除去されます。
- `temp_suffixes` に一致するファイルは中間ファイルとして扱われ、出力名から接尾辞が除かれ、`delete_temp=true` なら正常エンコード後に削除されます。
- コマンドラインから追加する場合は `--temp-suffix _NewSuffix` を使います（ini の一覧に追記されます。複数回指定可）。

### フォーマットごとのメタデータ対応

| 入力形式 | ICC | EXIF | XMP | IPTC |
|---|---|---|---|---|
| **TIFF**（8/16bit、先頭フレーム） | WIC のカラープロファイル（空なら WIC 経由でタグ 34675） | クラシック TIFF の IFD を直接解析して APP1 を構築（IFD0 の未知タグ・Rating、ExifIFD / GPS / Interop、MakerNote を保持。画像構造タグと IFD1 サムネイルは除く。BigTIFF・解析失敗時は WIC 再構築。65,533 バイト超は MakerNote などから省略して `note:`） | タグ 700（WIC、取れなければクラシック TIFF の IFD0 を直接解析。リトル／ビッグ両対応） | タグ 34377（Photoshop IRB）または 33723（IPTC-NAA） |
| **PNG**（8/16bit） | WIC（空なら WIC 経由で iCCP） | `eXIf` チャンク（16 MiB まで読み込み、JPEG 出力は APP1 65,533 バイトまで） | `iTXt` / `tEXt` / `zTXt` の `XML:com.adobe.xmp`（非圧縮・zlib 圧縮。壊れた圧縮や展開後の上限超過は警告してスキップ） | `iTXt` / `tEXt` / `zTXt` の `Raw profile type iptc`（非圧縮・zlib 圧縮） |
| **JPEG** | WIC（APP2） | APP1 `Exif\0\0`（最初の 1 つ） | APP1 標準 XMP（最初の 1 つ）と Extended XMP セグメント（標準 XMP がある場合）。Extended XMP は生の APP1 のまま再格納 | APP13 Photoshop IRB（8BIM 0x0404） |
| **BMP** | WIC が返す場合のみ（V5 埋め込みプロファイル） | なし | なし | なし |
| **GIF** | WIC が返す場合のみ（通常なし） | なし | なし（XMP DataXMP 拡張は非対応） | なし |

- 出力 JPEG では、ICC を APP2、XMP を APP1（`http://ns.adobe.com/xap/1.0/\0` + XMP 本体、上限 65,504 バイト）、EXIF を APP1（`Exif\0\0` + TIFF）、IPTC を APP13（`Photoshop 3.0\0` + 8BIM 0x0404）に格納します。マーカー順は ICC → XMP → EXIF → IPTC です。
- JUMBF / JPEG コメント / 保持対象以外の PNG テキストチャンクは保持しません。
- 壊れた・巨大なメタデータは警告（`note:`）を出してスキップし、画像本体のエンコードは続行します。

## 本家ツール（別配布 `jpegli-tools`）の使い方

`cjpegli.exe` / `djpegli.exe` はメイン zip には含まれず、`jpegli-tools-<上流バージョン>-<コミット>-unofficial-windows-x64.zip` に同梱されています（非公式ビルド）。展開したフォルダで実行してください。

```powershell
.\cjpegli.exe input.png output.jpg -q 90 --chroma_subsampling 420
.\cjpegli.exe input.jpg output.jpg -d 1.0 --chroma_subsampling 444
.\djpegli.exe input.jpg output.png --bitdepth=16
```

上流のバージョン・コミット・日付は tools zip 内の `VERSION.txt`、使い方とライセンスは tools zip 内の `README.md` を参照してください。

## トラブルシューティング

- **PhotoLab でエクスポートしても何も起きない / エラーが出る**: `%LOCALAPPDATA%\pljpegli\pljpegli.log` を確認してください。PhotoLab から起動された場合はエラー時にメッセージボックスも表示されます。
- **「cannot decode image」と出る**: エクスポート形式が DNG・RAW・「元ファイル（未処理）」になっていないか確認し、TIFF / PNG / JPEG に変更してください。
- **出力が元画像と同じフォルダに出て困る**: `pljpegli.ini` の `outdir=` に出力先フォルダを指定してください。
- **既存の `_jpegli.jpg` を上書きしたくない**: `overwrite=false` にしてください。
- **中間の `_DxO.tif` を残したい**: `delete_temp=false` にしてください。
- **以前のバージョンで作られた `元名_DxO.tif` が残っている**: 旧版は `_DxO` を中間ファイルと認識していませんでした。新版に差し替えて再エクスポートすると `元名_jpegli.jpg` が作られ、`元名_DxO.tif` は削除されます。旧版が作った `元名_DxO_jpegli.jpg` は不要であれば手動で削除してください。
- **ICC プロファイルが出力に入らない**: PhotoLab のエクスポート設定でカラープロファイルを埋め込むようにしてください（ログの `ICC no` は元 TIFF に ICC が無いことを示します）。
- **XMP が出力に含まれない**: ログに `note:` が出ていないか確認してください。パディングを削っても 65,504 バイトを超える XMP や、壊れた PNG の圧縮テキスト XMP は警告してスキップします。BMP / GIF 入力には XMP がありません。`--no-xmp` や `keep_xmp=false` が指定されていないかも確認してください。
- **IPTC が出力に含まれない**: ログに `note:` が出ていないか確認してください。1 つの APP13 に収まらない IPTC や壊れた IRB・プロファイルは警告してスキップします。BMP / GIF 入力には IPTC がありません。`--no-iptc` や `keep_iptc=false` が指定されていないかも確認してください。
