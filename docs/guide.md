# セットアップと操作

[Waltzkin](../README.md)

## 起動

### 1. ビルド環境を準備する

Visual Studio 2022 Community の「C++ によるデスクトップ開発」と C++ CMake ツールが必要です。インストール先が異なる場合は [run.cmd](../run.cmd) と [setup-mesh.ps1](../setup-mesh.ps1) のパスを調整してください。

初回はリポジトリ直下の PowerShell で次のコマンドを実行します。球だけを描画する場合も必要です。

```powershell
.\setup-mesh.ps1
```

[Assimp 6.0.4](https://github.com/assimp/assimp/tree/v6.0.4) を取得し、SHA-256 を照合して build 内に静的ライブラリを作成します。バイナリ配布時は [Assimp のライセンス](https://github.com/assimp/assimp/blob/v6.0.4/LICENSE) と同梱依存物の条件を確認してください。通常ビルド後、`.\tests\mesh.cmd` で5形式の読み込み、交差判定、インデックス展開後の頂点・面法線・材質スロット、頂点法線の生成と補間を検証できます。

### 2. 照明を用意する

HDRI は同梱していません。`assets/user/` を作成し、手持ちの HDRI を `assets/user/studio.hdr` に置き、次の例を `assets/user/lighting.json` として保存します。

[`.gitignore`](../.gitignore) では `assets/` のうち、同梱素材を置く `builtin/` だけを Git の管理対象にしています。`assets/user/`、`assets/settings.json`、ビルドや測定に使う `build/` と `build-*/` はローカル専用です。

照明ファイルの場所は `assets/settings.json` の `lightingFile` で変更できます。設定と HDRI・LightData の相対パスは `assets/` が基準です。

```json
[
  {
    "id": "studio",
    "name": "Studio",
    "hdr": "user/studio.hdr",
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

### 3. ビルドして起動する

VS Codeでは **Ctrl+Shift+B**、PowerShellでは `.\run.cmd` でビルドして起動します。ビルドだけなら `.\run.cmd --build-only` です。実行ファイルは `build/waltzkin.exe` に生成されます。

HDRIの変換結果、ラスタ用の事前積分済み環境光、BRDF LUTは `build/render-cache/` に保存し、次回の起動でも再利用します。元HDRIのパス・サイズ・更新日時が変わると、新しい変換結果を生成します。アプリ内で初めて選んだ環境はバックグラウンドで準備し、同じ起動中は準備済みの環境を再利用します。

## 操作と表示

操作は別ウィンドウの **Settings** にまとまっています。タスクバーや Alt＋Tab でどちらを選んでも、両方が手前に出て、選んだ側が操作対象になります。最小化した側は自動で復元しません。閉じたパネルは描画ウィンドウで **F2** を押すと再表示できます。

まず **Standard** で **Renderer → Raster preview** を切り替え、次に **Debug** で Specular の Indirect だけを残すと、環境光の近似による差を確認できます。

**Renderer → Models** で Spheres、Paint、Sheet またはユーザーモデルを選ぶと初期材質が自動適用されます。Spheres は **Materials → Preset** で Standard、Metal、Brushed Metal、Glass、Colored Glass、Subsurface を切り替えられます。候補が1つのモデルでも Preset 欄は残り、選択中の名前をグレーアウトして表示します。照明は **Lighting** で選びます。起動中はモデルごとに選択中のプリセットを記憶します。材質変更で集積をリセットし、メッシュと BVH は再利用します。12球の既定の **Standard** は白・灰・黒・クローム、**Metal** は金・銀・銅・クロムです。この2種類の粗さは上から 0.1、0.5、0.9 です。Metal の色は実測データから算出しています。

**Brushed Metal** は Metal と同じ4列を Roughness 0.35 で比較します。上段は等方性、中段は異方性0.95・回転0°、下段は同じ異方性で90°です。パストレで **Debug → Specular** の Direct と Indirect を切り替えると、ハイライトと映り込みの伸び方を別々に確認できます。ラスタでは全段が等方性になります。[材質の指定方法](assets.md#金属の異方性)

**Paint** は球を1個表示します。パストレで強い光の反射を画面中央に寄せ、画角を18°程度に絞って **Materials → Preset** を切り替えてください。細線の比較には Camera AA 16、Direct Specular 128 spp を推奨します。

- 青い塗装面は **No Scratches**、**Isotropic Scratches**、**Anisotropic Scratches** の順で比較できます。後の2つは[傷の配置](assets.md#塗装面の傷)が共通です。
- 銅は **Bare Copper**、**Copper, Clear Coat**、**Copper, Scratched Coat** で[コート](assets.md#クリアコート)の有無と傷を比較できます。**Debug → None** の後に **Coat** の Direct と Indirect を選ぶと上層の反射だけが見えます。**All** で戻せます。ラスタでは傷とコートを省略します。

**Spheres → Subsurface** は左から Marble、Apple、Potato、Skin 1、上から粗さ 0.1、0.5、0.9 です。**Debug → Subsurface** で内部散乱した光を、**Transmission** で内部散乱せずに出た光を確認できます。**Inter-object bounces** がオフでも物体内部の散乱と、外に出て同じメッシュに再び当たる光の追跡は続きます。色別追跡では[結果に寄与しない再分岐](research/subsurface.md#色別追跡での再衝突)を自動で省きます。ラスタでは不透明な代替表示になります。

### 表面下散乱

**Path Tracing → Subsurface → Exit** で、内部散乱を経た光が物体から出るときの方向を選びます。どちらも内部の Random Walk、入口の屈折、内部反射、無散乱の透過を維持します。カメラ操作直後のプレビューから静止時の集積まで同じ SSS 設定を使います。設定を変えると再集積します。

- **Diffuse (approx.)** が既定です。透過が決まった時だけ外向きの余弦分布で光を追い、[少ないサンプルでの色むらを抑えます](research/subsurface.md#拡散出口の標準採用)。[逆光](research/subsurface.md#薄板の逆光とtyphoon)では明るさや色が変わり、[順光でも薄い部分と厚い部分の明暗差が弱まる場合](research/subsurface.md#dragonの角の透け方)があります。比較するときは RGB sharing をオンのまま Exit だけを切り替えます。
- **Refracted (reference)** は比較用です。滑面では屈折方向を、粗面では GGX 境界で求めた方向を保ちます。旧既定を再現するにはこのモードで **RGB sharing**、**Single scattering MIS**、**SNEE** をすべてオフにします。

**RGB sharing**（既定オン）は両モードで RGB の散乱位置を共有し、各色の重みを補正します。[散乱しない色の透過](research/subsurface.md#rgb共有での無散乱透過)も考慮します。オフで色ごとに追跡できます。

**Experimental** は初期状態で閉じています。以下の2項目は屈折専用で、拡散時はチェックを保持したまま無効になります。比較用に[耳型メッシュをローカルで用意する手順](subsurface-tests.md#耳型メッシュの透過試験)もあります。

**Single scattering MIS**（実験用、既定オフ）は、直接見える閉じた粗面の SSS メッシュで最初の体積散乱から指向性ライトの方向に追加の1本を飛ばします。切り替えると再集積します。[Dragon の比較](research/subsurface.md#dragonの単一散乱misの本体統合)では低 spp の表示ノイズが増えたため、通常はオフを推奨します。

**SNEE**（既定オフ）は、カメラから直接見える粗面の SSS 解析球と閉じた均質メッシュで、内部散乱から指向性ライトへつながる経路を追加でサンプルします。切り替えると再集積します。1 spp の処理時間が増え、[同じ時間での画質](research/subsurface.md#粗さ別のsnee接続確率)は照明によって変わります。[メッシュでの検証](research/subsurface.md#メッシュへのsnee)には Dragon を使用しました。開いた面や非多様体は対象外です。滑面や指向性ライトのない環境では通常の追跡を続けます。[Dragon の等時間比較](research/subsurface.md#高速化後の等時間比較)は屈折モードでの結果です。

### 薄板ガラス

CPU パストレで **Sheet** を選ぶと、平面に Thin Glass が適用されます。**Materials → Preset** で Thin Glass（無色）と Green Thin Glass（緑）をそれぞれ Roughness 0、0.1、0.25、0.5 から選べます。0 では背景が直進透過し、粗面では表裏で散乱してぼけます。Debug の **Transmission** で透過光を確認できます。反射は **Indirect Specular** に入り、粗面で指向性ライトを直接反射する単一散乱分は **Direct Specular** に入ります。板越しに別の物体を見るには **Inter-object bounces** をオンにしてください。

**Renderer** の **Shadows** で、指向性ライトの影を切り替えます。既定はオンです。ラスタでは球同士の遮蔽を解析的に判定し、静的メッシュでは自己影とメッシュ間の影に Shadow Map を使います。間接光には影響しません。メッシュでも材質の割り当てを維持したまま描画方式を切り替えられます。ラスタでガラスを選ぶと透過を省いた不透明表示になります。

- **Alt＋左ドラッグ**で回転、**Alt＋中ドラッグ**で平行移動、**Alt＋右ドラッグ**でドリー。
- 起動時はパストレで表示します。**Renderer** の **Raster preview** をオンにするとラスタに切り替わります。視点とパストレの設定が同じなら、切り替えても集積を再利用します。
- **Renderer → Lighting** で、JSON に登録した照明プリセットを切り替えます。HDRI（背景表示と環境光）、指向性ライト、基準露出が切り替わり、パストレは集積をやり直します。
- **Rasterization → Metal → Fresnel** は **Schlick**（既定）と **Belcour** を切り替えます。Belcour は金属の `baseColor` と `edgeTint` を使う4基底近似です。パストレの Fresnel 設定とは独立です。
- ラスタ表示中は **Rasterization** の **Specular IBL** で **Split-Sum**、**Filtered**、**Precomputed** を選べます。既定は **Split-Sum** です。Filtered の **Samples** は4・8・16・32・64から選べ、**Mip Bias** の初期値は −1.0 です。Precomputed の **Lobes** では、起動時に求めた1・2・4・8ローブの近似を切り替えられます。Precomputed 選択時の初期値は4ローブです。
- **Camera → Resolution (W, H)** は各辺16〜4096 px。表示倍率や自己反射 の探索解像度とは独立です。高解像度ではパストレの集積バッファやラスタの深度・法線などのメモリ使用量が増えます。
- **Rasterization → Self Reflection (Expensive)** は既定オフです。単一スロットの金属メッシュ（metallic = 1）、Split-Sum、指向性ライトあり、Direct Specular の各項が通常設定のときに使えます。一次面をラスタ描画し、Indirect Specular は GPU でメッシュの BVH を最大8回たどります。画面外の面や反射先の影も対象です。粗さ0.35未満は出力と等倍で探索し、画素あたり最大16経路を追います。一次面が縦横2倍なら画素内4点に各4経路を割り当て、反射専用の空間フィルターを省きます。高解像度ほど負荷が増えます。
- Expensive が適用中は、出力が2560×1440相当の総画素数以下なら一次面と直接光を縦横2倍で描きます。それを超える場合はメモリ使用量を抑えるため等倍です。背景と反射を含め、表示変換前に画素内の2×2点を等重みで合成します（Box）。一次面が等倍のときは同じ一次面の値を共有します。Direct 単独表示では Expensive が適用されないため、この処理も無効です。
- **Metal → Fresnel** が Schlick のとき、一次面の Direct Specular は Schlick、反射経路は複素 IOR の厳密式です。Belcour のときは両方に Belcour を使います。
- 粗さ0.35以上は縦横各1/2（上限960×540）で各探索点から16経路を追い、同じフレーム内で深度・法線・粗さに応じて平滑化します。粗さ0.35を超えると自己反射の平滑化範囲を11×11点から最大19×19点へ広げます。移動時のムラが減る一方、細い映り込みは柔らかくなります。反射が環境へ抜けるときは、最後の反射方向の確率密度と粗さ、HDRI 上の緯度からミップを選びます。前フレームの反射や停止後の集積は使いません。
- `control.ps1 expensive 1` で有効、`expensive 0` で無効にします。`status` の `expensive` は適用状態、`reflectionGrid` は探索解像度を示します。
- **Path Tracing** の **Sample limits** で **Camera AA** を4・16・64本から選べます。既定は4本です。ピクセルを格子状に分け、集積パスごとに各区画内のカメラレイの位置を変えます。総 spp の既定値は Direct Diffuse が16、Direct Specular が32、Indirect Diffuse・Indirect Specular・Transmission・Subsurface が各256です。16〜4096 sppを2倍刻みで選べます。総 spp をカメラレイに分配するため、64本を選ぶと各成分の下限は64 sppになります。**Inter-object bounces** は既定でオフです。
- パストレ中に視点を動かすと、新しい視点の低解像度プレビューが表示されます。Skybox は操作中も GPU で表示領域の解像度で描画します。操作を止めると、球を外れたカメラレイの方向から Skybox の色を読み、球と同じカメラ AA で集積します。Skybox の表示切り替えには既存の集積を使います。
- 静止時の Skybox は、画面の1ピクセルが覆う HDRI の範囲を使って、拡大時はバイキュービック、縮小時はバイリニアと mip 間補間で読みます。mip bias は 0 です。
- **Post Process** の **Exposure** と **Soft Clip** は、見出しのチェックボックスで適用を切り替えます。Soft Clip は既定でオン、Knee は 0.8 です。**Camera EV**、**Stops**、**Multiplier** は同じ露出を連動して編集する欄です。**Reset** で現在の環境の基準露出と Soft Clip の既定値に戻します。
- **Debug** では Diffuse、Specular、Coat を展開して Direct と Indirect を個別に選べます。親をオフにすると子の設定を保持したままグレーアウトします。パストレでは Transmission と Subsurface も個別に表示できます。Direct Specular の D（微小面法線分布）、F（フレネル）、V（可視性）は下地に作用します。Post Process と Debug の変更では既存の集積を使います。
- **Coat** はコート材質を含むシーンのパストレで有効です。非表示にしても下地の減衰は残ります。コートを物理的に外した状態は **Bare Copper** などのコートなし材質で確認してください。上層の Direct と Indirect はそれぞれ Direct Specular と Indirect Specular のサンプル上限を共有します。

### 金属の反射

- **Path Tracing → Metal → Fresnel** は不透明な金属の角度ごとの反射率を切り替えます。既定の **Exact** は複素屈折角を考慮します。**Approximate (Arnold-like)** は [Kick で測ったクロームの反射率](research/dragon.md#導体フレネルの切り分け)に近い簡略式です。どちらも同じ材質の複素 IOR を使います。標準設定と簡略式を比較するときは次の多重散乱設定を固定してください。
- **Path Tracing → Metal → Multiple scattering** は不透明な金属の Direct / Indirect Specular に適用されます。既定は **Kulla-Conty** です。**Smith random walk** は GGX の単一散乱を解析的に評価し、微小面での2回目以降の反射を確率的に積分します。低 spp では輝点が残る場合があります。**Approximate (Arnold-like)** は白い edgeTint で測定した[比較用の経験式](research/dragon.md#金属補償項の一般化)です。相反性を満たしません。Fresnel は独立に選べます。検証時の簡略式と補償項を組み合わせるには両方を Approximate にします。球同士の反射設定とは独立です。ラスタとガラスの散乱モデルは変わりません。
- **Path Tracing → Metal → Limit GGX width (Arnold-like)** は異方性金属の広い軸だけを最大1に制限します。既定はオフです。Fresnel と Multiple scattering は独立に切り替えられます。Brushed Metal の12球は粗さ0.35で上限に届きません。違いを見るには **Materials → Assignments** で1球に **Brushed → Copper 0 deg (Roughness 0.9)** を割り当ててください。[Arnold との比較結果](research/anisotropic-ggx.md#粗さを上げたときの幅の上限)

## デノイズ

**Path Tracing → Denoise (OIDN)** は集積完了後、Debug で選択した成分を合成した HDR 画像に CPU で一度だけ適用します。Beauty、単一成分、複数成分、Direct Specular の各項の切り替えに対応します。None では適用しません。切り替え時は集積を再利用し、新しい結果が届くまで未処理画像を表示します。背景は処理後に合成します。
輝度を定量比較するときはオフにしてください。Eitai で256 spp 描画した[形状と透過の比較](research/dragon.md#形状と透過の比較)では、デノイズ後の前景平均輝度はガラスの Dragon で2.43%、不透明な Dragon で0.42%、同じガラスのメッシュ球で0.23%低下しました。
[順光と逆光の比較](research/subsurface.md#順光の900px比較)では、明暗の揺れが小さくなっても緑のむらが残りました。[散乱点を固定した比較](research/subsurface.md#散乱点を固定したsneeの比較)では、順光での緑の揺れの大小がデノイズの前後で逆転しました。[出口と散乱距離の比較](research/subsurface.md#sneeの出口と散乱距離)では、棄却率だけでは色の安定性を判断できません。[散乱距離の混合率の比較](research/subsurface.md#散乱距離の混合率)では、順光で緑の揺れが最小の設定と、高 spp 参照との表示色の差が最小の設定が異なりました。色が揺れるときは、[少数の明るい点と広い範囲の色むら](research/subsurface.md#少数の画素と広い範囲の揺れ)を分けて [OIDN の前後](research/subsurface.md#明暗の揺れと緑の比率)を比べてください。[収束の確認](research/subsurface.md#逆光での赤の収束と参照画像)では、全体の平均色に加え、乱数を変えた画像で同じ場所の色が安定するかを見ます。**Inter-object bounces** を切っても、光が[同じメッシュに再び当たる経路](research/subsurface.md#逆光の再衝突と光源別の寄与)は残ります。**Debug** で **Subsurface** と **Specular → Direct** を個別に表示すると、散乱と表面反射のどちらに明るい点が出ているか確認できます。
入力は表示対象の RGB のみで、Albedo と Normal は使用しません。[Dragon の補助入力](research/dragon.md#oidn-の補助入力)では輪郭のノイズは減りましたが、前景全体の輝度低下はほぼ残りました。[Standard と Metal](research/dragon.md#standard-と-metal-の補助入力)では、事前処理した Albedo と Normal で参照画像との差がわずかに縮まり、描画ごとのばらつきは増えました。
[通常配分での統計フィルター比較](research/dragon.md#通常配分での統計フィルター)では、900×900の Dragon でガラス・不透明材ともに OIDN の表示ノイズと参照画像との平均絶対差が最小でした。[NFOR の検証](research/dragon.md#nfor-の検証)では OIDN より前景平均輝度の変化が小さい一方、ノイズが多く残りました。統計方式と NFOR は検証用です。
[Open Image Denoise の Windows x64 パッケージ](https://github.com/RenderKit/oidn/releases)を使う場合は、
パッケージの `include/` と `bin/` を `build/oidn/` に配置してからビルドしてください。
OIDN が使えない環境では、集積した画像をそのまま表示します。

## GPU Profiler

Settings の **GPU Profiler → Live** をオンにすると静止時も再描画します。オフにすると計測を停止して結果を保持します。再開時は新しく集計します。**Reset** で履歴を消去できます。Live は起動時オフです。

直近120フレームで各処理を実行した回数 N、中央値 P50、95パーセンタイル P95 を表示します。単位は ms です。未実行の行は -- です。Viewport は各フレームの全区間から求めるため、各行の中央値を足した値とは異なります。寸法は描画時のビューポートで、1:1 でウィンドウからはみ出すと Clipped to に可視範囲も表示します。

描画方式、ビューポート寸法、照明、材質、ラスタの環境反射方式などの変更で計測中の履歴はリセットされます。カメラ移動中は履歴を保持します。比較の際は、設定の変更とウォームアップを済ませてから Reset してください。[各行の範囲と検証結果](research/d3d12.md#gpu-profiler)も参照してください。

```powershell
.\control.ps1 profiler on
.\control.ps1 profiler reset
Start-Sleep -Seconds 4
.\control.ps1 profiler status
.\control.ps1 profiler off
.\control.ps1 profiler csv
```

停止後の csv は保持中のサンプルを古い順に `build/gpu-profile.csv` へ上書きします。未実行パスは空欄です。120件集まったかは gpuFrames で確認します。

### 1080p の比較計測

不透明モデルで Live を停止し、ラスタの描画設定を選びます。ウィンドウの大きさや 1:1 にかかわらず、各回とも1920×1080全体を描きます。実行中は描画と操作が一時的に止まります。終了時の解像度や描画設定はそのままです。以下の例の `profiler benchmark` を目的に合わせて変更します。

| コマンド | A | B |
|---|---|---|
| `profiler benchmark` | Schlick ＋ Split-Sum | 現在の設定 |
| `profiler depth` | Schlick ＋ Split-Sum | Depth Only |
| `profiler solid` | Schlick ＋ Split-Sum | 単色 PS |
| `profiler depth-solid` | Depth Only | 単色 PS |
| `profiler index` | 通常描画 | 頂点共有で通常描画 |
| `profiler index-depth` | Depth Only | 頂点共有で Depth Only |
| `profiler index-solid` | 単色 PS | 頂点共有で単色 PS |
| `profiler index-shared` | 面法線を分離、共有なし | 同じ形式で頂点共有 |
| `profiler cluster` | 通常のインデックス順 | 頂点を共有する三角形を近くに配置 |
| `profiler cluster-depth` | 通常の順で Depth Only | 並べ替えて Depth Only |

`cluster` 系は不透明メッシュ専用で、両側とも頂点を共有します。`cluster` は Schlick ＋ Split-Sum を使い、計時前に BGRA8 の差が出た画素数と最大チャンネル差を CSV に記録します。差があっても計測を続けます。`cluster-depth` では画像比較を行わず、該当列のゼロは未計測を表します。[検証結果](research/ps5-performance.md#三角形の描画順)を参照してください。

`index` 系は読み込んだ不透明メッシュ専用です。比較元 A は従来の非インデックス描画です。通常描画には Schlick ＋ Split-Sum を使い、カラー出力がある場合は計測前に A/B の全画素が一致することを確認します。CSV の `unique_vertices` は共有後の格納頂点数、`probe_vs` は実際の VS 実行回数です。[頂点共有の検証](research/ps5-performance.md#インデックスによる頂点共有)はオフスクリーンで行います。ビューポート、Shadow Map、通常の比較計測は静的メッシュにインデックス描画を使います。

```powershell
.\control.ps1 profiler off
.\control.ps1 raster
.\control.ps1 resolution '1920 1080'
.\control.ps1 rasterfresnel schlick
.\control.ps1 specularibl multilobe
.\control.ps1 specularlobes 4
$files = foreach ($i in 1..5) {
    .\control.ps1 profiler benchmark | Out-Host
    Copy-Item build/gpu-benchmark.csv "build/run-$i.csv" -PassThru
}
python tests/gpu_benchmark.py $files.FullName
```

1回ごとに `build/gpu-benchmark.csv` を上書きします。同じシーン・設定・コマンドのファイルだけをまとめて集計してください。A と B は背景と不透明描画の合計、delta は各組の B − A です。背景を除いた比較には `A_opaque`、`B_opaque`、`opaque_delta` を使います。`probe_*` 列は計時前に各方式を1回ずつ描画したときの入力頂点数と VS・PS 実行回数です。各行に同じ値を記録するため合算しません。[測定範囲と結果](research/ps5-performance.md#d3d12-の1080p計測)を参照してください。

## 開発用の操作窓口

Waltzkinのウィンドウを開いた状態で、リポジトリのルートから `control.ps1` を実行できます。

```powershell
.\control.ps1 status
.\control.ps1 models spheres
.\control.ps1 preset brushed
.\control.ps1 assign "11 brushed.copper-90-0"
.\control.ps1 metalwidthlimit 1
.\control.ps1 metalwidthlimit 0
.\control.ps1 materials reset
.\control.ps1 preset metal
.\control.ps1 assign "2 metal.gold-10"
.\control.ps1 materials dielectric.gray-50
.\control.ps1 materials off
.\control.ps1 materials reset
.\control.ps1 metalfresnel approx
.\control.ps1 metalfresnel exact
.\control.ps1 sssexit refracted
.\control.ps1 sssrgb 1
.\control.ps1 sssrgb 0
.\control.ps1 ssscap 1
.\control.ps1 ssscap 0
.\control.ps1 snee 1
.\control.ps1 snee 0
.\control.ps1 sssrgb 1
.\control.ps1 sssexit diffuse
.\control.ps1 metalms approx
.\control.ps1 metalms smith
.\control.ps1 metalms kulla
.\control.ps1 section rasterization
.\control.ps1 section 'rasterization closed'
.\control.ps1 section 'sss-experimental open'
.\control.ps1 raster
.\control.ps1 rasterfresnel belcour
.\control.ps1 rasterfresnel schlick
.\control.ps1 environment studio
.\control.ps1 mask 5
# Raster only. Save the first frame after a 1-degree turn to build/render.png.
.\control.ps1 orbit '1 png'
# Raster only. Save 12 consecutive turns to build/orbit-1.png through build/orbit-12.png (1-120 frames).
.\control.ps1 orbit '0.4 png 12'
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

`mask` は16進数で、`0x01` は Direct Diffuse、`0x02` は Direct Specular、`0x04` は Indirect Diffuse、`0x08` は Indirect Specular、`0x10` は Transmission、`0x20` は Subsurface、`0x40` は Direct Coat、`0x80` は Indirect Coat です。コートだけなら `mask c0`、全成分なら `mask ff` を指定します。コートのないシーンでは全成分の表示値は `3f` です。変更はパネルにも反映されます。コマンドは一つずつ実行し、応答を待ちます。

`sssexit` は `diffuse` または `refracted` を指定します。`snee 1` と `ssscap 1` は `refracted` でのみ有効です。`status` の `snee` と `ssscap` は描画に使う値を返します。

`samples` の引数は成分番号と上限を空白で区切った文字列です。成分番号は上の表記順に0〜5で、Transmission は4、Subsurface は5です。Direct Coat は1、Indirect Coat は3を共用します。上の例では Indirect Diffuse の上限を128 sppに設定します。

`capture` は描画ウィンドウの画像を `build/viewport.bmp` に上書き保存します。CPUパストレでは引数で最低サンプル数を指定できます。コマンドと応答も `build/` 内だけでやり取りします。

`section` は指定した見出しの開閉状態を返します。見出し名に `open` または `closed` を続けると状態を変更し、次回起動時にも反映します。
