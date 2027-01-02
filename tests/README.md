# テストの実行

[Waltzkin](../README.md) · [ビルド環境](../docs/guide.md#1-ビルド環境を準備する) · [描画技術と検証](../docs/rendering.md)

PowerShell でリポジトリ直下から実行します。先に初回のセットアップを済ませてください。本体を再ビルドするときはアプリを閉じてください。通常の描画に使うオブジェクトファイルをテストでも使います。

## ローカルの作例データを使わない検査

本体をビルドしてから、ガラス・表面下散乱・異方性金属・塗装・コートを確認する例です。テストの実行中は `build/` を作業ディレクトリにします。

```powershell
.\run.cmd --build-only
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
.\tests\glass_furnace.cmd
if ($LASTEXITCODE -ne 0) { throw 'Glass test failed' }
Push-Location build
try {
    foreach ($mode in '--sss-regression', '--brushed', '--paint', '--coat') {
        .\glass_furnace.exe $mode
        if ($LASTEXITCODE -ne 0) { throw "Test failed ($mode)" }
    }
} finally {
    Pop-Location
}
```

1項目だけなら、例えば `.\tests\glass_furnace.cmd --brushed` でテストをビルドして実行できます。引数なしで実行するのはガラスの検査のみです。

| 対象 | コマンドまたは資料 |
|---|---|
| [メッシュの読み込みと交差判定](mesh.cpp) | `.\tests\mesh.cmd`（セットアップした Assimp 付属のテストモデルを使用） |
| [異方性 GGX の数値積分](anisotropic_ggx.cpp) | `.\tests\anisotropic_ggx.cmd` |
| [金属フレネルの角度比較](metal_fresnel.cpp) | `.\tests\metal_fresnel.cmd` |
| [ガラスの白色炉・相反性](glass_furnace.cpp) | [検証手順](../docs/rendering.md#ガラスの検証) |
| [表面下散乱の回帰試験](subsurface/subsurface_regression.h) | [検証手順](../docs/rendering.md#sssの回帰試験) |
| [異方性金属](brushed_furnace.h)・[塗装](paint_furnace.h)・[コート](coat_furnace.h) | [検証手順](../docs/rendering.md#金属の異方性と多重散乱)・[測定結果](../docs/research/anisotropic-ggx.md) |

## 条件を揃える比較実験

- [表面下散乱の実験手順](../docs/subsurface-tests.md)には、[試験ごとの引数](subsurface/subsurface_commands.h)と[集計スクリプト](subsurface/)の使用例があります。Python の解析には NumPy、実験によっては OIDN や外部の照明とモデルが必要です。
- [Dragon の比較](../docs/research/dragon.md)と [GPU の計測](../docs/guide.md#1080p-の比較計測)はローカルのモデルや照明を使います。計測用の入力や出力は Git の管理対象に含めません。
