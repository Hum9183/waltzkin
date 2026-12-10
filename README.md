# waltzkin

CPUパストレーサーとリアルタイムレンダラーで同じシーンを比較するためのWindows向けLookDevプロジェクトです。

比較シーンは左から白・18%グレー・黒・クローム、上から粗さ0.10・0.50・0.90の4列×3行です。CPU版は球の映り込みと影を追跡します。ラスタ版はD3D11で球のメッシュを描き、太陽光と影を評価し、TrueHDRIの反射を近似します。どちらも同じカメラ、Skybox、露出、Soft Clipを使います。

## 起動

Visual Studio 2022 CommunityのC++デスクトップ開発ツールを使います。別の場所にインストールした場合は、`run.cmd` 内の `vcvars64.bat` のパスを変更してください。

TrueHDRIの永代橋素材をローカルの `assets/truehdri/` に配置します。このディレクトリはGitの追跡対象外です。

- `TrueHDRI_EitaiBridge_20190111_1215_L1000_Clipped_sRGB.hdr`
- `TrueHDRI_EitaiBridge_20190111_1215_LightData.csv`

VS Codeでは **Ctrl+Shift+B**、PowerShellでは `.\run.cmd` でビルドして起動します。ビルドだけなら `.\run.cmd --build-only` です。実行ファイルは `build/waltzkin.exe` に生成されます。

## 操作と表示

- **Alt＋左ドラッグ**で回転、**Alt＋中ドラッグ**で平行移動、**Alt＋右ドラッグ**でドリー。
- 視点を動かすと古い集積を中断し、新しい視点の低解像度パストレを表示します。操作を止めると表示領域の解像度で最大256 sppまで集積します。Skyboxは操作中も表示領域の解像度です。
- **Post Process** パネルのExposure欄ではCamera EV、Stops、Multiplier（線形倍率）を変更できます。3つの値は連動します。Soft ClipとKneeも調整できます。表示の変更では集積をリセットしません。初期値はCamera EV 14.03、Stops −3.735、Knee 0.80です。
- **Renderer** パネルで **Rasterization** と **Path Tracing** を選び、D3D11のラスタ版とCPUパストレ版を比較できます。ラスタ版は球同士の映り込みや間接反射を計算しません。

## 開発用の操作窓口

waltzkinのウィンドウを開いた状態で、リポジトリのルートから `control.ps1` を実行できます。

```powershell
.\control.ps1 status
.\control.ps1 raster
.\control.ps1 mask 5
.\control.ps1 exposure -4.5
.\control.ps1 knee 0.8
.\control.ps1 softclip 1
.\control.ps1 capture
.\control.ps1 path
.\control.ps1 capture 32
```

`mask` は16進数で、1はDirect Diffuse、2はDirect Specular、4はIndirect Diffuse、8はIndirect Specularです。変更はパネルにも反映されます。コマンドは一つずつ実行し、応答を待ちます。

`capture` はImGui込みのGPU描画結果を `build/viewport.bmp` に上書き保存します。CPUパストレでは引数で最低サンプル数を指定できます。コマンドと応答も `build/` 内だけでやり取りします。

## ソース構成

- `src/main.cpp`：シーン、CPU側の光輸送、集積、カメラ操作。
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/environment.cpp`：TrueHDRIの読み込みと環境光の参照。
- `src/viewport.cpp`：D3D11のSkybox、球との合成、SDRの表示変換。
- `src/viewport.hlsl`：Skybox、球のラスタライズ用シェーダー、共通のSDR表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D11バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。
