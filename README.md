# waltzkin

同じシーンをCPUパストレーシングとD3D11ラスタライズで描画し、見た目を比較できるWindows向けレンダラーです。

比較シーンは左から白・18%グレー・黒・クローム、上からラフネス0.10・0.50・0.90の4列×3行です。両方式でカメラ、BRDF、HDRIの背景、表示変換を共有します。ラスタ版は指向性ライトと球の影を評価し、HDRIから事前計算した環境光を使います。パストレ版では球同士の間接反射も有効にできます。

## 開発方針

CPU パストレーサーを、ラスタライズの近似精度を測るためのリファレンスとして開発します。Ground Truth と呼ぶ範囲は、光学モデルと測定条件を明示し、数値検証した範囲に限ります。

- 材質ごとに光学的な仮定、根拠となる論文、実装上の近似を記録します。ガラスでは幾何光学、非偏光、GGX 分布と Smith Random Walk を前提とします。
- 解析解、エネルギー収支、白色炉試験、屈折率を考慮した相反性を確認します。サンプル数と乱数シードを変え、統計的なばらつきと推定量の偏りを区別します。
- 他レンダラーとの比較では、材質、照明、深度、画角、解像度を揃え、デノイズや表示変換前の成分を優先します。差が残る場合は条件と未解決点を記録し、見た目だけを合わせる補正は加えません。

### 静的メッシュ（CPU パストレ）

初回ビルド前に Visual Studio 2022 Community の C++ CMake ツールを用意し、リポジトリ直下で [` .\setup-mesh.ps1`](setup-mesh.ps1) を実行します。[Assimp 6.0.4](https://github.com/assimp/assimp/tree/v6.0.4) を取得し、SHA-256 を照合して build 内に静的ライブラリを作成します。バイナリ配布時は [Assimp のライセンス](https://github.com/assimp/assimp/blob/v6.0.4/LICENSE) と同梱依存物の条件を確認してください。通常ビルド後、`.\tests\mesh.cmd` で5形式の読み込みと交差判定を検証できます。

モデル JSON に `meshes` を指定すると PLY、FBX、glTF、GLB、OBJ の静的な形状を読み込みます。信頼できるローカルファイルを使用してください。`assets/user/models/sample.json` の例です。

```json
{
  "name": "Sample",
  "meshes": [
    {"file": "../meshes/sample.ply", "material": "glass.glass-0", "center": [0,0,0], "radius": 3.75}
  ]
}
```

`file` は JSON 基準です。ノード変換後の境界ボックスの中心を `center` に合わせ、最遠頂点までの距離が `radius` になるよう均一に拡縮します。ファイル内の材質パラメーターは使わず、面に割り当てられたスロットと幾何法線を使います。UV、テクスチャ、頂点法線、アニメーション、同じセット内での `spheres` との混在、ラスタ描画には未対応です。透過には閉じた非交差の形状を使い、カメラは外側に置いてください。

閉じたメッシュの白色炉測定には通常ビルド後に `.\tests\mesh_furnace.cmd "メッシュの絶対パス"` を実行します。任意の第2引数は内部レイのオフセット倍率（既定値 1）です。結果は[Dragon の測定記録](docs/research/dragon.md)を参照してください。終了コード 0 は測定の正常終了を表し、精度の合格判定は行いません。

### ガラスの検証

通常ビルド後の `.\tests\compare_spheres.cmd` は一時 PLY を生成し、解析球と4段階のメッシュ球で輪郭、出射方向、光路長、吸収、白色炉応答を比較します。[測定結果と対象経路](docs/research/dragon.md#解析球とメッシュ球の比較2026-12-13)を参照してください。

リポジトリ直下で順に実行します。テストはビルド済みのオブジェクトを再利用し、ユーザーの HDRI や外部レンダラーを必要としません。

```powershell
.\run.cmd --build-only
.\tests\glass_furnace.cmd
```

[ガラスのテスト](tests/glass_furnace.cpp) は Fresnel の正面反射と全反射、半球平均と角度帯別の透過の相反性、白色炉での球のエネルギー収支、出口の光源サンプリングを検証します。[Colored Glass](assets/builtin/models/spheres.json) の4色についても、内部反射を含む吸収と RGB 間の光路長の整合性を調べます。終了コード 0 が合格です。[測定条件と限界](docs/research/arnold-transmission.md)を参照してください。

## 起動

Visual Studio 2022 CommunityのC++デスクトップ開発ツールを使います。別の場所にインストールした場合は、`run.cmd` 内の `vcvars64.bat` のパスを変更してください。

照明プリセットファイルは `assets/settings.json` の `lightingFile` で指定します。未指定時は `assets/user/lighting.json` を読み込みます。設定と HDRI・LightData の相対パスは `assets/` が基準です。`assets/user/`、`assets/environments/`、`assets/truehdri/` は Git 管理対象外です。

HDRIの変換結果、ラスタ用の事前積分済み環境光、BRDF LUTは `build/render-cache/` に保存し、次回の起動でも再利用します。元HDRIのパス・サイズ・更新日時が変わると、新しい変換結果を生成します。アプリ内で初めて選んだ環境はバックグラウンドで準備し、同じ起動中は準備済みの環境を再利用します。

```json
[
  {
    "id": "studio",
    "name": "Studio",
    "hdr": "environments/studio.hdr",
    "cameraEV": 10.295
  }
]
```

- `id` は空白を含まない一意の識別子、`name` は画面に表示する名前です。ファイルの相対パスは `assets/` を基準にします。
- `hdr` は線形sRGBの2:1緯度経度パノラマをRadiance RGBE形式で指定します。
- `unitLuminance` はHDRIの線形値1.0に対応する輝度（cd/m²）です。省略時は1000です。読み込み時に `unitLuminance / 1000` を掛けてL1000に揃えます。
- `lightData` は任意の指向性ライト用CSVです。TrueHDRIのLightData互換形式を使います。クリップ済みHDRIに対応するCSVを指定すると、切り出した光を別のライトとして加えます。
- `cameraEV` は環境ごとの基準露出です。省略時は10.295で、初期表示の Stops は `10.295 - cameraEV` から求めます。起動時は先頭から読み込み可能な環境を選びます。
- `yawDegrees` と `pitchDegrees` は、ワールド方向から HDRI 内の方向を求めるときの回転オフセットです。省略時はそれぞれ0度です。背景と環境光はこの回転で参照し、`lightData` の方向は逆変換でワールド空間に合わせます。環境を切り替えてもカメラと球の配置は維持します。Maya Lookdev、Blender Lookdev、Mitsuba Lookdev の `assetRoot` にこの資産ルートを指定し、各ツールの `lightingFile` を省略すれば、同じ `user/lighting.json` を使えます。軸の変換は各ツールで行います。

VS Codeでは **Ctrl+Shift+B**、PowerShellでは `.\run.cmd` でビルドして起動します。ビルドだけなら `.\run.cmd --build-only` です。実行ファイルは `build/waltzkin.exe` に生成されます。

## 操作と表示

**Renderer → Models** で Spheres またはユーザーモデルを選ぶと初期材質が自動適用されます。Spheres は **Materials → Preset** で Standard、Metal、Glass、Colored Glass を切り替えられます。候補が1つのモデルでも Preset 欄は残り、選択中の名前をグレーアウトして表示します。照明は **Lighting** で選びます。起動中はモデルごとに選択中のプリセットを記憶します。材質変更で集積をリセットし、メッシュと BVH は再利用します。12球の既定の **Standard** は白・灰・黒・クローム、**Metal** は金・銀・銅・クロムです。この2種類の粗さは上から 0.1、0.5、0.9 です。Metal の色は実測データから算出しています。

**Renderer** の **Shadows** で、指向性ライトによる球同士の影をラスタとパストレで切り替えます。既定はオンです。

- **Alt＋左ドラッグ**で回転、**Alt＋中ドラッグ**で平行移動、**Alt＋右ドラッグ**でドリー。
- 起動時はパストレで表示します。**Renderer** の **Raster preview** をオンにするとラスタに切り替わります。視点とパストレの設定が同じなら、切り替えても集積を再利用します。
- **Renderer → Lighting** で、JSON に登録した照明プリセットを切り替えます。HDRI（背景表示と環境光）、指向性ライト、基準露出が切り替わり、パストレは集積をやり直します。
- ラスタ表示中は **Rasterization** の **Specular IBL** で **Split-Sum**、**Filtered**、**Precomputed** を選べます。既定は **Split-Sum** です。Filtered の **Samples** は4・8・16・32・64から選べ、**Mip Bias** の初期値は −1.0 です。Precomputed の **Lobes** では、起動時に求めた1・2・4・8ローブの近似を切り替えられます。Precomputed 選択時の初期値は4ローブです。
- **Path Tracing** の **Sample limits** で **Camera AA** を4・16・64本から選べます。既定は4本です。ピクセルを格子状に分け、集積パスごとに各区画内のカメラレイの位置を変えます。総 spp の既定値は Direct Diffuse が16、Direct Specular が32、Indirect Diffuse と Indirect Specular が256です。16〜4096 sppを2倍刻みで選べます。総 spp をカメラレイに分配するため、64本を選ぶと各成分の下限は64 sppになります。**Inter-object bounces** は既定でオフです。
- パストレ中に視点を動かすと、新しい視点の低解像度プレビューが表示されます。Skybox は操作中も GPU で表示領域の解像度で描画します。操作を止めると、球を外れたカメラレイの方向から Skybox の色を読み、球と同じカメラ AA で集積します。Skybox の表示切り替えには既存の集積を使います。
- 静止時の Skybox は、画面の1ピクセルが覆う HDRI の範囲を使って、拡大時はバイキュービック、縮小時はバイリニアと mip 間補間で読みます。mip bias は 0 です。
- **Post Process** の **Exposure** と **Soft Clip** は、見出しのチェックボックスで適用を切り替えます。Soft Clip は既定でオン、Knee は 0.8 です。**Camera EV**、**Stops**、**Multiplier** は同じ露出を連動して編集する欄です。**Reset** で現在の環境の基準露出と Soft Clip の既定値に戻します。
- **Debug** では Diffuse と Specular の適用をそれぞれ切り替え、展開すると Direct と Indirect を個別に選べます。親をオフにすると子の設定を保持したままグレーアウトします。Direct Specular では D、F、V も確認できます。Post Process と Debug の変更では既存の集積を使います。

- **Path Tracing → Metal scattering** は不透明な金属の Direct / Indirect Specular に適用されます。既定は **Kulla-Conty** です。**Smith random walk** は GGX の単一散乱を解析的に評価し、微小面での2回目以降の反射を確率的に積分します。低 spp では輝点が残る場合があります。球同士の反射設定とは独立です。ラスタとガラスの散乱モデルは変わりません。

## 開発用の操作窓口

waltzkinのウィンドウを開いた状態で、リポジトリのルートから `control.ps1` を実行できます。

```powershell
.\control.ps1 status
.\control.ps1 models spheres
.\control.ps1 preset metal
.\control.ps1 assign "2 metal.gold-10"
.\control.ps1 materials dielectric.gray-50
.\control.ps1 materials off
.\control.ps1 materials reset
.\control.ps1 metalms smith
.\control.ps1 metalms kulla
.\control.ps1 section rasterization
.\control.ps1 section 'rasterization closed'
.\control.ps1 raster
.\control.ps1 environment studio
.\control.ps1 mask 5
.\control.ps1 exposure -4.5
.\control.ps1 knee 0.8
.\control.ps1 softclip 1
.\control.ps1 denoise 1
.\control.ps1 skybox 0
.\control.ps1 fov 50
.\control.ps1 resolution '900 900'
.\control.ps1 capture
.\control.ps1 path
.\control.ps1 capture 32
.\control.ps1 samples '2 128'
```

`mask` は16進数で、1はDirect Diffuse、2はDirect Specular、4はIndirect Diffuse、8はIndirect Specularです。変更はパネルにも反映されます。コマンドは一つずつ実行し、応答を待ちます。

`samples` の引数は成分番号と上限を空白で区切った文字列です。成分番号は Direct Diffuse から順に0、1、2、3です。上の例では Indirect Diffuse の上限を128 sppに設定します。

`capture` は描画ウィンドウの画像を `build/viewport.bmp` に上書き保存します。CPUパストレでは引数で最低サンプル数を指定できます。コマンドと応答も `build/` 内だけでやり取りします。

操作は別ウィンドウの **Settings** にまとまっています。閉じたパネルは描画ウィンドウで **F2** を押すと再表示できます。

**Path Tracing → Denoise Beauty (OIDN)** は、集積完了後の HDR Beauty を CPU でデノイズします。
[Open Image Denoise の Windows x64 パッケージ](https://github.com/RenderKit/oidn/releases)を使う場合は、
パッケージの `include/` と `bin/` を `build/oidn/` に配置してからビルドしてください。
OIDN が使えない環境では、集積した画像をそのまま表示します。

`section` は指定した見出しの開閉状態を返します。見出し名に `open` または `closed` を続けると状態を変更し、次回起動時にも反映します。

## ソース構成

- `src/main.cpp`：シーン、CPU側の光輸送、集積、カメラ操作。
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/environment.cpp`：Radiance HDRの読み込みと環境光の参照。
- `src/viewport.cpp`：D3D11のSkybox、球との合成、SDRの表示変換。
- `src/viewport.hlsl`：Skybox、球のラスタライズ用シェーダー、共通のSDR表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D11バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。

パストレでは金属の正面反射率とエッジの色から [Gulbrandsen の式](https://jcgt.org/published/0003/04/03/) で複素 IOR を導出し、導体のフレネル式で反射率を評価します。ラスタでは `edgeTint` を使わず、正面反射率を使って Schlick 近似を行います。

## モデルプリセットの追加

[Spheres](assets/builtin/models/spheres.json) は形状、配置、各球の `materialSlot` と、モデル固有の `materialPresets` をまとめて定義します。プリセットのキーがモデル内の ID です。各プリセットの `name` は表示名で、`assignments` は全スロット名（例 `Slot_01`）と[材質 ID](assets/builtin/materials) の対応を指定します。Blender Lookdev もこのファイルから球の配置とプリセット一覧を読み込みます。

`defaultMaterialPreset` に初期プリセット ID を指定できます。省略時は各要素の初期材質が Default（予約 ID `default`）になります。単一材質のモデルでは `materialPresets` 自体を省略できます。組み込みモデルを変更せず独自プリセットを追加する場合は、モデル JSON をユーザーモデル用フォルダに別のファイル名でコピーします。

材質定義は [不透明な誘電体](assets/builtin/materials/dielectric.json)、[金属](assets/builtin/materials/metal.json)、[ガラス](assets/builtin/materials/glass.json) に分類しています。プリセット ID は `standard`、`metal`、`glass`、`colored_glass` です。モデル直下に材質定義や割り当て配列は置けません。

材質 ID は `ファイル名（拡張子なし）.材質キー` です。例えば `glass.json` の `materials` 内の `green-0` は `glass.green-0` で参照します。異なるファイルで同じキーを使えます。組み込みとユーザーでファイル名は重複できません。ファイル名の本体とキーには空白、ピリオド、カンマを使えません。Override All と Assignments では、分類にカーソルを合わせると Windows のサブメニューが横に開きます。現在の材質にはチェックが付きます。メニューを開いている間は背面の設定項目のホバーを無効にします。

組み込み材質 ID の末尾は粗さを100倍した数値です（`glass.green-0`、`glass.green-25`、`glass.green-50`）。GUI は材質の `name` と `roughness` から `Chrome (Roughness 0.1)` のような表示名を生成します。JSON の名前に粗さを含める必要はありません。

**Materials → Assignments** で各球やメッシュのスロットを編集できます。**Override All** をオンにすると全体に選択材質を適用し、個別設定は保持したまま無効表示になります。オフで個別設定に戻ります。個別の割り当てを変更するとプリセット名に `*` が付きます。個別設定と一括変更はプリセットごとに保持し、**Reset** は選択中のプリセットだけを初期状態に戻します。変更はセッション内だけで JSON を書き換えません。control.ps1 の assign は1始まりのスロット番号と材質 ID を使用します。

ユーザーモデルは各球・メッシュの `material` に初期材質 ID を指定できます。省略時は `dielectric.gray-50` です。メッシュ要素内の `"materials": {"Face": "dielectric.white-50", "Eyes": "glass.glass-0"}` で、インポート後のスロット名ごとに上書きできます。指定したスロットや材質が存在しない場合は読み込みエラーになります。Assimp が同名の異なる材質を返した場合は末尾に _2 以降を付けます。未使用のスロットは復元しません。透過の内部追跡は入射した材質を使うため、一つの閉じたガラスには同じ材質を割り当ててください。

モデルに複数のメッシュを配置する場合、各メッシュに一意な固定の `id` が必要です（空文字と `/` は不可）。プリセットでは `CarA / Body` のように `id` とスロット名を組み合わせます。単一メッシュで `id` を省略するとスロット名だけを使います。メッシュ要素の `materials` 内では常に元のスロット名を使います。

単体材質（assets/user/materials/custom-glass.json）の例です。単体ファイルのキーは `default` なので、参照 ID は `custom-glass.default` です。

```json
{
  "name": "Custom Glass",
  "baseColor": [1, 1, 1],
  "ior": 1.5,
  "transmission": 1,
  "roughness": 0.15
}
```

単体材質の ID はファイル名から拡張子を除いた部分です。ライブラリ形式では materials のキーを使います。材質 ID はファイル間で一意にし、空白や予約語 off、reset は使えません。材質名の括弧内の数値は粗さです。

ユーザー用フォルダは Git 管理外の assets/settings.json で指定できます。各項目を省略するか空文字にすると、以下の既定の配置を使用します。相対パスは assets/ 基準で、起動時に読み込みます。

```json
{
  "userModelsFolder": "user/models",
  "userMaterialsFolder": "user/materials",
  "lightingFile": "user/lighting.json"
}
```

CPU パストレーサーでは球内を進む各区間の弦長を直接求め、自己交差回避用のずれが吸収距離に入らないようにしています。Colored Glass は透過材質の吸収を比較するパストレ用のセットです。緑、琥珀、青、赤の順に並び、IOR は 1.5 です。色は比較用の例で、実測値ではありません。

透過材質ではリニア RGB の透過率 `transmissionColor`（各成分 0〜1）と基準距離 `transmissionDepth`（シーン単位で 0.0001〜10000）を対で指定できます。内部を距離 d だけ通ると、各成分に `transmissionColor ^ (d / transmissionDepth)` を掛けます。両方省略すると吸収はありません。

`spheres` の各要素に `center` と `radius` を指定します。1セットにつき1〜64球を登録できます。金属の `baseColor` は正面反射率を表すリニア RGB です。任意の `edgeTint` は金属における Arnold Standard Surface の Specular Color に相当し、各成分の範囲は 0〜1、既定値は白 `[1, 1, 1]` です。材質に `specularColor`、`n`、`k` のいずれかを含むモデルは読み込めません。

Metal の正面反射率は約 660、549、451 nm の測定値から計算しています。斜め方向の反射率は、白いエッジを仮定した近似です。
[Johnson and Christy の金・銀・銅の測定](https://doi.org/10.1103/PhysRevB.6.4370) · [クロムの測定](https://doi.org/10.1103/PhysRevB.9.5056)

## 調査記録

- [Stanford Dragon の透過検証](docs/research/dragon.md) — 形状検査、白色炉、解析球との比較、Cycles・Mitsuba との Glass、Green Glass、Rough Glass の比較。モデルは同梱していません。

- [ガラスの反射・透過と Arnold Standard Surface の比較](docs/research/arnold-transmission.md) — 内部反射と Shadow Density、Maya の球間バウンス設定による球内反射の消失、円盤光源と OIDN の検証。解析球で TTT と TRT の球内反射、粗い面の全反射条件、長い光路での微小面衝突回数と入射角別・深度別の寄与、均一白環境での減衰と入口固定時の透過応答、半球平均の測定と Autodesk が公表した相反性の制約、Cycles の GGX 補償との違い、屈折率・粗さ・光路別の深度制限を調べ、Skydome の影を切り分け、実用角の円盤による増分を 12 組の乱数シードで測定。12 球では透過サンプル数と周囲の球が輝点に及ぼす影響を 24 シードで検証。

## TODO

- [ ] Directional Light を無効にし、Sun Cutoff 未指定で太陽を残した HDRI を Skydome に使うと、Rough Glass の透過像やノイズが改善するか検証する。現行の太陽分離方式と同じ撮影条件・露出・カメラで、総照度と収束後の輝度差を確認し、同じ処理時間でのノイズを比較する。
- [ ] Arnold と Waltzkin の背景およびクローム反射の鮮明さの差を切り分ける。BNS Cafe を同じ HDRI・カメラ・900×900 で比較し、Arnold のピクセルフィルター（Gaussian / Box）と HDRI の mip bias を一つずつ変更する。背景とクロームの Indirect Specular を同じ条件で再測定する。予備計測では Arnold の背景の輝度勾配が3領域で14〜25%小さく、単体 Arnold では Box のほうが Gaussian より細部がシャープだった。
- [ ] 金属のフレネル反射を平面テストで角度ごとに評価し、ラスタの Schlick 近似と比較する。
- [ ] Rough Glass の直接光サンプリング効率を調査する（着手時期未定）。[Dragon の測定と調査方針](docs/research/dragon.md#直接光サンプリングの調査方針2026-12-13)をもとに、複数の乱数シードで光路別の分散を測る。期待値を保ったまま同じ処理時間でノイズを減らせるか評価する。
