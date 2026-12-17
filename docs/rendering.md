# 描画技術と検証

[Waltzkin](../README.md)

## 開発方針

CPU パストレーサーを、ラスタライズの近似精度を測るためのリファレンスとして開発します。Ground Truth と呼ぶ範囲は、光学モデルと測定条件を明示し、数値検証した範囲に限ります。

- 材質ごとに光学的な仮定、根拠となる論文、実装上の近似を記録します。ガラスでは幾何光学、非偏光、GGX 分布と Smith Random Walk を前提とします。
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
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/mesh.cpp`：静的メッシュの読み込み、BVH の構築、レイとの交差判定。
- `src/indirect_lighting.h`：ラスタ用の環境光と BRDF の事前積分。
- `src/environment.cpp`：Radiance HDRの読み込みと環境光の参照。
- `src/viewport.cpp`：D3D11のSkybox、球との合成、SDRの表示変換。
- `src/viewport.hlsl`：Skybox、球のラスタライズ用シェーダー、共通のSDR表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D11バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。

パストレでは金属の正面反射率とエッジの色から [Gulbrandsen の式](https://jcgt.org/published/0003/04/03/) で複素 IOR を導出し、導体のフレネル式で反射率を評価します。ラスタでは `edgeTint` を使わず、正面反射率を使って Schlick 近似を行います。

## ガラスの検証

通常ビルド後の `.\tests\compare_spheres.cmd` は一時 PLY を生成し、解析球と4段階のメッシュ球で輪郭、出射方向、光路長、吸収、白色炉応答を比較します。[測定結果と対象経路](research/dragon.md#解析球とメッシュ球の比較2026-12-13)を参照してください。

リポジトリ直下で順に実行します。テストはビルド済みのオブジェクトを再利用し、ユーザーの HDRI や外部レンダラーを必要としません。

```powershell
.\run.cmd --build-only
.\tests\glass_furnace.cmd
```

[ガラスのテスト](../tests/glass_furnace.cpp) は Fresnel の正面反射と全反射、半球平均と角度帯別の透過の相反性、白色炉での球のエネルギー収支、出口の光源サンプリングを検証します。[Colored Glass](../assets/builtin/models/spheres.json) の4色についても、内部反射を含む吸収と RGB 間の光路長の整合性を調べます。終了コード 0 が合格です。[測定条件と限界](research/arnold-transmission.md)を参照してください。

## 調査記録

- [Stanford Dragon の透過検証](research/dragon.md) — 形状検査、白色炉、解析球との比較、Cycles・Mitsuba との Glass、Green Glass、Rough Glass の比較。モデルは同梱していません。旧 Arnold 保存画像は[Dragon の向き](research/dragon.md#maya-の形状の向き)が異なるため材質比較から除外しました。[Kick での比較](research/dragon.md#kick-での比較)では現行の向きで Gray と Chromium を測定しました。

- [ガラスの反射・透過と Arnold Standard Surface の比較](research/arnold-transmission.md) — 内部反射と Shadow Density、Maya の球間バウンス設定による球内反射の消失、円盤光源と OIDN の検証。解析球で TTT と TRT の球内反射、粗い面の全反射条件、長い光路での微小面衝突回数と入射角別・深度別の寄与、均一白環境での減衰と入口固定時の透過応答、半球平均の測定と Autodesk が公表した相反性の制約、Cycles の GGX 補償との違い、屈折率・粗さ・光路別の深度制限を調べ、Skydome の影を切り分け、実用角の円盤による増分を 12 組の乱数シードで測定。12 球では透過サンプル数と周囲の球が輝点に及ぼす影響を 24 シードで検証。

- [太陽を含む Skydome の検証](research/dragon.md#太陽を含むskydomeの検証) — Rough Glass の透過成分で同じ描画時間に換算したノイズが約12倍になったため、Skydome 単独方式は不採用。Directional Light 併用を継続する。

## TODO

- [ ] Arnold と Waltzkin の背景およびクローム反射の鮮明さの差を切り分ける。BNS Cafe を同じ HDRI・カメラ・900×900 で比較し、Arnold のピクセルフィルター（Gaussian / Box）と HDRI の mip bias を一つずつ変更する。背景とクロームの Indirect Specular を同じ条件で再測定する。予備計測では Arnold の背景の輝度勾配が3領域で14〜25%小さく、単体 Arnold では Box のほうが Gaussian より細部がシャープだった。
- [ ] 金属のフレネル反射を平面テストで角度ごとに評価し、ラスタの Schlick 近似と比較する。
- [ ] Rough Glass の直接光サンプリングを改善する。Dragon の[固定2分岐の比較](research/dragon.md#固定2分岐の照明と構図による違い)では Eitai の900×900で等時間換算の前景ノイズが約7%減った。ほかの照明で優位を確認できず、初回集積も遅くなるため既定は1本を維持する。[256 spp と OIDN 後の検証](research/dragon.md#固定2分岐の長時間集積とデノイズ)でも、所要時間の中央値が近い条件での表示ノイズ差は約0.5%だった。[EARS](research/dragon.md#最初の内面に限定した-ears)・[適応サンプリング](research/dragon.md#画素単位の適応サンプリング)・[微小面法線の誘導](research/dragon.md#面列を固定した微小面法線の誘導)の検証結果も参照。
