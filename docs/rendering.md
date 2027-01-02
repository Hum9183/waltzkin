# 描画技術と検証

[Waltzkin](../README.md) · [テスト一覧](../tests/README.md) · [表面下散乱の実験手順](subsurface-tests.md) · [TODO](#todo)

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

[既定の出口、無散乱透過率、RGB 共有、白色炉、再衝突時の色別追跡](../tests/subsurface/subsurface_regression.h)を検査します。終了コード0が合格です。個別の測定には[表面下散乱の実験手順](subsurface-tests.md)を使います。試験名が不明な場合は既定のガラス試験を実行せずエラーを返します。

- [反射率と空間分布](subsurface-tests.md#半無限媒質の照合)・[出口と透過の形状比較](subsurface-tests.md#sssの中央領域比較)
- [RGB 共有](subsurface-tests.md#rgb共通経路の検査)・[単一散乱 MIS](subsurface-tests.md#単一散乱misの本体比較)・[SNEE](subsurface-tests.md#sneeの検算)
- [研究記録と測定条件](research/subsurface.md)・[既定設定での使用方法](guide.md#表面下散乱)

## 調査記録

[分野別の索引](research/README.md)から、各比較の入力条件、測定結果、既知の制約を確認できます。

- [Stanford Dragon の検証](research/dragon.md) — 形状検査、白色炉、解析球との比較、Cycles・Mitsuba との Glass、Green Glass、Rough Glass の比較。モデルは同梱していません。旧 Arnold 保存画像は[Dragon の向き](research/dragon.md#maya-の形状の向き)が異なるため材質比較から除外しました。[Kick での比較](research/dragon.md#kick-での比較)では、Chromium の輝度差を光路別に測り、導体フレネル式の影響を調べました。

- [ガラスの反射・透過と Arnold Standard Surface の比較](research/arnold-transmission.md) — 内部反射と Shadow Density、Maya の球間バウンス設定による球内反射の消失、円盤光源と OIDN の検証。解析球で TTT と TRT の球内反射、粗い面の全反射条件、長い光路での微小面衝突回数と入射角別・深度別の寄与、均一白環境での減衰と入口固定時の透過応答、半球平均の測定と Autodesk が公表した相反性の制約、Cycles の GGX 補償との違い、屈折率・粗さ・光路別の深度制限を調べ、Skydome の影を切り分け、実用角の円盤による増分を 12 組の乱数シードで測定。12 球では透過サンプル数と周囲の球が輝点に及ぼす影響を 24 シードで検証。

- [太陽を含む Skydome の検証](research/dragon.md#太陽を含むskydomeの検証) — Rough Glass の透過成分で同じ描画時間に換算したノイズが約12倍になったため、Skydome 単独方式は不採用。Directional Light 併用を継続する。

## TODO

### 材質とサンプリング

- [ ] [異方性金属](research/anisotropic-ggx.md#通常版の金属)を静的メッシュで使う場合の UV 接線の連続性と、ラスタの直接反射・環境反射を評価する。
- [ ] [塗装面の傷とクリアコート](research/anisotropic-ggx.md#通常版の塗装面)のラスタ対応と、視点移動時に画素より細い傷がちらつく問題を評価する。
- [ ] Rough Glass の直接光サンプリングを改善する。Dragon の[固定2分岐の比較](research/dragon.md#固定2分岐の照明と構図による違い)では Eitai の900×900で等時間換算の前景ノイズが約7%減った。ほかの照明で優位を確認できず、初回集積も遅くなるため既定は1本を維持する。[256 spp と OIDN 後の検証](research/dragon.md#固定2分岐の長時間集積とデノイズ)でも、所要時間の中央値が近い条件での表示ノイズ差は約0.5%だった。[EARS](research/dragon.md#最初の内面に限定した-ears)・[適応サンプリング](research/dragon.md#画素単位の適応サンプリング)・[微小面法線の誘導](research/dragon.md#面列を固定した微小面法線の誘導)の検証結果も参照。

### 自己反射と GPU 負荷

- [ ] [Expensive](research/dragon.md#クロームの自己反射) で粗さ、照明、接写の条件を変え、局所的な画質差と GPU 負荷を評価する。
- [ ] PS5 実機で他の描画処理と併用し、[自己反射の予算とフレーム全体の安定性](research/ps5-performance.md#採用判断)を確認する。既存の開発機での予算評価は旧方式の測定値。

## 完了した検証

### 表面下散乱

- [x] [RGB 共有で無散乱透過が消える問題](research/subsurface.md#rgb共有での無散乱透過)を修正し、回帰試験に追加（2026-12-31）。
- [x] [SSS の試験手順を整理](research/subsurface.md#sssの検証手順の点検)し、未知の試験名を拒否。耳型の照明情報と画素データを同じファイルに保存（2026-12-31）。
- [x] 耳型の順光と逆光を[広い光源](research/subsurface.md#耳型メッシュの順光と逆光)と[屋外昼光](research/subsurface.md#耳型メッシュの屋外光と色むら)で比較（2026-12-31）。SSS の直接光を分けて色むらを確認。
- [x] [平板・角柱・丸棒で厚みと照明方向を切り分ける](research/subsurface.md#平板角柱丸棒の透け方)（2026-12-31）。散乱せずに抜けた光を含めて屈折と拡散を比較。
- [x] [屈折出口の高 spp 参照と256 spp の3方式を比較](research/subsurface.md#屈折出口の高spp比較)（2026-12-31）。順光の Dragon は全体4,096 spp、角の2領域65,536 spp。全画素の収束は未確認。
- [x] [単一散乱だけ屈折で追う方式を検証](research/subsurface.md#単一散乱だけ屈折する出口)（2026-12-31）。正面逆光の薄板では屈折に近づいたが、順光の角の明暗差と首の色むらに課題が残り、試験専用とした。
- [x] [拡散出口と RGB 経路共有を SSS の既定に変更](research/subsurface.md#拡散出口の標準採用)（2026-12-30）。屈折モードは比較用に残し、2026-12-31 に初回プレビューにも選択中の設定を反映。
- [x] 屈折出口の色むらの調査は[屋外昼光の耳型比較](research/subsurface.md#耳型メッシュの屋外光と色むら)で一区切りとした（2026-12-31）。[再衝突後の SNEE](research/subsurface.md#部位と照明を変えた再衝突の比較)は試験専用。内部反射後の寄与を散乱回数別に分けた追加検証は未実施。

### 背景と自己反射

- [x] [Arnold と Waltzkin の背景とクロームの鮮明さを比較](research/arnold-sharpness.md)（2026-12-19）。BNS Cafe の Box で背景の平均勾配差は0.2%以内。クロームの細部には差が残る。
- [x] [Stochastic SSR と Hit Lighting](research/dragon.md#stochastic-ssr-と-hit-lighting) の CPU 検証（2026-12-18）。金の Dragon で交点の直接光を再評価して画面色参照と比較した。
- [x] [少数レイの静止画比較](research/dragon.md#少数レイでの自己反射)（2026-12-18）。2本×8フレーム相当の蓄積と空間フィルターを評価した。
- [x] [自己反射の GPU 予算と開発機の基準値](research/ps5-performance.md)を設定（2026-12-18）。通常版 PS5、内部1080p・60 fps を想定し、追加時間の P95 を1.00 ms 以内とする設計目標。
- [x] [金属メッシュの自己反射を D3D12 で計測](research/ps5-performance.md#自己反射の実測)（2026-12-19）。当時の方式は接写の探索解像度を制限し、開発機の静止・旋回予算を満たした。その後、画質差を理由にこの方式を削除した。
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

### メッシュと材質

- [x] [静的メッシュのラスタ表示と自己影](research/dragon.md#ラスタの自己影)（2026-12-18）。[不透明面の頂点法線](research/dragon.md#頂点法線)、幾何法線、材質スロットをパストレと共有。自己反射をオフにしたラスタの環境反射には[同一メッシュ内の再反射](research/dragon.md#金の自己反射)が含まれない。
- [x] [金属フレネルの角度比較とラスタの検証](research/metal-fresnel.md)（2026-12-18）。組み込みの金は約74°で青の反射率に最大0.199の差が残る。[軽量近似の候補](research/metal-fresnel.md#軽量近似の調査)も数値比較済み。[本体シェーダーの GPU 比較](research/metal-fresnel.md#本体シェーダーの計測)では Split-Sum、Precomputed 4、Filtered 16・64 を計測。[Dragon の試験](research/metal-fresnel.md#dragon-の試験)は専用の計測コードを使用。既定は Schlick を維持。
- [x] [異方性 GGX の単一散乱を独立積分と比較し、直線の傷が弧状に光る条件を検証](research/anisotropic-ggx.md)（2026-12-31）。試験用の曲面で光源を13方向に変え、同じ配置の等方性と比較した。
- [x] [金属の異方性をパストレの直接光・間接光・Debug に導入](research/anisotropic-ggx.md#通常版の金属)（2027-01-01）。法線と上方向から接線を作り、方位角対応の多重散乱補償と等方性テーブルを白色炉で比較した。
- [x] [異方性金属を Arnold と同じ2軸の幅と向きで比較](research/anisotropic-ggx.md#異方性金属と-arnold)（2027-01-02）。4材質の球と銅の平面で比較し、[広い軸の幅を1に制限するオプション](research/anisotropic-ggx.md#粗さを上げたときの幅の上限)をパストレに追加した。既定オフ。
- [x] [塗装面の傷を CPU パストレに実装](research/anisotropic-ggx.md#通常版の塗装面)（2027-01-01）。同じ傷の配置で等方性と異方性を比較し、光源3方向で円周に沿う傷の光量比を測定した。
- [x] [不透明な下地と独立したクリアコートを CPU パストレに実装](research/anisotropic-ggx.md#クリアコート)（2027-01-01）。傷を上層だけに指定し、直接・間接反射を分離。白色炉での損失と数値積分との差を測定した。
- [x] [同じ傷の配置・方向で Arnold の Coat と比較](research/anisotropic-ggx.md#arnold-実測)（2027-01-02）。GGX の幅を揃えると傷の直接反射はほぼ一致した。斜光時の下地の減衰には差が残る。
