# Waltzkin

Waltzkin は、CPU パストレーシングを基準に、Direct3D 12 のラスタライズで材質や照明をどこまで再現できるかを調べる Windows 向けレンダラーです。カメラと照明を固定して描画方式を切り替え、拡散反射と鏡面反射を直接光・間接光に分けて比較できます。

## 描画機能

| 対象 | CPU パストレーシング | D3D12 ラスタライズ |
|---|---|---|
| 形状（静的メッシュは両方式で頂点法線に対応） | 解析球、BVH で交差判定する静的三角形メッシュ | 三角形化した球、静的メッシュ（通常描画と Shadow Map で頂点を共有） |
| 金属 | 複素 IOR、[異方性 GGX](docs/assets.md#金属の異方性)、[Arnold 比較用の幅制限](docs/research/anisotropic-ggx.md#粗さを上げたときの幅の上限)。多重散乱は Kulla–Conty（既定）／Smith Random Walk／[比較用近似](docs/research/dragon.md#金属補償項の一般化) | 等方性のみ。[Schlick（既定）／Belcour 4基底の GPU 比較](docs/research/metal-fresnel.md) |
| 塗装 | [Paint](docs/assets.md#塗装面の傷) で傷の異方性を比較。[クリアコート](docs/assets.md#クリアコート)と下地の反射を分離表示。[Arnold との比較](docs/research/anisotropic-ggx.md#arnold-実測) | 下地のみ。傷・コートは未対応 |
| 表面下散乱 | [実測由来の4材質](docs/research/subsurface.md#実測由来の材質)と Random Walk。[拡散出口＋RGB 共有が既定](docs/guide.md#表面下散乱)。[屈折出口との比較](docs/research/subsurface.md#拡散出口の標準採用)・[回帰試験](docs/rendering.md#sssの回帰試験) | 未対応 |
| ガラス | 粗面屈折、内部反射、全反射、光路長に応じた Beer–Lambert 吸収、[薄板ガラス](docs/research/thin-dielectric.md)（無色・緑、粗さ4段階） | 透過・屈折は未対応 |
| 環境光 | HDRI と BRDF の重点サンプリングを併用。[Arnold との鮮明さ比較](docs/research/arnold-sharpness.md) | 鏡面反射は Split-Sum、Filtered、Precomputed から選択。金属メッシュの自己反射は [Expensive（GPU BVH、最大8回反射、低粗さは等倍探索、Box AA、1フレームで完結）](docs/research/dragon.md#クロームの自己反射)で有効化（既定オフ）。[クロームの表示輝度とハイライトの広がり](docs/research/dragon.md#box合成と反射サンプリング) |
| 表示 | 逐次集積、Beauty・Debug の OIDN デノイズ（任意） | 視点の変更に合わせて再描画、[GPU Profiler](docs/guide.md#gpu-profiler)・[1080p での頂点共有・描画順の検証](docs/research/ps5-performance.md#インデックスによる頂点共有) |

CPU 版では光源の直接サンプリング（NEE）と、HDRI・BRDF の多重重点サンプリング（MIS）を使います。[描画技術と検証](docs/rendering.md)に、GGX VNDF、Sobol 列、ガラスの光路、検証中の手法をまとめています。

## 起動

Direct3D 12 対応 GPU（Feature Level 11_0 以上）、Visual Studio 2022 Community の C++ デスクトップ開発環境と C++ CMake ツールが必要です。HDRI は同梱していません。

1. リポジトリ直下の PowerShell で初回のみ `.\setup-mesh.ps1` を実行し、Assimp をビルドします。
2. `assets/user/` を作成し、2:1 の緯度経度 HDRI（Radiance RGBE、線形 sRGB）を `studio.hdr` として置きます。
3. 同じフォルダに次の `lighting.json` を保存します。

```json
[
  { "id": "studio", "name": "Studio", "hdr": "user/studio.hdr", "cameraEV": 10.295 }
]
```

リポジトリ直下で `.\run.cmd` を実行するか、VS Code で **Ctrl+Shift+B** を押すとビルドして起動します。

## 最初の比較

描画画面と **Settings** はタスクバーや Alt＋Tab から個別に選べます。

**Standard** の12球を表示し、**Renderer → Raster preview** で描画方式を切り替えます。**Debug** で **Specular → Indirect** だけを残すと、粗さごとに環境の映り込みを比較できます。

## ドキュメント

- [セットアップと操作](docs/guide.md) · [照明の設定](docs/guide.md#2-照明を用意する) · [開発用コマンド](docs/guide.md#開発用の操作窓口)
- [モデルと材質](docs/assets.md) · [描画技術と検証](docs/rendering.md) · [異方性GGXと洗車傷の試験](docs/research/anisotropic-ggx.md) · [TODO](docs/rendering.md#todo)
- [Arnold との透過比較](docs/research/arnold-transmission.md) · [Dragon の材質比較](docs/research/dragon.md#kick-での比較) · [Arnold の金属反射と近似式](docs/research/dragon.md#arnold-の金属反射の推定) · [Smith の角度検証](docs/research/dragon.md#smith-の角度分布と相反性)

[MIT License](LICENSE) · [作例に使うモデルと照明の公開条件](docs/research/image-publication.md)
