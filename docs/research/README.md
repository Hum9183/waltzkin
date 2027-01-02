# 調査記録

[Waltzkin](../../README.md) · [描画技術](../rendering.md) · [テスト一覧](../../tests/README.md) · [TODO](../rendering.md#todo) · [完了した検証](../rendering.md#完了した検証)

各記録の冒頭に判断と測定範囲をまとめています。現在の設定と操作方法は[操作ガイド](../guide.md)で確認できます。

## 材質と照明

| 対象 | 比較と検証 |
|---|---|
| 異方性金属と塗装 | [GGX と傷の方向](anisotropic-ggx.md) · [Arnold との幅の比較](anisotropic-ggx.md#粗さを上げたときの幅の上限) · [クリアコート](anisotropic-ggx.md#クリアコート) |
| 金属の反射 | [Arnold の反射と近似式](dragon.md#arnold-の金属反射の推定) · [多重散乱の補償](dragon.md#金属補償項の一般化) · [Smith の角度分布と相反性](dragon.md#smith-の角度分布と相反性) |
| ガラス | [Arnold の透過と全反射](arnold-transmission.md) · [薄板の反射と透過](thin-dielectric.md) · [Rough Glass の固定分岐](dragon.md#固定2分岐の照明と構図による違い) |
| 表面下散乱 | [Random Walk と測定結果](subsurface.md) · [既定の拡散出口と屈折出口](subsurface.md#拡散出口の標準採用) · [再現手順](../subsurface-tests.md) |
| HDRI | [Arnold との背景とクロームの鮮明さ比較](arnold-sharpness.md) · [太陽を含む Skydome](dragon.md#太陽を含むskydomeの検証) |
| 静的メッシュ | [Dragon の形状と材質比較](dragon.md) · [Arnold Kick での比較](dragon.md#kick-での比較) · [画像を公開する条件](image-publication.md) |

## 描画方式と性能

| 対象 | 比較と検証 |
|---|---|
| D3D12 | [移行の回帰確認と GPU Profiler](d3d12.md) · [1080p の計測と予算](ps5-performance.md) |
| ラスタの金属 | [Schlick と Belcour](metal-fresnel.md) · [自己反射](dragon.md#クロームの自己反射) · [表示輝度とハイライトの広がり](dragon.md#box合成と反射サンプリング) |
| デノイズ | [OIDN の補助入力](dragon.md#oidn-の補助入力) · [統計フィルター](dragon.md#通常配分での統計フィルター) · [NFOR](dragon.md#nfor-の検証) |
