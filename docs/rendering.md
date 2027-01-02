# 描画技術と検証

[Waltzkin](../README.md)

## 開発方針

CPU パストレーサーを、ラスタライズの近似精度を測るためのリファレンスとして開発します。Ground Truth と呼ぶ範囲は、光学モデルと測定条件を明示し、数値検証した範囲に限ります。 SSS の既定は静止画の見た目を優先する[拡散出口](research/subsurface.md#拡散出口の標準採用)です。屈折を検証する際は **Path Tracing → Subsurface → Exit** を **Refracted (reference)** に切り替えます。

- 材質ごとに光学的な仮定、根拠となる論文、実装上の近似を記録します。厚みのあるガラスでは幾何光学、非偏光、GGX 分布と Smith Random Walk を前提とします。
- 解析解、エネルギー収支、白色炉試験、屈折率を考慮した相反性を確認します。サンプル数と乱数シードを変え、統計的なばらつきと推定量の偏りを区別します。
- 他レンダラーとの比較では、材質、照明、深度、画角、解像度を揃え、デノイズや表示変換前の成分を優先します。差が残る場合は条件と未解決点を記録し、見た目だけを合わせる補正は加えません。

## 両方式で共有する処理

カメラ、HDRI、露出、Soft Clip、sRGB 表示変換を共有します。GGX 分布や Smith の可視性項は [brdf.hlsli](../src/brdf.hlsli) にまとめ、C++ と HLSL の両方から使います。

## CPU パストレーサーのサンプリング

- **直接光**　光源の円盤上から方向を選び、遮蔽を調べて寄与を計算します（Next Event Estimation、NEE）。
- **不透明面の間接光**　[HDRI の輝度と立体角](../src/environment.cpp)に基づく方向と、[BRDF に基づく方向](../src/main.cpp)を組み合わせます。拡散反射は余弦重み付き、鏡面反射は視点から見える GGX 微小面法線の分布（VNDF）を使います。環境に届く経路では両方の確率密度を使って重み付けします（[Multiple Importance Sampling、MIS](https://graphics.stanford.edu/papers/combine/)）。
- **カメラと方向のサンプル**　画素内を格子状に分けてカメラレイを配置します。通常の集積では、間接光の方向に画素ごとにずらした Sobol 列を使います。
- **ガラス**　境界でフレネル反射率に従って反射と屈折を選びます。粗いガラスでは内部からの出射時にも指向性ライトをサンプリングします。不透明面と同じ HDRI と BRDF の MIS は使いません。

## 検証と実験

[Arnold との透過比較](research/arnold-transmission.md)や [Cycles・Mitsuba とのメッシュ比較](research/dragon.md)では、測定条件と未解決の差を記録しています。

アプリで使えるデノイザーは OIDN です。[統計フィルター](research/dragon.md#通常配分での統計フィルター)と [NFOR](research/dragon.md#nfor-の検証) は検証用の試作です。

## ソース構成

- `src/main.cpp`：シーン、CPU側の光輸送、集積、カメラ操作。
- [src/subsurface_walk.h](../src/subsurface_walk.h) は均質媒質の内部散乱と拡散出口を担当します。[RGB 経路共有](../src/subsurface_rgb.h)と[屈折出口への追加接続](../src/subsurface_snee.h)を使い分けます。ガラスと共通の境界判定は main.cpp にあります。
- [SSS の回帰試験](../tests/subsurface/subsurface_regression.h)、[試験コマンド](../tests/subsurface/subsurface_commands.h)、[出口の計測処理](../tests/subsurface/subsurface_probes.h)はテスト用です。
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/mesh.cpp`：静的メッシュの読み込み、BVH の構築、レイとの交差判定。
- [src/belcour.h](../src/belcour.h) はラスタ用金属フレネルの基底生成と係数計算を担当します。
- `src/indirect_lighting.h`：ラスタ用の環境光と BRDF の事前積分。
- `src/environment.cpp`：Radiance HDRの読み込みと環境光の参照。
- [src/gpu.cpp](../src/gpu.cpp) は D3D12 のデバイス、キュー、コマンドリスト、フェンス、リソース転送を管理します。
- [src/gpu_profiler.cpp](../src/gpu_profiler.cpp) は Direct キューのタイムスタンプを集計します。[操作方法](guide.md#gpu-profiler)と[計測区間](research/d3d12.md#gpu-profiler)を参照してください。
- [src/viewport.cpp](../src/viewport.cpp) は描画パイプライン、Shadow Map、CPU 集積画像の合成、Settings と進捗表示、画像保存を担当します。
- `src/viewport.hlsl`：Skybox、球と静的メッシュのラスタライズ、指向性ライトの Shadow Map、共通のSDR表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D12バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。

パストレでは金属の正面反射率とエッジの色から [Gulbrandsen の式](https://jcgt.org/published/0003/04/03/) で複素 IOR を導出し、導体のフレネル式で反射率を評価します。既定は Exact です。[比較用の簡略式](research/dragon.md#導体フレネルの切り分け)を選ぶと、直接・間接反射、Debug の F0 / F90 分解、Kulla–Conty の平均反射率、Smith の各反射に同じ式を使います。[Arnold の粗い金属の追試](research/dragon.md#arnold-の金属反射の推定)では、ライト方向にほぼ依存しない補償項を測定しました。Multiple scattering の既定は Kulla–Conty です。比較用の Approximate は実測表を使わず、正面反射率と視線方向の GGX エネルギーから[5係数の近似](research/dragon.md#金属補償項の一般化)で補償項を求めます。フレネルの設定から独立しており、相反性は満たしません。ラスタの既定は正面反射率だけを使う Schlick です。オプションの [Belcour 4基底](research/metal-fresnel.md#通常版への組み込み) は複素 IOR から係数を求め、直接光、環境光、多重散乱の平均反射率に反映します。

[Smith の角度検証](research/dragon.md#smith-の角度分布と相反性)は、リポジトリ直下で `./tests/smith_angles.cmd` を実行します。外部アセットは不要です。[テスト](../tests/smith_angles.cpp)は本体の BRDF を方向別に積分し、別実装で追跡した微小面からの脱出方向と比較します。光源と視線を交換したときの相反性も確認します。

## 異方性GGXの単一散乱試験

[数値積分と傷の向きの比較](research/anisotropic-ggx.md)はリポジトリ直下で実行します。外部素材は不要です。

```powershell
.\tests\anisotropic_ggx.cmd
.\build\anisotropic_ggx.exe --scratches
```

1行目は[反射率と確率密度の検査](../tests/anisotropic_ggx.cpp)です。2行目は[曲面の試験](../tests/scratch_patch.h)で、左右に等方性・異方性を並べた13枚の BMP を実行ファイルと同じ `build/` に出力します。各行に光源角度と、同心円に沿う傷の面積比・等方性の光量比・異方性の光量比を表示します。

### 金属の異方性と多重散乱

通常版では [Brushed Metal](assets.md#金属の異方性) を選べます。[プリセットと白色炉の検査](../tests/brushed_furnace.h)には通常版のビルド済みオブジェクトを使います。ビルドが最新なら2行目だけで実行できます。再ビルドする場合は先にアプリを閉じてください。

```powershell
.\run.cmd --build-only
.\tests\glass_furnace.cmd --brushed
```

Direct 行は光源の1サンプルに対する分布 D と直接鏡面反射の赤成分です。白色炉の isoLUT は単一散乱だけを異方性にした比較、Kulla は通常版の方位角対応、specOnly は間接鏡面反射のみをサンプリングした Kulla–Conty、Smith は微小面のランダムウォーク、Smith_SE は16組の平均の推定標準誤差です。[測定結果](research/anisotropic-ggx.md#通常版の金属)

[Arnold との比較](research/anisotropic-ggx.md#異方性金属と-arnold)では、Kick と CPU パストレで昼光下の4材質を描画し、粗い銅で2軸の幅をどう扱うかを平面でも検査しました。**Path Tracing → Metal → Limit GGX width (Arnold-like)** は広い軸の幅を最大1に制限します（既定オフ）。白色炉の `limit` 列はオフが0、オンが1です。粗さ0.9で両方を検査し、材質の個別割り当てと一括上書き、Fresnel との併用、幅の復元も確認します。

### 塗装面の傷

通常版をビルドした後、リポジトリ直下で `.\tests\glass_furnace.cmd --paint` を実行します。外部の HDRI は不要です。[テスト](../tests/paint_furnace.h)は [Paint](assets.md#塗装面の傷) の材質指定、配置の一致、光源3方向での反射、Debug の直接鏡面反射の再合成、白色炉での拡散と鏡面の合計を検査します。[測定結果](research/anisotropic-ggx.md#通常版の塗装面)

### クリアコート

通常版をビルドした後、リポジトリ直下で `.\tests\glass_furnace.cmd --coat` を実行します。[テスト](../tests/coat_furnace.h)は外部素材を使わず、Paint の銅の材質と傷の分離、直接光の成分、相反性、白色炉での反射率、半球の中点積分と通常の重点サンプリングの一致を検査します。[測定結果と近似の範囲](research/anisotropic-ggx.md#クリアコート)

[Arnold との比較](research/anisotropic-ggx.md#arnold-実測)は別の外部検証です。傷の直接反射は同じ交点で、昼光下の画像は別々のレンダリングで比較し、下地の減衰は平面で入射・出射方向を交換して測定しました。

## D3D12 の描画と同期

[1080p の比較計測](guide.md#1080p-の比較計測)では [gpu_benchmark.h](../src/gpu_benchmark.h) が同一シーンの2方式を交互に描き、[集計スクリプト](../tests/gpu_benchmark.py)で時間差を求めます。[描画面積別の負荷](research/ps5-performance.md#d3d12-の1080p計測)に加え、[Depth Only と単色 PS](research/ps5-performance.md#depth-only-と単色ps)でシェーディングを省いたときの時間と VS・PS の実行回数を確認できます。

静的メッシュの通常描画と指向性ライトの Shadow Map は同じ頂点・インデックスバッファを使います。メッシュ内で位置・頂点法線・材質スロットが完全に一致する頂点を共有し、三角形順を維持します。面法線は通常描画の PS から `SV_PrimitiveID` で参照します。[頂点共有の比較](research/ps5-performance.md#インデックスによる頂点共有)で使う非インデックス頂点列は計測時だけ作成します。

ビューポートと Settings はそれぞれ2バッファのスワップチェーンを持ち、1本の Direct キューを共有します。各バッファのフェンス完了後にコマンドアロケーターを再利用します。描画用の定数・SRV・パストレ画像の転送領域もフレームごとに分けます。非同期で読み込む環境の転送には独立したコマンドリストとフェンスを使います。

CPU パストレと既存の HLSL（Shader Model 5.0）を維持しています。Save Image は指定解像度のオフスクリーン描画を、Capture は進捗表示を重ねる前の表示領域を読み戻します。Windows の Graphics Tools がある環境では、起動前に PowerShell で `$env:WALTZKIN_D3D12_DEBUG = '1'` を設定すると、終了時に `build/d3d12.log` にデバッグレイヤーのメッセージを出力します。通常計測ではこの環境変数を解除します。

[移行前後の画像比較](research/d3d12.md)を参照してください。旧 D3D11 版の GPU 時間は過去の計測として残しています。

## ガラスの検証

[Thin Dielectric](research/thin-dielectric.md) は平行な二つの境界を1枚の面で扱います。滑面は内部反射を解析的に合算し、粗面は表裏を独立な GGX 界面として Smith Random Walk で追跡します。色付き薄板では板厚を単位として、内部を通るたびに Beer–Lambert 吸収を適用します。[Arnold・Mitsuba・Cycles との比較](research/thin-dielectric.md#4レンダラーでの比較)では単一面と実厚のある平板を区別しています。下記のテストでは表裏の反射率、透過率、出射方向、滑面越しの直接光と粗面での透過方向の広がりを確認します。

通常ビルド後の `.\tests\compare_spheres.cmd` は一時 PLY を生成し、解析球と4段階のメッシュ球で輪郭、出射方向、光路長、吸収、白色炉応答を比較します。[測定結果と対象経路](research/dragon.md#解析球とメッシュ球の比較2026-12-13)を参照してください。

リポジトリ直下で順に実行します。テストはビルド済みのオブジェクトを再利用し、ユーザーの HDRI や外部レンダラーを必要としません。

```powershell
.\run.cmd --build-only
.\tests\glass_furnace.cmd
```

[ガラスのテスト](../tests/glass_furnace.cpp) は Fresnel の正面反射と全反射、半球平均と角度帯別の透過の相反性、白色炉での球のエネルギー収支、出口の光源サンプリングを検証します。[Colored Glass](../assets/builtin/materials/glass.json) の4色についても、内部反射を含む吸収と RGB 間の光路長の整合性を調べます。終了コード 0 が合格です。[測定条件と限界](research/arnold-transmission.md)を参照してください。

## 表面下散乱の検証

[均質媒質の Random Walk](research/subsurface.md) は、GGX 境界の間で自由行程と散乱方向をサンプリングします。下記の `glass_furnace.cmd` で無散乱透過率、出射点の移動、RGB 吸収、白色炉での収支と [Base Color 換算後の入射面反射率](research/subsurface.md#白色炉での反射率)を確認できます。他レンダラーと比較するときは、[単一散乱アルベドと標準材質の色の違い](research/subsurface.md#12球の比較)に注意してください。

### SSSの回帰試験

ビルド済みならリポジトリ直下で次の1行を実行します。初回は先に `.\run.cmd --build-only` で本体をビルドします。外部のモデルや照明は不要です。

```powershell
.\tests\glass_furnace.cmd --sss-regression
```

[既定の出口、無散乱透過率、RGB 共有、白色炉、再衝突時の色別追跡](../tests/subsurface/subsurface_regression.h)を検査します。終了コード0が合格です。個別の測定には以下の研究用手順を使います。試験名が不明な場合は既定のガラス試験を実行せずエラーを返します。

- [反射率と空間分布](#半無限媒質の照合)・[出口と透過の形状比較](#sssの中央領域比較)
- [RGB 共有](#rgb共通経路の検査)・[単一散乱 MIS](#単一散乱misの本体比較)・[SNEE](#sneeの検算)
- [研究記録と測定条件](research/subsurface.md)・[既定設定での使用方法](guide.md#表面下散乱)

### 半無限媒質の照合

平滑な境界に光を垂直に当てたときの[総反射率の基準値と測定結果](research/subsurface.md#半無限媒質の垂直入射)を再現します。リポジトリ直下で実行してください。HDRI やユーザーのモデルは不要です。

```powershell
python tests/subsurface/subsurface_half_space.py
.\tests\glass_furnace.cmd --sss-half-space
python tests/subsurface/subsurface_half_space.py --mitsuba
```

1. Python と NumPy で散乱の積分方程式を解き、求積点数を変えて基準値を検算します。
2. 通常ビルド（`.\run.cmd --build-only`）後に Waltzkin の追跡結果を照合します。総反射率と入口反射には回帰テストの許容幅として各5標準誤差を使い、成分の和と側面・底面への漏れも検査します。
3. 任意の別実装との比較です。NumPy と Mitsuba 3 が同じ Python 環境に必要です（3.9.1 の `scalar_rgb` で確認）。物体の座標と単位を変えた結果も表示します。Mitsuba の値に対する自動の合否判定はありません。

### SSSの距離別反射率

通常ビルド後、平滑な半無限媒質の[光の空間分布](research/subsurface.md#bssrdfの空間分布)を計測します。必要なものは上記のビルド環境と NumPy です。PowerShell の出力を ASCII で保存してください。

```powershell
.\tests\glass_furnace.cmd --sss-profile | Out-File -Encoding ascii build\sss-profile.txt
python tests/subsurface/subsurface_profile.py build\sss-profile.txt
```

前半で Waltzkin と独立した前方追跡の組ごとの測定値を出力します。後半で数値積分を実行し、距離別の光量、空間周波数応答、単一散乱と多重散乱、始点移動の対照を確認します。0 は前方追跡、32・64・128 は側面までの距離を自由行程で表した値、−128 は128の始点移動縮小試験です。統計的な回帰検査の許容幅は5標準誤差と丸め分です。

### 薄板の距離別反射率と透過率

通常ビルド後、[平滑な板の両面に届く光の分布](research/subsurface.md#薄板の反射と透過の空間分布)を調べます。NumPy を使います。最薄板の追試を省略する場合は2行目と3行目の `--repeat` 以降の引数を省いてください。

```powershell
.\tests\glass_furnace.cmd --sss-slab | Out-File -Encoding ascii build\sss-slab.txt
.\build\glass_furnace.exe --sss-slab-repeat | Out-File -Encoding ascii build\sss-slab-repeat.txt
python tests/subsurface/subsurface_slab.py build\sss-slab.txt --repeat build\sss-slab-repeat.txt
```

モード0は独立した前方追跡、1は通常版、2は始点移動と境界直前の丸め対策に使う半径を1/4にした対照、3は境界での確率的な打ち切りだけを停止した対照です。4は境界番号64、128、256…、体積内の連続散乱のステップ4096、8192…で判定します。3と4でも寄与が小さい場合の打ち切りは有効です。

`WARNING: under-sampled tail` は半径1 mm 以遠の寄与を観測できた組が片面でも半数未満だった場合に表示します。この場合も内側の区間は照合しますが、遠方の光量と分布全体の一致は未判定です。

### 逆光での境界の終了判定

[Dragon の内部反射と色むら](research/subsurface.md#dragonの内部反射と色むら)を比較するテストです。通常ビルド、OIDN、NumPy、ユーザー設定済みの単一の閉じたメッシュと指向性ライト付きの照明が必要です。下の2変数には手元のモデルと照明の ID を指定してください。

```powershell
$model = '<model-id>'
$lighting = '<lighting-id>'
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 900 860000 4 shared
python tests/subsurface/subsurface_boundary_audit.py build shared 900 860000 4
```

引数は順にモデル、照明、画像の一辺、開始乱数、組数、追跡方式。以下の3方式では1組につき通常判定と間引きの2枚を生成します。集計には3組以上が必要です。出力先は `build/sss-rr-*` で、同じ方式・サイズ・乱数・判定のファイルは上書きします。900×900で4組につき約778 MBです。

- `shared` は RGB 共有＋SNEE、カメラ4区画で計18経路。900、860000、4 と 900、880004、4 で比較しました。
- `split` は色別追跡の最初の16 spp。900、880000、4 と 450、880000、6 です。
- `detail` は900×900のうち左上 (211, 177) から128×128を、色別追跡で SSS 256 spp まで計算します。両コマンドとも 128、890000、8 に置き換えてください。OIDN は128×128に適用し、内側64×64の画素と、その中に中心がある31×31の窓を評価します。座標は今回の Dragon の構図に固定しています。

256 spp の保存結果から[明暗と色比率の対照](research/subsurface.md#角の明暗と色比率の対照)を再実行する場合は、次のように OIDN のコマンドライン版を指定します。

```powershell
python tests/subsurface/subsurface_boundary_audit.py build detail 128 890000 8 --oidn build/oidn/bin/oidnDenoise.exe
```

### 角の経路とSNEE

[角の経路別の色むら](research/subsurface.md#角の経路別の色むら)を再現します。前節のモデル・照明と OIDN のコマンドライン版を使います。画像サイズ引数は128に固定。モデルや照明を替えるときは、古い結果と混ぜないよう全方式を再実行してください。

```powershell
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 890000 8 paths
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 890000 8 paths-snee
python tests/subsurface/subsurface_path_controls.py build 890000 8
python tests/subsurface/subsurface_path_controls.py build 890000 8 --mode paths-snee
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 894000 128 grid
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 894128 128 grid
python tests/subsurface/subsurface_path_controls.py build 890000 8 --mode compare --grid 894000 128 --grid 894128 128
```

- `paths` と `paths-snee` は `detail` の通常判定だけを描画し、前景の11成分を `.parts` に記録します。後者だけ最初の媒質の SNEE が有効です。既存の `detail` と完全一致を確認する場合は最初の集計に `--check-detail` を追加します。
- [集計](../tests/subsurface/subsurface_path_controls.py)の `fix Y` は指定成分の輝度、`vary Y` はそれ以外の輝度、`fix RGB` は指定成分の RGB を同じ画素の全組平均に固定します。前二者は前景の RGB 比率を保ちます。`--groups "disk multiple" rehit sky` などで対象を絞れます。
- `compare` は両方式を同じ乱数で4〜12組比較し、通常追跡を2組ずつ線形平均してからデノイズする対照も計算します。`grid` と `--grid` は参照誤差を測る場合に使います。16×16点を1組256 spp で両方式とも描画し、デノイズせず線形平均します。ファイル名は `sss-rr-grid-開始乱数-組数.bin`。比較対象と参照の乱数が重なると集計を中止します。

### 角での再衝突の検査

[再衝突後にも SNEE を追加する試験](research/subsurface.md#角での再衝突後のsnee)では、前節の `paths`、`paths-snee` と同じモデル、照明、開始乱数、組数を使います。比較のみなら以下の2行で実行できます。

```powershell
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 890000 8 rehit
python tests/subsurface/subsurface_rehit.py build 890000 8
```

最初の体積散乱を経て同じメッシュに当たり直したときだけ、再衝突先の媒質にも SNEE と対応する MIS を適用します。通常の光路と最初の媒質の乱数は保持します。[記録処理](../tests/subsurface/subsurface_rehit.h)と[集計](../tests/subsurface/subsurface_rehit.py)は検証専用です。`.returns` は各画素・最初の散乱回数区分ごとに再衝突先の10成分と MIS 前の2成分を線形 RGB の合計で保存します。

処理時間が近い対照を作るには `tail` で次の16 spp を計算します。次の集計には前節の2組の `grid` も必要です。`--groups` で成分別の明るさの対照を追加し、名前を省くと全分類を検査します。

```powershell
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 890000 8 tail
python tests/subsurface/subsurface_rehit.py build 890000 8 --tail --grid 894000 128 --grid 894128 128 --groups
```

### 再衝突の部位別比較

[部位と照明を変えた比較](research/subsurface.md#部位と照明を変えた再衝突の比較)では、上記と同じ `$model` と `$lighting` を使います。[集計](../tests/subsurface/subsurface_regions.py)の座標は Dragon 用です。`region` の末尾3引数は900×900内の左上 X、Y と、照明に加えるヨー角です。`region-base` は追加接続を行わない照合用です。異なるモデルや照明で同じ出力名を再利用する場合は、結果を混ぜないよう注意してください。

```powershell
.\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 64 896000 1 region-base 418 418 180
if ($LASTEXITCODE) { throw "Control failed" }
Push-Location build
try {
    foreach ($angle in 180, 0) {
        foreach ($pos in @(@(418,418), @(793,418), @(243,209))) {
            .\glass_furnace.exe --sss-boundary-audit $model $lighting 64 896000 6 region $pos[0] $pos[1] $angle
            if ($LASTEXITCODE) { throw "Region failed" }
        }
    }
} finally { Pop-Location }
python tests/subsurface/subsurface_regions.py build 896000 6 --controls
```

`--controls` を外すと経路ごとに明るさを固定する対照実験を省略します。前節の128画素の `paths-snee` と `rehit` の各8組があれば、`--context` で同じ画素を64画素幅に切り出し直し、OIDN に与える周囲の範囲を比較できます。

次の `point` は幅を1にし、指定した1画素だけを別の乱数で繰り返します。集計時は先に元の乱数の値を上の64画素の記録と照合します。OIDN を適用せず、各組の256 spp の結果を使います。

```powershell
Push-Location build
try {
    foreach ($batch in @(@(896005,1), @(910000,32768), @(1000000,65536))) {
        .\glass_furnace.exe --sss-boundary-audit $model $lighting 1 $batch[0] $batch[1] point 272 243 180
        if ($LASTEXITCODE) { throw "Pixel failed" }
    }
} finally { Pop-Location }
python tests/subsurface/subsurface_regions.py build 910000 32768 --point 272 243 180 896005
python tests/subsurface/subsurface_regions.py build 1000000 65536 --point 272 243 180 896005
```

### SSSの中央領域比較

[測定結果](research/subsurface.md#dragonの900画素相当での色むら)。glass_furnace を再ビルドし、ID は屋外昼光の照明 ID に置換します。親がリポジトリの空フォルダを使います。

```powershell
foreach ($seed in 712000,713000) {
    $dir = New-Item -ItemType Directory "build-crop-$seed" -ErrorAction Stop
    Push-Location $dir
    try {
        foreach ($v in 3,0,1,2) {
            if ($seed -eq 713000 -and $v -ne 3) { continue }
            $s = (32,112,16,64)[$v]
            ..\build\glass_furnace.exe --sss-crop ID dragon 96 $v $s 4 $seed > "mode$v.log"
            if ($LASTEXITCODE) { throw "Crop failed" }
        }
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_crop.py build-crop-712000 --second build-crop-713000 --oidn build/oidn/bin/oidnDenoise.exe --exposure 0.07512059
```

引数は照明、モデル、中央の幅、方式（RGB共有が下位ビット、SNEE が上位ビット）、spp、系列数、開始種です。集計は96画素幅・4系列用で、露出倍率はログ末尾の値に合わせます。--references を付ける場合は最初のフォルダに ar0.exr〜ar3.exr と cy0.exr〜cy3.exr を用意し、Mitsuba の Bitmap で読みます。どちらも開始種723000、900×900の左上 (402,402) から96×96の露出前リニア Beauty です。生成画像はローカルにのみ保存します。
### 散乱後の拡散出口

[比較結果](research/subsurface.md#内部反射を残した拡散出口)。前項の方式0〜3に加え、5は散乱後に無条件で拡散出射、7は GGX で透過した場合だけ拡散出射します。どちらも RGB 共有あり、SNEE なし。[アプリの既定](research/subsurface.md#拡散出口の標準採用)は方式7です。最初に既定設定、経路ごとの設定の復元、屈折専用サンプラーの有効条件、滑面の直接光を検査し、続いて白色炉の FURNACE 行を方式5、方式7の順に各6行出力します。各行は視線余弦、色番号、通常値、比較値、差の推定標準誤差です。

本体の画像比較は同じ Dragon に Skin 1（粗さ0.1）を適用し、昼光、距離9、縦画角50°、288×288、OIDN オンで実行します。SNEE と単一散乱 MIS がオフの状態から、`control.ps1` の `sssexit diffuse` ＋ `sssrgb 1`（新既定）、`sssexit refracted` ＋ `sssrgb 1`、`sssexit refracted` ＋ `sssrgb 0`（旧既定）を順に選びます。各回 `status` が `spp=256`、`denoised=1` になってから `saveimage png` で保存し、次の保存前に別名で控えます。[局所色差](#ggx境界での1枚の色むら)の計算には保存した RGB を255で割って `subsurface_spatial.bands` に渡します。表示変換や OIDN は再適用しません。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-exit-furnace"
if ($LASTEXITCODE) { throw "Exit check failed" }
foreach ($n in 64,128) {
    $dir = New-Item -ItemType Directory "build-exit-$n" -ErrorAction Stop
    Push-Location $dir
    try {
        foreach ($v in 3,5,7) {
            if ($n -eq 128 -and $v -ne 7) { continue }
            ..\build\glass_furnace.exe --sss-crop ID dragon 96 $v $n 4 712000 > "mode$v.log"
            if ($LASTEXITCODE) { throw "Crop failed" }
        }
    } finally { Pop-Location }
    python tests/subsurface/subsurface_crop.py $dir.FullName --oidn build/oidn/bin/oidnDenoise.exe --exposure 0.07512059
}
```

### 角の無散乱透過の比較

[測定結果](research/subsurface.md#dragonの角の透け方)。正面の Dragon に Skin 1 を適用し、900² の左上 (416,184) から128²を測ります。ローカルのモデルと指向性ライト付き昼光の ID を指定します。まずテストをビルドし、次の照明では同じ実行ファイルを使います。

```powershell
& .\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 128 0 2 thin 416 184 0
if ($LASTEXITCODE) { throw "Front lighting failed" }
Push-Location build
try {
    .\glass_furnace.exe --sss-boundary-audit $model $lighting 128 0 2 thin 416 184 180
    if ($LASTEXITCODE) { throw "Rotated lighting failed" }
} finally { Pop-Location }
python tests/subsurface/subsurface_thin.py build --oidn build/oidn/bin/oidnDenoise.exe
```

各系列で屈折・拡散と色別・RGB 共有の4通りを同じ256 spp で記録します。`.clear` は無散乱で環境に直接到達した寄与の RGB 積算値です。集計では256で割り、出口間の一致と `.parts` からの Beauty 再構成を検査します。表示差はこの成分を除いて OIDN と表示変換をやり直し、元の表示から引きます。

### 単一散乱と多重散乱で出口を分ける試験

[測定結果](research/subsurface.md#単一散乱だけ屈折する出口)。前節の2方向の `thin` 出力を残して実行します。試験専用の方式9は、同じ媒質での2回目の体積散乱から拡散出口を使います。`mixed` は角の比較を追加し、`exit-frame` は正面からの全体像を屈折・方式9・拡散の順で描きます。いずれも RGB 共有、256 spp、2系列です。

```powershell
& .\tests\glass_furnace.cmd --sss-mixed-furnace
if ($LASTEXITCODE) { throw "Mixed furnace failed" }
Push-Location build
try {
    foreach ($angle in 0,180) {
        .\glass_furnace.exe --sss-boundary-audit $model $lighting 128 0 2 mixed 416 184 $angle
        if ($LASTEXITCODE) { throw "Horn render failed" }
    }
    .\glass_furnace.exe --sss-boundary-audit $model $lighting 288 0 2 exit-frame
    if ($LASTEXITCODE) { throw "Frame render failed" }
} finally { Pop-Location }
python tests/subsurface/subsurface_thin.py build --oidn build/oidn/bin/oidnDenoise.exe --mixed
```

`--mixed` は各画像の[輝度分布](research/subsurface.md#出口別の輝度分布とデノイズ)も集計します。`top %` は線形 Y 上位1%の画素が総和に占める割合、`direct in top %` はその上位画素内で最初の媒質からの SSS 直接光が占める割合です。`reduced display` はその直接光を全画素から除外し、残りの成分を合計して OIDN を再実行した表示 Y′ の平均です。

### 屈折出口の高spp比較

[結果と限界](research/subsurface.md#屈折出口の高spp比較)。前節と同じモデルと順光の照明を指定します。256 spp ごとに乱数を変えて屈折出口を追い、線形値を保存します。OIDN は実行しません。別の照明やモデルはファイル名に入らないため、同じ試験の出力だけを組み合わせてください。

```powershell
& .\tests\glass_furnace.cmd --sss-boundary-audit $model $lighting 288 120000 16 raw-frame
if ($LASTEXITCODE) { throw "Frame render failed" }
Push-Location build
try {
    foreach ($x in 432,496) {
        .\glass_furnace.exe --sss-boundary-audit $model $lighting 64 130000 32 raw-crop $x 208 0
        if ($LASTEXITCODE) { throw "Crop render failed" }
    }
    .\glass_furnace.exe --sss-boundary-audit $model $lighting 64 130000 1 raw-horn
    if ($LASTEXITCODE) { throw "Horn overlap check failed" }
    foreach ($i in 1..7) {
        .\glass_furnace.exe --sss-boundary-audit $model $lighting 64 (130000 + 32*$i) 32 raw-horn
        if ($LASTEXITCODE) { throw "Horn batch failed" }
    }
} finally { Pop-Location }
python tests/subsurface/subsurface_raw.py build --compare --deep
```

`--compare` には前節の `exit-frame`、さらに `--deep` を併用する場合は順光の `thin` と `mixed` が必要です。単独の高 spp 測定では `--compare` を省きます。`--frames 0` で全体を、`--horn 0` で角を省略できます。`--deep` は `raw-horn` と最初の `raw-crop` の共通画素が一致することを検査し、重複を除いて集計します。

全体と角の切り出しは背景込みの線形 RGB を `.npy`、表示変換後を PNG に保存します。`horn-65536.npz` は先端と付け根側の離れた各32×48画素を左右に格納した前景と有効画素マスクです。

### 耳型メッシュの透過試験

**通常版で見る場合**　NumPy が使える環境で `python tests/subsurface/subsurface_ear.py build` を実行し、生成した `build/sss-ear.ply` を `assets/user/meshes/ear.ply` にコピーします。既定のユーザーモデルフォルダなら `assets/user/models/ear.json` に以下を保存し、再起動後に **Renderer → Models → Ear** を選びます。形状は高さ60 mm、既定の192分割です。ファイルはローカルで管理します。

```json
{
  "name": "Ear",
  "meshes": [
    { "file": "../meshes/ear.ply", "center": [0, 0, 0], "radius": 3.1036725, "material": "subsurface.skin-10" }
  ]
}
```

**計測する場合**　[結果と限界](research/subsurface.md#耳型メッシュの順光と逆光)。通常ビルド後、以下の試験で正投影を使い、順光と逆光、屈折と拡散をまとめて記録します。引数は正方形の一辺、4の倍数の spp、系列番号です。集計は下記のサイズ・系列専用です。

```powershell
python tests/subsurface/subsurface_ear.py build
if ($LASTEXITCODE) { throw "Ear generation failed" }
& .\tests\glass_furnace.cmd --sss-ear 320 256 0
if ($LASTEXITCODE) { throw "Ear render failed" }
foreach ($k in 1,2,3) {
    Push-Location build
    try {
        .\glass_furnace.exe --sss-ear 320 256 $k
        if ($LASTEXITCODE) { throw "Ear render failed" }
    } finally { Pop-Location }
}
foreach ($n in 96,384,192) {
    python tests/subsurface/subsurface_ear.py build --rings $n
    if ($LASTEXITCODE) { throw "Ear generation failed" }
    Push-Location build
    try {
        .\glass_furnace.exe --sss-ear 320 64 8
        if ($LASTEXITCODE) { throw "Tessellation check failed" }
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_ear.py build --report build --check-mesh --oidn build/oidn/bin/oidnDenoise.exe
```

分割数の検査を省く場合は2つ目のループと `--check-mesh` を省きます。`--oidn` とその引数を省くと未処理の PNG のみ保存します。`ear-raw.png` と `ear-oidn.png` は左が拡散、右が屈折、上が順光、下が逆光。`ear-back-layers.png` は既定の逆光を左から Beauty、無散乱で環境まで届く成分、SSS の順に表示します。全て露出倍率3.6、Soft Clip 0.8、sRGB で、背景は比較用の単色です。

[屋外光と色むら](research/subsurface.md#耳型メッシュの屋外光と色むら)の試験では、同じ192分割の耳と上記の試験用実行ファイルを使います。`$lighting` に指向性ライト付きのローカル照明 ID を指定してください。最後の引数は照明全体に加える方位角です。光源がカメラ側かどうかは出力の方向ベクトルの Z 成分で確認できます。別の照明に切り替えるときは全系列を再実行します。

屋外光では `.day` ファイルに面数、解像度、spp、系列、方位角、照明 ID、照明の値と画素をまとめます。集計には同じ照明 ID を渡します。2026-12-31 の変更前の分割形式（`.txt` と `.bin`）を集計する場合は変更前のスクリプトを使うか、次の手順で再描画してください。広い光源の試験は従来の `.bin` のままです。

```powershell
Push-Location build
try {
    foreach ($k in 0..3) {
        foreach ($angle in 0,180) {
            .\glass_furnace.exe --sss-ear 320 256 $k $lighting $angle
            if ($LASTEXITCODE) { throw "Daylight ear render failed" }
        }
    }
} finally { Pop-Location }
python tests/subsurface/subsurface_ear_daylight.py build --lighting $lighting --report build
```

`ear-daylight-256-*` は系列0、`ear-daylight-1024-*` は4系列を線形平均した画像です。左が拡散、右が屈折、上が0°、下が180°。露出は照明設定に従います。`minus-direct-sss` は最初の媒質から指向性ライトへ直接つながる散乱光だけを引いてから OIDN をかけた診断用です。

### 形状別の透過試験

[結果と限界](research/subsurface.md#平板角柱丸棒の透け方)。通常のビルド後、組み込みの Skin 1 と試験中に生成する閉じたメッシュを使用します。外部のモデルや HDRI は不要です。

```powershell
& .\tests\glass_furnace.cmd --sss-exit-shapes
```

`SHAPE` 行は中心厚み（mm）、断面の辺数（0は平板）、中心厚みの半分を単位とする横位置、視線方向の厚み（mm）、照明、屈折と拡散の Beauty、対応差の標準誤差、屈折の SSS と Transmission、屈折の Beauty の標準誤差、視線と表面法線の余弦の順です。光量は線形 Y。`white` は白色炉、`back` は真後ろ、`oblique` は真後ろから右へ60°、`front` は正面の各半角30°、`wide` は真後ろの半角45°です。

### 薄板の逆光試験

[測定結果](research/subsurface.md#薄板の逆光とtyphoon)。組み込み材質だけを使い、HDRI は不要です。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-exit-slab"
```

SLAB 行は材質、厚み、方向範囲（rear は背後半球、axial は真後ろ、oblique は斜め）、比較方式、色番号、GGX 平均、比較平均、対応差の推定標準誤差です。方式7は既定の拡散、5は内部反射を省く試験、9は多重散乱のみ拡散。変化率は（比較平均 / GGX 平均 − 1）×100 です。

### 係数の逆変換と経路の終了条件

本体のビルド後に実行します。全域の集計を含む長時間の試験です。

```powershell
.\tests\glass_furnace.cmd --sss-lut
.\tests\glass_furnace.cmd --sss-high
.\tests\glass_furnace.cmd --sss-roulette
```

`--sss-lut` は[逆変換の比較](research/subsurface.md#逆変換lutの検証)だけを実行します。各 LUT 行は IOR、粗さ、目標色、LUT・内部反射補正・Hyperion の戻り率、LUT の推定標準誤差、側面と底面への流出、LUT の単一散乱アルベドの順です。

`--sss-high` は[全域の色変換と経路の分散](research/subsurface.md#全域lutと経路の分散)を検証します。HIGH と WALK の先頭3列は IOR、粗さ、目標色です。HIGH 行は平方根で保持した場合・単一散乱アルベドに丸めた場合・Hyperion の戻り率、丸めた単一散乱アルベドと続きます。WALK 行は8192衝突までの戻り率、131072衝突時の下限と上限、下限の推定標準誤差、仮想の箱内だけを通って戻った寄与です。

VOLUME 行は通常の追跡（normal）と終了確率を使わない対照（reference）を比較します。列は方式、IOR、辺長（平均自由行程単位）、目標色、正面への戻り率、側面と背面からの出射率、正面の推定標準誤差、正面の最大寄与、平均体積衝突数、未出射数、α の丸めによる正面の差です。最後の2列は対照専用です。

`--sss-roulette` は[体積経路の終了条件](research/subsurface.md#体積経路の終了条件)を比較します。RR 行の列は条件名、方式（0 通常、1 重みのみ、2 遅い開始、3 早い開始）、系列番号、入口透過数、正面への戻り率、全出射率、全出口での最大寄与、平均体積衝突数、系列の所要時間（ms）、正面寄与の二乗平均です。終了コードは数値の健全性と方式1の無吸収時の収支を検査します。速度やノイズに合否のしきい値は設けていません。

### HDRIでの比較と出口の直接光

[HDRI での12球比較](research/subsurface.md#hdriでの12球比較)には設定済みの Lighting ID と NumPy が必要です。以下の ID は手元の値に置き換えます。指向性ライトを除く場合は末尾の 10 に続けて `sky-only` を指定します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-images ID 480 10 > build\walk.log"
python tests/subsurface/subsurface_images.py build/walk.log
```

引数は Lighting ID、正方形の辺長、系列数です。次の描画で同名の `build/walk-系列番号-方式.bin` が上書きされるため、毎回集計します。ログと同じ場所に左右比較の PNG を出力します。集計行は成分、色空間、対象、画素数、通常と候補の RGB 標準偏差、同一 spp 比、等時間換算比、通常と候補の平均 Y、Y の変化率（%）の順です。display の Y は表示 RGB の加重平均です。

[SSS の出口での直接光](research/subsurface.md#出口での直接光)を調べるには指向性ライトが有効な Lighting ID を指定します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-exit ID 480 10 > build\exit.log"
python tests/subsurface/subsurface_exit.py build/exit.log
```

ログと同じ場所にある `exit-系列番号-0.bin` を集計します。出力 PNG の左は通常の Beauty、右は SSS の出口だけを円盤4方向の平均に置換した Beauty です。計測専用の経路再生と記録を含むため、ログの時間を通常描画の性能比較には使えません。

[散乱回数の内訳](research/subsurface.md#内部散乱から光源への接続)は、入射から対象の直接光評価までに体積散乱が1回だけの寄与（single）と、直前の境界から連続2回以上の寄与（consecutive）を示します。Mean は直接光の平均 Y に占める比、Share は直接光の分散に対する共分散の比です。計測データを1画素22から28個の float に変更したので、旧データは再生成してください。

屈折モードの **Path Tracing → Subsurface → Experimental → SNEE** は[共通の推定器](../src/subsurface_snee.h)を使用します。最初の交点が均質な SSS 解析球または閉じた SSS メッシュで、IOR > 1、粗さ > 0.01、指向性ライトありの場合に限ります。粗さ 0.3 未満、0.3 以上 0.7 未満、0.7 以上の順に接続確率の倍率は 1、0.5、0.25 です。通常の出口サンプルと追加接続の両方でこの確率を MIS に含めます。球では深さに応じて間引きます。[メッシュ](research/subsurface.md#メッシュへのsnee)では倍率をそのまま確率に使います。閉じた形状かどうかの自動検査はありません。

通常版のビルド後に `tests\glass_furnace.cmd --sss-mesh` で凸・凹メッシュの遮蔽、乱数系列、通常追跡と併用の平均差を検査できます。外部モデルは不要です。

[解析球での SNEE 試験](research/subsurface.md#解析球でのsnee試験)にも指向性ライトが必要です。集計には4系列以上が必要です。偶数を推奨します。系列数の後に開始シードのオフセット（既定0）を指定できます。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-snee ID 480 12 > build\snee.log"
python tests/subsurface/subsurface_snee.py build/snee.log
```

再実行すると同名の `snee-系列番号-方式.bin` と `delta-系列番号.bin` を上書きします。次の実行前に集計してください。PNG は左が通常、右が SNEE 併用です。`-budget.png` は通常側の系列数を右の2倍にします。Y0、Y1、added、removed は線形 SSS 平均輝度と加減した寄与、diff と SE は対応ありの輝度差と標準誤差です。sd0 と sd1 は線形 SSS の RGB 標準偏差、ratio と equalTime は同一 spp 比と時間換算比です。最後の4列は表示 Beauty の標準偏差で、前半は各32 spp、後半は通常64 spp と SNEE 32 spp です。

### SNEEの長時間集積

[長時間比較](research/subsurface.md#hdriでのsnee長時間比較)では上記の実行ファイルを使い、リポジトリ直下に系列ごとの出力先を分けます。ID は指向性ライトのある同じ照明を指定します。以下は初回用です。

```powershell
$logs = foreach ($offset in 4100,6100,8100,10100,31100,33100,35100,37100) {
    $dir = New-Item -ItemType Directory "build-snee-$offset" -ErrorAction Stop
    Push-Location $dir.FullName
    try {
        ..\build\glass_furnace.exe --sss-snee ID 192 64 $offset > run.log
        if ($LASTEXITCODE) { throw "Render failed" }
        Join-Path $dir.FullName run.log
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_convergence.py @logs
```

同じ解像度・系列数で開始オフセットの重複しない偶数組を渡します。ログには照明 ID と開始オフセットが残らないため、実行時に管理してください。先頭ログの隣に左が通常、右が併用の平均 Beauty を保存します。Y0、Y1、diff、SE、z は露出後の線形 SSS の通常平均、併用平均、対応差、標準誤差、差と標準誤差の比です。half1、half2 は前後半の差。spatialRMS は平均差画像の RMS、spatialZ は前後半の差画像の内積を帰無仮説下の推定標準偏差で割った参考値です。rms0、rms1 は系列間分散から推定した平均画像の画素ごとの標準誤差の RMS、equalTime はその併用対通常比に所要時間比の平方根を掛けた値です。split0、split1 は各方式の前後半の表示 RGB 平均絶対差、displayMAE は全系列平均の方式間の表示 RGB 平均絶対差です。

### 粗さ別のSNEE接続確率

[接続確率の比較](research/subsurface.md#粗さ別のsnee接続確率)では、通常追跡を含む8設定を順番をずらして描画します。系列数は16〜64の8の倍数にします。ID は指向性ライトのある照明に置き換えます。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-rates ID 160 48 51000 > build\rates.log"
python tests/subsurface/subsurface_rates.py build/rates.log
```

出力はログと同じ場所の `rate-系列-設定.bin` と `delta-rate-系列-設定.bin` です。同じ場所で再実行すると上書きします。rates は粗さ0.1、0.5、0.9の順の倍率、sec は32 spp の平均秒数です。group は全体が −1、上から順に0、1、2です。Y0、delta、SE、z、equalTimeY は長時間集積の通常平均、対応差、標準誤差、その比、等時間換算比に相当します。

8系列ごとに通常256 spp の実測時間を予算とし、前の組の余りや超過を繰り越して最も近い枚数を先頭から取り、線形 Beauty を平均して表示変換します。spp、budgetRatio は選んだ平均 spp と通常に対する合計時間比、displaySD は表示 RGB の画素別標準偏差の RMS（0〜255）です。omitMin、omitMax は8系列の組を1つずつ除外したときの displaySD の最小・最大です。16系列では除外後に分散を求められないため NaN になります。fixedSD は全設定で256 spp に揃えたときの表示 RGB の同じ指標です。

### SNEEの予備計測

[自動選択の試験](research/subsurface.md#sneeの予備計測)では、通常追跡と倍率 1 / 0.5 / 0.25 の2候補を描画して選択を再生します。ID は指向性ライトのある照明です。解像度は4の倍数、系列数は16〜64の8の倍数にします。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-pilot ID 160 64 111100 > build\pilot.log"
python tests/subsurface/subsurface_pilot.py build/pilot.log
```

同じ場所の `pilot-*.bin`、`eval-*.bin` と対応する `delta-*.bin` は次の実行で上書きします。照明を変更する前に集計してください。scaled は分散と時間の積、matched は通常64 spp と併用32 spp の表示分散を比べます。cached は最初の matched 判定を全組に適用します。on は併用を選んだ組数、cost は通常の時間に対する予備計測の割合、budget は予備計測込みの時間比です。displaySD は前節と同じ指標です。deltaY と SE は全系列を同一 spp で比較した線形 SSS の平均輝度差と標準誤差です。

[合成照明の検証](research/subsurface.md#sneeの照明と露出の検証)では ID に uniform-front、uniform-side、uniform-back、uniform-weak を指定します。これらは試験専用の予約名で、外部の照明データは不要です。例では同じ測定を基準露出と +2 段で集計します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-pilot uniform-side 128 64 151000 > build\pilot.log"
python tests/subsurface/subsurface_pilot.py build/pilot.log
python tests/subsurface/subsurface_pilot.py build/pilot.log --stops 2
```

linear は線形 SSS の輝度分散で選ぶ方式です。linearSD は各画素の線形 SSS 輝度の標準偏差の RMS、omit は1組ずつ除いたときの最小・最大です。--stops は表示だけを変更し、線形指標にはログの基準倍率を使います。dense は予備判定後に全有効画素を使って複数の spp で通常と併用の表示ノイズを比較します。

### 色別追跡の再帰検査

リポジトリ直下から次を実行します。外部のモデルや照明ファイルは不要です。

```powershell
.\tests\glass_furnace.cmd --sss-channels
```

[8条件の回帰試験](../tests/subsurface/subsurface_channels.h)で、再衝突のたびに3色を計算する処理と、親の色だけを追跡する処理に同じ乱数を与えます。6成分、Direct Specular の内訳、処理後の乱数状態を比較します。[検証結果と速度測定](research/subsurface.md#色別追跡での再衝突)も参照してください。

### RGB共通経路の検査

[RGB 共通経路と MIS](research/subsurface.md#rgb共通経路の試験)は通常版でも選択できます。以下の試験では SNEE をオフにします。通常版のビルド後、白色炉と外部モデル不要の12球を次の順で実行します。画像比較には指向性ライトのある設定済みの Lighting ID と NumPy が必要です。

```powershell
.\tests\glass_furnace.cmd --sss-rgb-check
cmd /c "cd build && glass_furnace.exe --sss-rgb ID spheres 128 16 272000 > rgb-spheres.log"
python tests/subsurface/subsurface_rgb.py build/rgb-spheres.log
```

Dragon はローカルにモデルを登録した場合に実行できます。モデル ID が spheres 以外なら全スロットに subsurface.skin-10 を適用します。引数は照明 ID、モデル ID、正方形の辺長、系列数（集計には4以上）、開始シードのオフセットです。同じモデルの出力は上書きするので条件ごとに別の出力先を使います。作業ディレクトリはリポジトリ直下の子フォルダにしてください。

```powershell
New-Item -ItemType Directory build-rgb-dragon-288
cmd /c "cd build-rgb-dragon-288 && ..\build\glass_furnace.exe --sss-rgb ID dragon 288 8 274000 > rgb-dragon.log"
python tests/subsurface/subsurface_rgb.py build-rgb-dragon-288/rgb-dragon.log build/oidn/bin/oidnDenoise.exe
```

ログ名は rgb-モデルID.log とします。PNG の左は色別、右は共有で背景黒。末尾の実行ファイルを省略すると OIDN 比較を省きます。OIDN 版は指定 spp の最初の組を表示します。64-256 は左64 spp・右256 spp で、実測時間の比は別途確認してください。

### RGB共通経路の高spp比較

[線形輝度の比較](research/subsurface.md#rgb共通経路の高spp比較)では1フォルダ64系列を使います。各系列は32 spp。上記の白色炉をビルドした後、リポジトリ直下から実行します。ID はローカルの照明 ID に置き換えてください。

```powershell
foreach ($seed in 361000,371000,381000,391000) {
    $dir = New-Item -ItemType Directory "build-rgb-high-$seed" -ErrorAction Stop
    Push-Location $dir
    try {
        ..\build\glass_furnace.exe --sss-rgb ID dragon 64 64 $seed > rgb-dragon.log
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_rgb_convergence.py build-rgb-high-361000/rgb-dragon.log build-rgb-high-371000/rgb-dragon.log build-rgb-high-381000/rgb-dragon.log build-rgb-high-391000/rgb-dragon.log
```

同じ解像度・モデル・照明のログをシードが重複しない順に渡してください。照明 ID とシードの範囲はログから判別できません。12球の試験ではモデルを spheres、解像度を96、開始値を361000、371000、381000、391000、ログ名を rgb-spheres.log に変更します。指向性ライトなしの対照は別フォルダで開始値401000、411000の後に `sky-only` を指定し、この2ログだけで集計します。最初のログと同じフォルダに全系列の線形平均を表示変換した比較 PNG が出ます。表の percent は共通版 / 従来版 − 1 の百分率、omit-one は系列を1組ずつ外したときの範囲です。

### RGB経路共有とSNEEの統合

[検証結果](research/subsurface.md#rgb経路共有とsneeの統合)。上記の白色炉試験をビルド後、ID を指向性ライトのある照明 ID に置き換えて実行します。独立積分は外部アセット不要です。 単一散乱アルベド (0.93, 0.77, 0.51) と (0.05, 0.3, 0.9) を検査します。

```powershell
cmd /c "cd build && glass_furnace.exe --sss-rgb-integral"
cmd /c "cd build && glass_furnace.exe --sss-rgb-snee ID spheres 96 64 361000 > rgb-snee-spheres.log"
python tests/subsurface/subsurface_rgb_convergence.py build/rgb-snee-spheres.log
python tests/subsurface/subsurface_rgb.py build/rgb-snee-spheres.log
```

Dragon は `spheres 96` を `dragon 64` に、ログ名を `rgb-snee-dragon.log` に変更します。両方式で SNEE を有効にし、左が色別、右が共有です。通常の画像に加え、出口の指向性ライトの寄与を32 spp の合計で `direct-rgb-snee-*.bin` に保存します。exit direct はこれを平均した値、remaining は線形 SSS からの差し引きです。同名の出力は再実行時に上書きします。

### SNEEの散乱距離の検査

本体のビルド後、リポジトリ直下で実行します。

```powershell
.\tests\glass_furnace.cmd --sss-distance
```

RGB 経路共有時に、光源側の散乱点までの距離を選ぶ分布だけを切り替えます。従来の指数分布に[等角分布](../tests/subsurface/subsurface_distance.h)を0・25・50・75%混ぜ、粗さ3段階と RGB の組み合わせを[球内の数値積分](../tests/subsurface/subsurface_integral.h)と比較します。混合時には重みの総和と平均距離も検査します。[Dragon の全画面比較](research/subsurface.md#散乱距離の混合率)は別途実施したローカル計測です。このコマンドにメッシュや HDRI は不要です。

### SNEEの照明別の確率検査

本体をビルドした後、リポジトリ直下から実行します。最初の行で[照明の判定](../tests/subsurface/subsurface_light_rate.h)と RGB 共有時の[解析球の数値積分](../tests/subsurface/subsurface_integral.h)を検査します。2行目は粗さ0.1だけを長時間実行し、同じ乱数で倍率 1/3 と 1、0 を比較します。

```powershell
.\tests\glass_furnace.cmd --sss-light-rate
cmd /c "cd build && glass_furnace.exe --sss-light-rate-long"
cmd /c "cd build && glass_furnace.exe --sss-light-rate ID"
cmd /c "cd build && glass_furnace.exe --sss-light-rate ID 0.25"
```

後半2行では `ID` をローカルの照明 ID に置き換えます。末尾の非負の数値は指向性ライトの照度倍率で、省略時は1です。出力は法線照度、全天からの平均照度、SNEE の確率に掛ける候補倍率です。画像の描画や本体の設定変更は行いません。[Dragon の画像試験](research/subsurface.md#照明によるsnee実行確率の選択)は別途ローカルで実施しました。

[見える面での比較](research/subsurface.md#見える面と自己遮蔽によるsneeの判定)には、同じ試験用実行ファイルを使います。`ID` は照明、`MODEL` はモデルのローカル ID です。続く数値はカメラのヨー、ピッチ（度）、任意の直射倍率、任意の光の角度（度）です。

```powershell
cmd /c "cd build && glass_furnace.exe --sss-view-rate ID MODEL 60 -10"
cmd /c "cd build && glass_furnace.exe --sss-view-rate ID MODEL 75 -22 0.25 85"
```

光の角度を省くと元の照明を使います。指定時はカメラ側が0°、カメラの右が90°、奥が180°です。試験中のモデルのコピーに Skin 1（粗さ0.1）を一括適用し、正方形の画面で16、32、64、96、192分割を調べます。`hits` は対象の交点数、`incident` と `visible` は面の向きだけの場合と遮蔽も考慮した場合の平均照度です。`multipliers` は同じ順の候補倍率です。結果はコンソールに表示します。

`--sss-view-rate` が調べるのはカメラレイが最初に当たる面です。[逆光での SNEE と参照画像の比較](research/subsurface.md#逆光でのsneeと参照画像の比較)では、別途ローカルで散乱後の出口への寄与も記録しました。入口の照度だけでは、内部を通って別の面から届く光を評価できません。

### Dragonの散乱回数とノイズ

[経路別の分散](research/subsurface.md#dragonの散乱回数とノイズ)を調べるには、上記の試験用実行ファイルを再ビルドし、ID を指向性ライトが有効な照明に置き換えます。ローカルの Dragon、NumPy、デノイズ比較には OIDN が必要です。

[逆光の追試](research/subsurface.md#逆光での散乱回数と色むら)では、ローカルで最初の媒質内の散乱回数と、出口の先で同一メッシュに再衝突したかを追加で記録しました。[再衝突先の光源別の分解と、再衝突後にも SNEE を使う比較](research/subsurface.md#逆光の再衝突と光源別の寄与)と、[抽出画素の収束](research/subsurface.md#逆光での赤の収束と参照画像)、900×900の[逆光](research/subsurface.md#逆光の900px比較)と[順光](research/subsurface.md#順光の900px比較)の比較、[色比率を固定した OIDN の対照実験](research/subsurface.md#明暗の揺れと緑の比率)、[最初の媒質と再衝突の輝度を分けた対照実験](research/subsurface.md#最初の媒質と再衝突の明暗)、[散乱点を固定して SNEE の接続だけを再試行する比較](research/subsurface.md#散乱点を固定したsneeの比較)、[出口と散乱距離を分けた比較](research/subsurface.md#sneeの出口と散乱距離)、[散乱距離の重点サンプリング](research/subsurface.md#散乱距離の重点サンプリング)の全画面比較はローカルの検証に限ります。アプリで SNEE を有効にした場合、出口からの距離は現在も指数分布で選びます。下記の `--sss-orders` では再衝突分は SSS の残りに含まれます。

```powershell
$logs = foreach ($seed in 361000,371000,381000,391000) {
    $dir = New-Item -ItemType Directory "build-orders-$seed" -ErrorAction Stop
    Push-Location $dir
    try {
        ..\build\glass_furnace.exe --sss-orders ID dragon 64 64 $seed > orders-dragon.log
        if ($LASTEXITCODE) { throw "Failed at $seed" }
        (Resolve-Path orders-dragon.log).Path
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_orders.py @logs --oidn build/oidn/bin/oidnDenoise.exe
python tests/subsurface/subsurface_single.py @logs
python tests/subsurface/subsurface_blotches.py @logs --oidn build/oidn/bin/oidnDenoise.exe
```

RGB 共有と SNEE を有効にして測定します。ログは同じモデル・照明・解像度・系列数、異なるシード範囲で揃えます。OIDN がない場合は `--oidn` とその引数を省きます。画像と出口直接光に加え、`classes-*.bin` に通常側の単一散乱・連続散乱・その他、追加接続、通常側からの減算分を画素ごとに RGB で記録します。off reconstructed は連続散乱の追加接続を減算分と入れ替えた値です。shares は順に単一、連続、その他、SSS 全体の集計ではさらに残りの成分を表します。fixed は −1 が元画像、0〜3 がその順の成分だけ系列平均に固定した Beauty です。

[色むらの広がり](research/subsurface.md#色むらの広がりと緑の比率)の集計には OIDN が必要です。各ログは8の倍数の系列数で合計16系列以上を用意します。7×7の内部領域が必要です。G-R と g% は1、3、5、7画素幅の順です。追加比較は上の @logs を開始種順に保ち、後述の boundary ログを同じ開始種順に先頭から渡します。条件と開始種は手動で揃えてください。各 boundary の系列数は対応する orders 以下にします。

```powershell
python tests/subsurface/subsurface_blotches.py @logs --oidn build/oidn/bin/oidnDenoise.exe --boundary build/boundary-dragon.log build-boundary-371000/boundary-dragon.log
python tests/subsurface/subsurface_blotches.py @logs --oidn build/oidn/bin/oidnDenoise.exe --scales 0.07512059 1 10
```

[単一散乱の内訳](research/subsurface.md#dragonの単一散乱と内部反射)を調べる場合は、新しい空の出力先を使います。再ビルドした同じ計測で `single-*.bin` に8分類の RGB を記録します。添字は「散乱前の内部反射あり × 4 ＋ 散乱後の内部反射あり × 2 ＋ 出口の2回目以降の微小面 × 1」です。各フラグは0か1。追加の集計は OIDN 不要です。no reflections は添字0と1、eligible は0と4を合算した後に分散を求めます。両者は重複します。shares は各分類と単一散乱、出口直接光、SSS 全体の共分散をそれぞれの総分散で割った百分率です。Omit は単一散乱の分散が最大の1画素を除いた感度検査です。

### Arnoldの粗さとSSSの色むら

[結果](research/subsurface.md#arnoldの粗さとsssの色むら)。[旧比較](research/subsurface.md#dragonとarnoldの色むら)の面法線 Dragon を使い、Standard Surface の `specular_roughness` を0、0.1、0.5、`AA_seed` を1、5300、5301に設定。各組で Beauty（RGBA）と `sss`（RGB）を Box で別々に線形 EXR に出力します。負値を0にして各全画面に単独で OIDN RT CPU HDR を適用し、下記と同じ倍率、Soft Clip、sRGB で表示します。

透かし付き画像のため、下記のモデルマスクのうち上から155行に限ります（11,221画素、17×17の有効窓3,786か所）。背中は左上 (80,127) の16×12画素です。各画像で G−R の空間標準偏差と色差 RMS を計算し、別途、同じ乱数指定の粗さ0との差の絶対値をマスク内の全 RGB で平均します。各値は3組の中央値で比較します。

### GGX境界での1枚の色むら

[測定条件と結果](research/subsurface.md#ggx境界での1枚の色むら)。正方形の線形 Beauty を同じカメラ・露出前・同じ spp で用意します。NPY 形式で各ファイルは上から順に H×W×3 の RGB、マスクは画素中心のレイがモデルに当たる H×W の真偽値です。背景を含めた全画面を使います。Mitsuba の RGB 出力はそのまま、Cycles の32 bit RGB EXR は表示変換せずに読み出します。

```powershell
$frames = 0..5 | ForEach-Object { "build/frames/beauty-$_.npy" }
$reference = 6..17 | ForEach-Object { "build/frames/beauty-$_.npy" }
python tests/subsurface/subsurface_spatial.py build/frames/mask.npy @frames --reference @reference
```

参照を用意しない場合は `--reference` 以降を省略します。各画像と、線形で平均した画像を別々に OIDN に通します。主指標は各1枚の表示色で、中心5×5と周囲を含む17×17の平均 a*、b* の差ベクトルの RMS。参照ありの場合は、同じ中心で参照の差ベクトルを引いた後の RMS も出します。系列間の変動は別欄です。288² の場合は旧 Arnold 比較の背中・頭の G−R も量子化前に測ります。

### Dragonの出口応答の比較

[初回の境界での比較](research/subsurface.md#dragonの出口応答の比較)。前節の試験用実行ファイルをビルド後、ID を指向性ライトのある照明に置き換え、ローカルの Dragon で実行します。

```powershell
cmd /c "cd build && glass_furnace.exe --sss-boundary ID dragon 64 32 361000 > boundary-dragon.log"
python tests/subsurface/subsurface_boundary.py build/boundary-dragon.log
```

開始値を371000に変えて再測定する前に集計してください。同名のバイナリを上書きします。各ファイルの先頭は通常の RGB 比較の画像、後半は同じ経路の初回出口で記録した屈折と拡散の直接光 RGB の合計です。どちらも SNEE は無効です。

### 初回出口の直接光と表示の色むら

[表示比較](research/subsurface.md#初回出口の直接光と表示の色むら)には前項の boundary-dragon.log と同じ場所にあるバイナリを使います。開始種ごとに別フォルダで実行してください。

```powershell
python tests/subsurface/subsurface_exit_display.py build/boundary-dragon.log --oidn build/oidn/bin/oidnDenoise.exe
python tests/subsurface/subsurface_exit_display.py build/boundary-dragon.log --oidn build/oidn/bin/oidnDenoise.exe --split
python tests/subsurface/subsurface_exit_display.py build/boundary-dragon.log --oidn build/oidn/bin/oidnDenoise.exe --split --group 8
```

GGX は元の Beauty、omit は初回出口の直接光を除いた診断、diffuse は同じ寄与を拡散で置換した診断です。--split は置換の代わりに元の寄与と残りを別々にデノイズして線形加算します。--group は線形平均する32 spp 画像の枚数です。

### Dwivediの検算

[方向と距離の誘導](research/subsurface.md#dwivediによる方向と距離の誘導)は試験専用です。通常版のビルド後に次を実行します。ID は同じ指向性ライト付きの照明に置き換えます。開始種別に空の出力先を使ってください。

```powershell
tests\glass_furnace.cmd --sss-dwivedi
if ($LASTEXITCODE) { throw "Dwivedi check failed" }
foreach ($seed in 361000,371000) {
    New-Item -ItemType Directory "build-dw-$seed" -ErrorAction Stop
    Push-Location "build-dw-$seed"
    try {
        ..\build\glass_furnace.exe --sss-dwivedi ID 64 64 $seed | Out-File -Encoding utf8 cap7.log
        if ($LASTEXITCODE) { throw "Render failed" }
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_dwivedi.py build-dw-361000/cap7.log build-dw-371000/cap7.log --oidn build/oidn/bin/oidnDenoise.exe
```

引数なしの検算で SPHERE は位置、項目、独立積分、推定値、標準誤差の順です。項目は RGB ごとに境界到達、衝突、境界到達方向の余弦の一次モーメントです。FURNACE は視線余弦、色番号、通常、誘導、差の標準誤差です。画像集計は64系列を使い、--oidn を省くとデノイズ前のみを比較します。

### DragonのRGB共有とSNEEの高spp比較

[収束の検証](research/subsurface.md#dragonのrgb共有とsneeの高spp比較)は両方式で SNEE を有効にしたまま、32 spp の対を64組ずつ8回計測します。前節と同じ実行ファイルとローカルの照明 ID、Dragon が必要です。出力フォルダを新規作成します。

```powershell
$logs = foreach ($seed in 361000,371000,381000,391000,401000,411000,421000,431000) {
    $dir = New-Item -ItemType Directory "build-rgb-snee-$seed" -ErrorAction Stop
    Push-Location $dir
    try {
        ..\build\glass_furnace.exe --sss-rgb-snee ID dragon 64 64 $seed > rgb-snee-dragon.log
        if ($LASTEXITCODE) { throw "Failed at $seed" }
        (Resolve-Path rgb-snee-dragon.log).Path
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_rgb_convergence.py @logs
```

系列順にログを渡します。各時点の平均に全系列共通の画素を使います。block は各ログ単独、excluding first log は最初のログを除いた集計です。paired bootstrap は32 spp の画像対を単位に復元抽出し、共有平均 / 色別平均 − 1 の百分率の2.5、97.5パーセンタイルを出します。各項目20,000回、乱数シード71391。omit-log はログを1つずつ除いた相対差の範囲です。

### SNEEの高spp参照

[参照画像との比較](research/subsurface.md#sneeの高spp参照)では、白色炉の実行ファイルをビルド後、リポジトリ直下で以下を実行します。初回用です。照明は side、front、back、weak から選びます。試験、参照2組、予備を異なるシード範囲で作ります。

```powershell
$id = 'side'
foreach ($seed in 151000,201000,301000) {
    $dir = New-Item -ItemType Directory "build-$id-$seed" -ErrorAction Stop
    Push-Location $dir.FullName
    try {
        ..\build\glass_furnace.exe --sss-pilot "uniform-$id" 128 64 $seed > pilot.log
        if ($LASTEXITCODE) { throw "Render failed" }
        if ($seed -eq 151000) {
            ..\build\glass_furnace.exe --sss-deep-pilot "uniform-$id" 128 64 401000 > deep.log
            if ($LASTEXITCODE) { throw "Pilot failed" }
        }
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_reference.py "build-$id-151000" "build-$id-201000" "build-$id-301000" --deep
```

集計は64系列、倍率0.25専用です。引数は評価、参照A、参照Bの順です。ログに照明名とシードは含まれないため実行時に管理します。mode 0 は通常、1 は併用。2列の誤差は左が通常参照、右が併用参照です。--deep を省略すると追加の予備データは不要です。--stops で表示露出のオフセットを複数指定できます（既定 0 2）。

### 単一散乱の平面試験

[平面での逆屈折](research/subsurface.md#平面での単一散乱の逆屈折)は照明・モデル不要です。上記の試験用ビルドと同じ準備で実行します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-plane"
```

PLANE の先頭3列は粗さ、外側の光源角度（度）、法線方向の光学的深さ。ref と mean は求積と逆屈折の標本平均、z は差を逆屈折の求積分散から得た標準誤差で割った値です。ordinary と reverse は1試行の分散の求積値、ratio は前者を後者で割った値、reverseMC は標本分散です。各軸256点と512点で平均と通常側二次モーメントの相対変化が各0.01%未満、逆屈折分散の相対変化が1%未満、平均差が5標準誤差と求積変化量の和未満であることを検査します。

### 単一散乱の有限三角形試験

[有限三角形と MIS](research/subsurface.md#有限三角形の逆屈折とmis)も平面試験と同じ準備で実行します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-triangle"
```

TRI の先頭は粗さ、光源角度（度）、辺のオフセット。hit は逆屈折の面内率、ref は面積求積の平均です。mean、var、z は通常、逆屈折、両方を1回ずつ使う MIS の順で、標本平均、求積分散、平均差を求積分散に基づく標準誤差で割った値です。misVarMC は MIS の標本分散。gain は通常2回の平均の分散を MIS の分散で割った値です。各軸128点と256点の平均と分散の相対変化がそれぞれ0.01%、0.1%未満、面内率と3方式の平均差が各5標準誤差未満であることを検査します。

### 単一散乱の複数面試験

[面選択と遮蔽](research/subsurface.md#複数面の逆屈折と遮蔽)は一時 OBJ を生成して本体のメッシュ交差処理で調べます。照明や Dragon は不要です。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-faces"
```

FACES の先頭は切断位置（2 は隣接のみ、0.5 は部分遮蔽、0 は片面を完全遮蔽）、外側の遮光板、粗さ、方式（0 一様、1 予備計測、2 偏った選択、3 共通方向）。prob は各面の方向密度に掛ける係数です。方式3は面選択がなく全て1です。ref と mean は独立積分と標本平均、hit は逆屈折の採用率。hidden は遮光板で遮られず奥の正側の面を選んで手前に当たった回数、blocked は面選択との一致を問わず最初の交点から遮光板に当たった回数です。var と mc は MIS の求積分散と標本分散、gain は通常2回の平均との分散比。平均と採用率の差（z、zh）は各5標準誤差未満、面別平均の差（face）は二次モーメントから得た標準誤差上限の5倍未満を検査します。

### 単一散乱の折れ面試験

[法線別の GGX と自己遮蔽](research/subsurface.md#折れた面の逆屈折と自己遮蔽)は一時 OBJ と本体の交差処理を使います。照明・モデルの準備は不要です。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-fold"
```

先頭3列は面 A・B の粗さと A の選択確率。PANEL は面番号（0 が A）、求積平均と標本平均、標準誤差単位の差、追加側の採用・内部遮蔽・外側自己遮蔽の件数と各頻度の標準誤差単位の差を示します。FOLD は合計の平均と分散（var が求積、mc が標本）、面別平均・二次モーメントの各軸128点から256点への最大相対変化 drift、面別の平均と頻度の最大絶対スコア maxZ です。境界両側の18本の判定、drift が0.01%未満、平均・頻度の差が各5標準誤差未満であることを検査します。

### 単一散乱の面選択試験

[傾き積分と BVH](research/subsurface.md#傾き積分とbvhによる面選択)は上記の折れ面と同じ準備で実行します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-slope"
```

SLOPE の先頭は A と B の粗さ、方式（0 三角形一様、1 全三角形の傾き積分、2 階層選択、3 平面一様、4 平面の傾き積分）。B は選択確率、matched と accepted は選択領域に入った回数と遮蔽検査後の採用数。ref は折れ面の独立積分、mean と var は MIS の標本平均と標本分散。ms は試行ループ全体、cold は分布を毎回作り直す選択1回の平均マイクロ秒です。確率和、生成と逆評価の一致、平均と B 選択率の差（z と zB が各5標準誤差未満）を検査します。

### 単一散乱の三角形内部試験

[三角形内部の GGX 重点サンプリング](research/subsurface.md#三角形内部のggx重点サンプリング)は面選択試験と同じ準備で実行します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-inside"
```

SLOPE の方式番号は BVH 選択方式です。直後の INSIDE が比較方式（0 面外棄却、1 面内一様、2 面内 GGX、3 平面集約）を示します。attempts は面内生成の平均候補数、rounded は浮動小数点変換後に重心座標の最小値が負になった回数です。面内生成では最小値が −10⁻⁵ 以上で、往復変換後の密度の相対差が0.1%未満であることを検査します。ms はこの検査も含みます。

### Dragonの固定散乱点試験

[面探索の精度と費用](research/subsurface.md#dragonの固定散乱点での面探索)にはローカルの dragon モデルと指向性ライト付き照明が必要です。ID は照明の識別子に置き換え、build から実行します。候補の照合は上位16面が存在する場合を想定しています。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-dragon-search ID > build\dragon-search.log"
```

POINT は格子の行列と散乱点、REF は粗さ、面積積分の細・粗の合計と最大寄与面 ID。SEARCH は探索予算（0 全走査、1 距離順128面）、評価面数、候補数、全走査の上位16面との一致数、最大寄与面を含むか、寄与の捕捉率、探索時間の中央値（µs）です。VISIBLE は同じ予算で上位128面まで重心を調べ、16面が見つかるまでの採用数、内部・外側での遮蔽数、採用分の捕捉率、追加検査時間（µs）です。格子3行4列では探索をさらに拡大します。点が内部にあり、積分の細粗差が2%以内であることなどを確認します。探索精度に合格閾値は設けていません。

同じ地点の[等時間比較](research/subsurface.md#dragonの固定点での等時間比較)では面 ID を使います。先にリポジトリ直下で `run.cmd --build-only` を実行して mesh.obj を更新し、同じ場所で次を実行します。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-mis ID > build\dragon-mis.log"
```

BLOCK は地点番号（行×10＋列）、粗さ、方式（0 通常、1 併用）、32区間の総試行数、区間平均の平均と標本分散。MIS は地点番号、粗さ、細積分の平均・通常分散・併用分散、通常側の重みが1の領域の二次モーメント、面内一様への切替確率、粗積分の平均・通常分散・併用分散、通常・併用の試行時間（µs）、通常の標本平均・分散、併用の標本平均・分散、等時間換算の分散比です。固定試行数の併用平均と細積分の差が8標準誤差＋基準の2%を超えると失敗します。等時間の優劣は判定条件に含めません。

[面選択と面内分布の切り分け](research/subsurface.md#dragonの面選択と面内分布の切り分け)は同じ準備で `tests\glass_furnace.cmd --sss-dragon-split ID` を実行します。4行1列、粗さ0.1だけを対象にします。PEAK は面 ID、旧スコアと面内座標でのピーク内包判定、旧質量。SPLIT は分割係数、全寄与と候補内寄与、現行・面のみ参照・面内のみ参照・両方参照・面内質量で再配分の各分散です。FACE は面 ID、現行確率、候補中の寄与率、現行の併用二次モーメントへの寄与、再配分確率、面内質量、光源余弦。MC は方式（1 面のみ参照、4 面内質量で再配分）、標本平均と分散。各2系列の平均が分割係数0.01875の積分値と0.5%以内で一致することを確認します。

[17地点での面選択確率の再配分](research/subsurface.md#dragonの面選択確率の再配分)は同じ準備で `tests\glass_furnace.cmd --sss-dragon-mass ID` を実行します。BLOCK の方式2と MIS と同じ列順の MASS が再配分です。MIS と MASS で通常追跡の標本・時間を共有します。各方式の等時間換算値は分散×時間です。複数地点の比較は方式ごとに換算値を合計してから比を取ります。各地点の比の平均とは異なります。

[屈折ピーク判定による部分補正](research/subsurface.md#dragonの屈折ピーク判定による部分補正)は `tests\glass_furnace.cmd --sss-dragon-peak ID` で4方式を比較します。BLOCK の方式3と SELECT が部分補正で、列は MASS と同じです。CHANGE は地点、粗さ、面 ID、従来と面内座標の内包判定（1 が内側）、補正前の面選択確率です。全確率が従来と同じ場合は固定試行の標本和と二乗和が一致することを確認し、積分結果は再利用します。

[探索範囲と採用面数の比較](research/subsurface.md#dragonの探索範囲と採用面数)は `tests\glass_furnace.cmd --sss-dragon-coverage ID` で粗さ0.5だけを計測します。GROUP は地点、分類（0 採用、1 訪問済み正スコアで未採用、2 訪問済み非正スコア、3 未訪問）、非ゼロ寄与面数、寄与合計、通常追跡の二次モーメント合計、同最大面の ID と値、訪問順と128面予算での順位、実訪問数。順序は1始まりで、該当なし・診断範囲外は0です。COVER は地点、探索予算、採用上限、採用数、平均、併用分散、候補外の二次モーメント、粗積分の併用分散、中央時間（µs）、固定試行の平均・分散です。

[中間予算と部分補正](research/subsurface.md#dragonの探索予算12通りの比較)では探索予算128・256・384・512と採用上限16・32・64を全組み合わせで測ります。次の ID は手元の照明識別子に置き換えます。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-coverage ID > build\grid.log"
cmd /c "tests\glass_furnace.cmd --sss-dragon-coverage-peak ID > build\grid-peak.log"
python tests/subsurface/subsurface_dragon_coverage.py build/grid.log
python tests/subsurface/subsurface_dragon_coverage.py build/grid-peak.log
```

[集計](../tests/subsurface/subsurface_dragon_coverage.py)の score は各ログ内の128 / 16を100とする等時間換算分散合計です。wins は改善地点数、median_ratio と worst_ratio は地点別の倍率の中央値と最大値。1地点を除いて最小の組み合わせが変われば、その地点と新しい組み合わせを表示します。補正の有無で基準が変わるため、ログ間の比較には換算分散の合計そのものを使います。

### Dragonのランダム散乱点試験

[ランダムな初回散乱の比較](research/subsurface.md#dragonのランダムな初回散乱)には上記と同じモデルと照明が必要です。ID を置き換えてリポジトリ直下から実行します。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-random ID > build\flights.log"
python tests/subsurface/subsurface_dragon_random.py build/flights.log
```

FLIGHT は系列、地点番号、抽選番号、散乱点 XYZ、平均自由行程単位の飛行距離、細・粗積分の平均。RISK は系列、地点番号、方式（0 通常追跡、1 従来128 / 16、2 384 / 64、3 384 / 64部分補正）、細・粗積分の分散、中央値時間（µs）、標本平均・分散、候補外二次モーメント。BATCH は系列、入射レイ数、命中数、透過数、出口なし・内外判定不一致の件数、採用数です。

[集計](../tests/subsurface/subsurface_dragon_random.py)の fixed_score は各点の分散×時間の平均、mixed_score は地点間分散を加えた分散×平均時間です。wins_vs_128 は fixed_score の地点別比較です。どちらも低いほど効率が良く、入口の費用は除いています。Break-even shared cost は通常と部分補正の mixed_score が並ぶ共通費用の試算です。

### Dragonの画素別等時間試験

[共通処理を含む画素別比較](research/subsurface.md#dragonの画素別等時間比較)では、上と同じ準備で2組の画素を測ります。ID は同じ照明の識別子に置き換えます。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-pixels ID > build\pixels-a.log"
cmd /c "tests\glass_furnace.cmd --sss-dragon-pixels-repeat ID > build\pixels-b.log"
python tests/subsurface/subsurface_dragon_pixels.py build/pixels-a.log build/pixels-b.log
```

[集計](../tests/subsurface/subsurface_dragon_pixels.py)には1組だけでも指定できます。PIXEL は画素 XY、区間番号（−1 は1,024試行固定）、方式（0 通常、1 従来128 / 16、2 部分補正384 / 64）、試行数、初回散乱数、実時間 µs、平均と標本分散です。timed_var は画素ごとの区間平均の標本分散を全画素で平均した値、fixed_var_us は固定試行での画素ごとの分散×1試行時間を平均した値です。

`tests\glass_furnace.cmd --sss-dragon-replay ID` は2組目の画素 (521, 732)、区間3、方式2の先頭37試行を時間制限なしで再生します。REPLAY は寄与1以上の試行番号（0始まり）、通常側と接続側の値、通常側の命中面 ID、通常側の重み、探索面数、訪問順と上位128件内の順位（0 は該当なし）。PREFIX は37試行の平均と分散です。同じモデル、照明、乱数列での診断用です。

### Dragonの遠方を含む出口方向試験

[光源方向の重点サンプリング](research/subsurface.md#dragonの光源方向による遠方の面のサンプリング)は前節と同じ準備で実行します。ID は同じ照明識別子に置き換えます。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-replay ID > build\replay.log"
cmd /c "tests\glass_furnace.cmd --sss-dragon-far ID > build\cap.log"
python tests/subsurface/subsurface_dragon_pixels.py --far build/cap.log
```

再生の DISTANCE は面 ID、全探索した場合の訪問順、距離、平均自由行程を単位とした距離、内部方向と光源方向の内積、面法線と光源方向の内積。CAP は幅、方向 PDF、通常側の重み、重み付き寄与。CHECK_CAP は方式、面積積分の平均、標本平均、標準誤差で、差が6標準誤差＋基準の0.5%を超えると失敗します。

`--sss-dragon-far` は2組を順に計測し、PIXEL の方式番号はこの試験用です。0 通常、1 部分補正384 / 64、2 部分補正＋光源方向 GGX、3 一様方向、4 光源方向 GGX。通常追跡は全方式に含みます。集計には全128画素の単一ログを使います。

[未使用64画素の粗さ・照明別比較](research/subsurface.md#dragonの光源方向と提案幅)では同じ ID を両方に指定します。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-sweep ID > build\sweep.log"
cmd /c "tests\glass_furnace.cmd --sss-dragon-sharp ID > build\sharp.log"
python tests/subsurface/subsurface_dragon_sweep.py build/sweep.log build/sharp.log
```

SWEEP は粗さ、照明番号（水平回転90°単位）、画素番号、組、方式、試行数、時間 µs、平均、分散です。組 −1 は256試行固定、0〜15は各3 ms。方式は0 通常、1 範囲内一様、2 GGX 幅＝粗さ²、3 GGX 幅0.25。SHARP は粗さ0.1で照明番号、画素番号、組、方式、平均、分散を記録します。各組4,096試行固定です。等時間の実測だけを集計する場合は第2ログを省略できます。

[低粗さの突出経路](research/subsurface.md#dragonの低粗さの突出経路)は前節と同じ Dragon、照明、カメラを使います。前回の最大分散画素3点を固定しており、別の照明では選び直しが必要です。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-outliers ID > build\outliers.log"
```

PEAK は照明番号、画素 X・Y、最大試行番号、標本分散、最大値、二乗和の占有率、面 ID、光学距離、内部方向と光源方向の内積、面法線と光源方向の内積です。RESPONSE は照明番号、高さ平均応答、最大値との比（許容差1%）。AREA は照明番号、分割係数、積分平均、対象面の積分、対象面の二次モーメント比、通常・一様併用・幅0.01併用・幅0.25併用の分散です。最終2段の平均差は0.5%未満を要求します。FIXED は照明番号、積分平均、幅0.25の標本平均、標準誤差です。差が6標準誤差＋積分平均の0.5%を超えると失敗します。

[混合分布の試験](research/subsurface.md#dragonのggx提案幅の混合)も同じ照明を指定します。

```bat
cmd /c "tests\glass_furnace.cmd --sss-dragon-mixture ID > build\mixture.log"
python tests/subsurface/subsurface_dragon_mixture.py build/mixture.log
```

MOMENT は照明番号、幅0.01の選択確率、固定点での条件付き分散です。FIXED は5%混合を検算します。COST と MIX は照明番号、画素番号、組、選択確率、1試行の時間 µs、平均、標本分散です。集計は直列の COST の時間と並列の MIX の分散を使います。cost_ratio% は分散×時間の合計の幅0.25単独比です。

### 単一散乱MISの本体比較

[Dragon での比較](research/subsurface.md#dragonの単一散乱misの本体統合)。通常版ビルド後、最初の検査は外部モデル不要です。画像試験は設定済みの Dragon、指向性ライトありの照明 ID、NumPy を使います。各ログの名前は cap と設定番号です。同じ設定で再実行すると前の画像を上書きします。

```powershell
.\tests\glass_furnace.cmd --sss-cap-check
Push-Location build
try {
    foreach ($i in 0,1,2,3) {
        .\glass_furnace.exe --sss-cap ID $i 96 8 653700 > "cap$i.log"
        if ($LASTEXITCODE) { throw "Image comparison failed" }
    }
    python ..\tests\subsurface\subsurface_cap.py --oidn oidn/bin/oidnDenoise.exe cap0.log cap1.log cap2.log cap3.log
} finally { Pop-Location }
```

設定番号のビット0は RGB 共有、ビット1は SNEE。続く引数は画像の一辺、系列数、開始種です。各系列で単一散乱 MIS オフとオンの32 spp を測り、全系列で完全に前景の画素を集計します。表示は Soft Clip 0.8、sRGB。var% は分散比、time adj% はさらに平均時間比を掛けた値です。--oidn を省略するとデノイズ比較を省きます。

### 単一散乱MISの表示分散

[表示範囲別の分解](research/subsurface.md#単一散乱misの表示分散の逆転)は前節のログ、cap-*.bin、direct-cap-*.bin を使います。後半の再測定は上書きを避けるため別の空の作業フォルダで実行してください。ID は前節と同じ照明です。

```powershell
python tests/subsurface/subsurface_cap_range.py --oidn build/oidn/bin/oidnDenoise.exe build/cap0.log build/cap1.log build/cap2.log build/cap3.log
New-Item -ItemType Directory build-cap-pool -ErrorAction Stop
Push-Location build-cap-pool
try {
    ..\build\glass_furnace.exe --sss-cap ID 3 64 64 853102 > cap3.log
    if ($LASTEXITCODE) { throw "Image comparison failed" }
    python ..\tests\subsurface\subsurface_cap_range.py cap3.log
} finally { Pop-Location }
```

PowerShell 7 と NumPy を使用。--oidn は任意です。pooled は線形画像を系列順にまとめた結果です。share% は露出後の区間 [0,0.8)、[0.8,1)、[1,4)、[4,16)、[16,100)、[100,∞) の順で、系列ペアの大きい側の値で分類した分散の構成比です。delta% of off はオフの総分散に対する各区間の増減です。

### 単一散乱MISの参照比較

[表示平均のずれとノイズ](research/subsurface.md#単一散乱misの高spp参照比較)は前節の build-cap-pool と別の開始種で作った2組を使います。ID と Dragon の設定を揃え、評価用と参照用の種の範囲が重ならないようにします。各ログに開始種は記録されません。

```powershell
foreach ($seed in 905000,906000) {
    New-Item -ItemType Directory "build-cap-$seed" -ErrorAction Stop
    Push-Location "build-cap-$seed"
    try {
        ..\build\glass_furnace.exe --sss-cap ID 3 64 64 $seed > cap3.log
        if ($LASTEXITCODE) { throw "Reference render failed" }
    } finally { Pop-Location }
}
python tests/subsurface/subsurface_cap_reference.py --oidn build/oidn/bin/oidnDenoise.exe build-cap-pool/cap3.log build-cap-905000/cap3.log build-cap-906000/cap3.log
```

最初が評価ログ、次の2つが参照ログです。--oidn を省略するとデノイズ前だけを比較します。各2列の順序は単一散乱 MIS オフ、オン。delta MSE はオンからオフを引いた値です。alternate deltas は参照を各半分、オフだけ、オンだけに変更した場合の差です。

### 単一散乱MISの固定画素

[長時間試験](research/subsurface.md#単一散乱misの固定画素での収束)は上記の64×64と同じ設定で実行します。評価ログを用意していない場合は --evaluation 以降を省略できます。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-cap-long ID 64 1150000 > build\long.log"
python tests/subsurface/subsurface_cap_long.py build/long.log --evaluation build-cap-pool/cap3.log
```

ID の後は系列数（偶数4〜64）と開始種。1系列は画素ごとに32 spp×512組です。long-cap-*.bin と direct-long-cap-*.bin は再実行で上書きされるため、複数回実行する場合はログと一緒に別フォルダに保管します。解析はオフ、オンの順で、差はオンからオフを引きます。評価ログは開始種の範囲が重ならない64系列を使います。

### 単一散乱MISの寄与の検算

[画素 (18,28) の検算](research/subsurface.md#単一散乱misの寄与の検算)では、前項と同じ照明 ID、系列数、開始種を使います。前項の出力がなければ --paired 以降を省略します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-cap-audit ID 64 1150000 > build\audit.log"
cmd /c "tests\glass_furnace.cmd --sss-cap-check ID 64 1150000 > build\audit-full.log"
python tests/subsurface/subsurface_cap_audit.py build/audit.log build/audit-full.log --paired build/long.log
```

最初のコマンドが build に audit-*.bin を生成します。2番目は同じファイルを読み、出口の積分と通常経路の再抽選を行います。ファイル名には照明や材質を含まないので、条件を変えたら最初から実行します。対象は Dragon 単体、Skin 1、提案幅0.25、RGB 共有、SNEE 有効です。出力の added と removed は正の輝度量で、net はその差です。

### 単一散乱MISの入口と出口の乱数

[乱数の組み合わせの検査](research/subsurface.md#単一散乱misの入口と出口の乱数)は上と同じ画素で、カメラから32通りの開始種を試します。前項のファイルは不要です。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-cap-seeds ID 64 4000000 > build\seed-32.log"
python tests/subsurface/subsurface_cap_seeds.py build/seed-32.log
```

各開始種で64系列を実行し、系列ごとに初回散乱点の出口の乱数状態をそのまま使う場合（original）、点の間で並べ替える場合（shuffled）、新しく生成する場合（fresh）を比較します。added は追加接続、integral は一様立体角による別推定です。集計には NumPy が必要です。

### 単一散乱MISの追加接続数

[追加接続の分散比較](research/subsurface.md#単一散乱misの追加接続数)は[参照比較](#単一散乱misの参照比較)の評価用・参照用3組の出力を使います。評価用の照明 ID、解像度、系列数、開始種を一致させてください。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-cap-rays ID 64 64 853102 > build\cap-rays.log"
python tests/subsurface/subsurface_cap_rays.py build/cap-rays.log build-cap-pool/cap3.log build-cap-905000/cap3.log build-cap-906000/cap3.log --oidn build/oidn/bin/oidnDenoise.exe
```

cap-rays-*.bin はログと同じ場所に置きます。1本目の追加寄与と、2本目から4、16、64本目までの累計を保存します。mix は追加接続1本の MIS オンとオフを線形空間で混合し、数字はオンの比率です。--oidn を省略するとデノイズ前のみを集計します。

### 初回散乱点の追加と等時間比較

[初回散乱の追加試験](research/subsurface.md#初回散乱点の追加と等時間比較)には前節の3組の画像と cap-rays-*.bin が必要です。ID は共通の照明です。計時用のフォルダは空のものを使います。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-cap-flights ID 64 64 7230000 256 > build\flight-723.log"
cmd /c "cd build && glass_furnace.exe --sss-cap-flights ID 64 32 7220000 128 > flight-722.log"
New-Item -ItemType Directory build-flight-base -ErrorAction Stop
cmd /c "cd build-flight-base && ..\build\glass_furnace.exe --sss-cap ID 3 64 16 853102 > cap3.log"
python tests/subsurface/subsurface_cap_flights.py build-cap-pool/cap3.log build-cap-905000/cap3.log build-cap-906000/cap3.log build-flight-base/cap3.log build build/flight-723.log build/flight-722.log --oidn build/oidn/bin/oidnDenoise.exe
```

追加試験の引数は照明、正方形の一辺、系列数、開始種、追加試行数です。各系列の flight-*.bin とログを同じフォルダに置きます。時間の比はマシンに依存します。集計の秒数を確認してください。











### SNEEの検算

[SNEE の独立積分](research/subsurface.md#sneeの独立積分)は照明ファイル不要です。単位球内の散乱点からもう1回散乱して最初の微小面で透過する寄与を比較します。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-integral"
```

`integral` は各軸64、128、256点の求積値、`ordinary` は通常追跡、`combined` は SNEE 併用です。error と SE は256点の基準値に対する相対差と標準誤差、z は差を標準誤差で割った値です。additional term は併用のうち追加接続だけの平均を基準値で割った値です。128点と256点の相対差が0.1%以上、または各方式の絶対差が5標準誤差と求積値の変化量の和を超えると失敗します。

[固定始点の方向別検算](research/subsurface.md#固定始点の方向別検算)では、同じ区間を半径の半分から開始し、角度5通り×粗さ3通りで測ります。

```powershell
cmd /c "tests\glass_furnace.cmd --sss-angles"
```

`reference` は48次の角度展開、`coarse` は求積点を減らした値、`truncated` は36次で打ち切った値です。基準値からの変化量の大きい方を上記の判定に使います。

## 調査記録

- [Stanford Dragon の検証](research/dragon.md) — 形状検査、白色炉、解析球との比較、Cycles・Mitsuba との Glass、Green Glass、Rough Glass の比較。モデルは同梱していません。旧 Arnold 保存画像は[Dragon の向き](research/dragon.md#maya-の形状の向き)が異なるため材質比較から除外しました。[Kick での比較](research/dragon.md#kick-での比較)では、Chromium の輝度差を光路別に測り、導体フレネル式の影響を調べました。

- [ガラスの反射・透過と Arnold Standard Surface の比較](research/arnold-transmission.md) — 内部反射と Shadow Density、Maya の球間バウンス設定による球内反射の消失、円盤光源と OIDN の検証。解析球で TTT と TRT の球内反射、粗い面の全反射条件、長い光路での微小面衝突回数と入射角別・深度別の寄与、均一白環境での減衰と入口固定時の透過応答、半球平均の測定と Autodesk が公表した相反性の制約、Cycles の GGX 補償との違い、屈折率・粗さ・光路別の深度制限を調べ、Skydome の影を切り分け、実用角の円盤による増分を 12 組の乱数シードで測定。12 球では透過サンプル数と周囲の球が輝点に及ぼす影響を 24 シードで検証。

- [太陽を含む Skydome の検証](research/dragon.md#太陽を含むskydomeの検証) — Rough Glass の透過成分で同じ描画時間に換算したノイズが約12倍になったため、Skydome 単独方式は不採用。Directional Light 併用を継続する。

## TODO

- [x] [RGB 共有で無散乱透過が消える問題](research/subsurface.md#rgb共有での無散乱透過)を修正し、回帰試験に追加（2026-12-31）。
- [x] [SSS の試験手順を整理](research/subsurface.md#sssの検証手順の点検)し、未知の試験名を拒否。耳型の照明情報と画素データを同じファイルに保存（2026-12-31）。
- [x] 耳型の順光と逆光を[広い光源](research/subsurface.md#耳型メッシュの順光と逆光)と[屋外昼光](research/subsurface.md#耳型メッシュの屋外光と色むら)で比較（2026-12-31）。SSS の直接光を分けて色むらを確認。
- [x] [平板・角柱・丸棒で厚みと照明方向を切り分ける](research/subsurface.md#平板角柱丸棒の透け方)（2026-12-31）。散乱せずに抜けた光を含めて屈折と拡散を比較。
- [x] [屈折出口の高 spp 参照と256 spp の3方式を比較](research/subsurface.md#屈折出口の高spp比較)（2026-12-31）。順光の Dragon は全体4,096 spp、角の2領域65,536 spp。全画素の収束は未確認。
- [x] [単一散乱だけ屈折で追う方式を検証](research/subsurface.md#単一散乱だけ屈折する出口)（2026-12-31）。正面逆光の薄板では屈折に近づいたが、順光の角の明暗差と首の色むらに課題が残り、試験専用とした。
- [x] [拡散出口と RGB 経路共有を SSS の既定に変更](research/subsurface.md#拡散出口の標準採用)（2026-12-30）。屈折モードは比較用に残し、2026-12-31 に初回プレビューにも選択中の設定を反映。
- [x] 屈折出口の色むらの調査は[屋外昼光の耳型比較](research/subsurface.md#耳型メッシュの屋外光と色むら)で一区切りとした（2026-12-31）。[再衝突後の SNEE](research/subsurface.md#部位と照明を変えた再衝突の比較)は試験専用。内部反射後の寄与を散乱回数別に分けた追加検証は未実施。

- [x] [Arnold と Waltzkin の背景とクロームの鮮明さを比較](research/arnold-sharpness.md)（2026-12-19）。BNS Cafe の Box で背景の平均勾配差は0.2%以内。クロームの細部には差が残る。
- [x] [Stochastic SSR と Hit Lighting](research/dragon.md#stochastic-ssr-と-hit-lighting) の CPU 検証（2026-12-18）。金の Dragon で交点の直接光を再評価して画面色参照と比較した。
- [x] [少数レイの静止画比較](research/dragon.md#少数レイでの自己反射)（2026-12-18）。2本×8フレーム相当の蓄積と空間フィルターを評価した。
- [x] [自己反射の GPU 予算と開発機の基準値](research/ps5-performance.md)を設定（2026-12-18）。通常版 PS5、内部1080p・60 fps を想定し、追加時間の P95 を1.00 ms 以内とする設計目標。
- [x] [金属メッシュの自己反射を D3D12 で計測](research/ps5-performance.md#自己反射の実測)（2026-12-19）。接写の探索解像度を制限し、開発機の静止・旋回予算を満たした。既定オフ。
- [x] [クロームで SSR の深度交差を両方向に変更し PT と比較](research/dragon.md#クロームの自己反射)（2026-12-19）。
- [x] [反射先で環境光と金属の多重散乱を評価](research/dragon.md#反射先での環境光と多重散乱)（2026-12-19）。
- [x] [Expensive で GPU BVH を使った1回反射を比較](research/dragon.md#クロームの自己反射)（2026-12-19）。交点探索だけを替えても輝度差は残った。
- [x] [Expensive の多段反射と複素 IOR を比較](research/dragon.md#クロームの自己反射)（2026-12-19）。
- [x] [Expensive の Belcour 対応](research/dragon.md#クロームの自己反射)（2026-12-19）。旧 SSR は本体から削除し、深度探索の追加調査は終了。
- [x] [旧版の旋回直後の変動を測定し、履歴再投影を改善](research/dragon.md#旋回直後の自己反射)（2026-12-19）。
- [x] [Expensive を単一フレーム化し、連続旋回と停止時を検証](research/dragon.md#単一フレームの自己反射)（2026-12-19）。
- [x] [反射経路の HDRI のミップ選択で旋回中の変動を低減](research/dragon.md#単一フレームの自己反射)（2026-12-19）。
- [x] [Expensive で一次面と背景に空間 AA を適用](research/dragon.md#自己反射使用時の空間aa)（2026-12-19）。
- [x] [Box 合成と低粗さの16経路を採用し、ハイライトと孤立した光点を比較](research/dragon.md#box合成と反射サンプリング)（2026-12-19）。
- [x] [粗い金属の表面を追跡して旋回時の変動を比較](research/dragon.md#粗い金属の表面追跡)（2026-12-19）。
- [x] [低粗さのクロームで探索解像度と反射フィルターを比較](research/dragon.md#低粗さのクローム)（2026-12-19）。
- [ ] 別の粗さ、照明、接写での局所的な画質差と GPU 負荷を評価する。PS5 実機の性能は未確認。
- [ ] PS5 実機で他の描画処理と共存させ、上記予算とフレーム全体の安定性を確認する。
- [x] [静的メッシュのラスタ表示と自己影](research/dragon.md#ラスタの自己影)（2026-12-18）。[不透明面の頂点法線](research/dragon.md#頂点法線)、幾何法線、材質スロットをパストレと共有。自己反射をオフにしたラスタの環境反射には[同一メッシュ内の再反射](research/dragon.md#金の自己反射)が含まれない。
- [x] [金属フレネルの角度比較とラスタの検証](research/metal-fresnel.md)（2026-12-18）。組み込みの金は約74°で青の反射率に最大0.199の差が残る。[軽量近似の候補](research/metal-fresnel.md#軽量近似の調査)も数値比較済み。[本体シェーダーの GPU 比較](research/metal-fresnel.md#本体シェーダーの計測)では Split-Sum、Precomputed 4、Filtered 16・64 を計測。[Dragon の試験](research/metal-fresnel.md#dragon-の試験)は専用の計測コードを使用。既定は Schlick を維持。
- [x] [異方性 GGX の単一散乱を独立積分と比較し、直線の傷が弧状に光る条件を検証](research/anisotropic-ggx.md)（2026-12-31）。試験用の曲面で光源を13方向に変え、同じ配置の等方性と比較した。
- [x] [金属の異方性をパストレの直接光・間接光・Debug に導入](research/anisotropic-ggx.md#通常版の金属)（2027-01-01）。法線と上方向から接線を作り、方位角対応の多重散乱補償と等方性テーブルを白色炉で比較した。
- [x] [異方性金属を Arnold と同じ2軸の幅と向きで比較](research/anisotropic-ggx.md#異方性金属と-arnold)（2027-01-02）。4材質の球と銅の平面で比較し、[広い軸の幅を1に制限するオプション](research/anisotropic-ggx.md#粗さを上げたときの幅の上限)をパストレに追加した。既定オフ。
- [ ] 異方性金属を静的メッシュで使う場合の UV 接線の連続性と、ラスタの直接反射・環境反射を評価する。
- [x] [塗装面の傷を CPU パストレに実装](research/anisotropic-ggx.md#通常版の塗装面)（2027-01-01）。同じ傷の配置で等方性と異方性を比較し、光源3方向で円周に沿う傷の光量比を測定した。
- [x] [不透明な下地と独立したクリアコートを CPU パストレに実装](research/anisotropic-ggx.md#クリアコート)（2027-01-01）。傷を上層だけに指定し、直接・間接反射を分離。白色炉での損失と数値積分との差を測定した。
- [x] [同じ傷の配置・方向で Arnold の Coat と比較](research/anisotropic-ggx.md#arnold-実測)（2027-01-02）。GGX の幅を揃えると傷の直接反射はほぼ一致した。斜光時の下地の減衰には差が残る。
- [ ] [塗装面の傷とクリアコート](research/anisotropic-ggx.md#通常版の塗装面)のラスタ対応と、視点移動時に画素より細い傷がちらつく問題を評価する。
- [ ] Rough Glass の直接光サンプリングを改善する。Dragon の[固定2分岐の比較](research/dragon.md#固定2分岐の照明と構図による違い)では Eitai の900×900で等時間換算の前景ノイズが約7%減った。ほかの照明で優位を確認できず、初回集積も遅くなるため既定は1本を維持する。[256 spp と OIDN 後の検証](research/dragon.md#固定2分岐の長時間集積とデノイズ)でも、所要時間の中央値が近い条件での表示ノイズ差は約0.5%だった。[EARS](research/dragon.md#最初の内面に限定した-ears)・[適応サンプリング](research/dragon.md#画素単位の適応サンプリング)・[微小面法線の誘導](research/dragon.md#面列を固定した微小面法線の誘導)の検証結果も参照。
