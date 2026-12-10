# waltzkin

同じシーンをCPUパストレーシングとD3D11ラスタライズで描画し、見た目を比較できるWindows向けレンダラーです。

比較シーンは左から白・18%グレー・黒・クローム、上からラフネス0.10・0.50・0.90の4列×3行です。両方式でカメラ、BRDF、TrueHDRIの背景、表示変換を共有します。ラスタ版は指向性ライトと球の影を評価し、TrueHDRIから事前計算した環境光を使います。パストレ版では球同士の間接反射も有効にできます。

## 起動

Visual Studio 2022 CommunityのC++デスクトップ開発ツールを使います。別の場所にインストールした場合は、`run.cmd` 内の `vcvars64.bat` のパスを変更してください。

TrueHDRIの永代橋素材をローカルの `assets/truehdri/` に配置します。このディレクトリはGitの追跡対象外です。

- `TrueHDRI_EitaiBridge_20190111_1215_L1000_Clipped_sRGB.hdr`
- `TrueHDRI_EitaiBridge_20190111_1215_LightData.csv`

VS Codeでは **Ctrl+Shift+B**、PowerShellでは `.\run.cmd` でビルドして起動します。ビルドだけなら `.\run.cmd --build-only` です。実行ファイルは `build/waltzkin.exe` に生成されます。

## 操作と表示

- **Alt＋左ドラッグ**で回転、**Alt＋中ドラッグ**で平行移動、**Alt＋右ドラッグ**でドリー。
- 起動時はパストレで表示します。**Renderer** の **Raster preview** をオンにするとラスタに切り替わります。視点とパストレの設定が同じなら、切り替えても集積を再利用します。
- ラスタ表示中は **Rasterization** の **Specular IBL** で **Split-Sum**、**Filtered**、**Precomputed** を選べます。既定は **Precomputed・4ローブ** です。Filtered の **Samples** は4・8・16・32・64から選べ、**Mip Bias** の初期値は −1.0 です。Precomputed の **Lobes** では、起動時に求めた1・2・4・8ローブの近似を切り替えられます。
- **Path Tracing** の **Sample limits** で Direct Diffuse、Direct Specular、Indirect Diffuse、Indirect Specular の上限を個別に設定できます。既定は各256 sppで、16〜4096 sppを2倍刻みで選べます。**Inter-object bounces** は既定でオフです。
- パストレ中に視点を動かすと、新しい視点の低解像度プレビューが表示されます。操作を止めると表示領域の解像度で段階的に集積します。Skyboxは操作中も表示領域の解像度です。
- **Post Process** の **Exposure** と **Soft Clip** は、見出しのチェックボックスで適用を切り替えます。**Camera EV**、**Stops**、**Multiplier** は同じ露出を連動して編集する欄です。初期値は Camera EV 14.03、Stops −3.735、Soft Clip の Knee 0.80 です。**Reset** で表示設定を初期値に戻します。
- **Debug** では Diffuse と Specular の適用をそれぞれ切り替え、展開すると Direct と Indirect を個別に選べます。親をオフにすると子の設定を保持したままグレーアウトします。Direct Specular では D、F、V も確認できます。Post Process と Debug の変更では既存の集積を使います。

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
.\control.ps1 samples '2 128'
```

`mask` は16進数で、1はDirect Diffuse、2はDirect Specular、4はIndirect Diffuse、8はIndirect Specularです。変更はパネルにも反映されます。コマンドは一つずつ実行し、応答を待ちます。

`samples` の引数は成分番号と上限を空白で区切った文字列です。成分番号は Direct Diffuse から順に0、1、2、3です。上の例では Indirect Diffuse の上限を128 sppに設定します。

`capture` はImGui込みのGPU描画結果を `build/viewport.bmp` に上書き保存します。CPUパストレでは引数で最低サンプル数を指定できます。コマンドと応答も `build/` 内だけでやり取りします。

## ソース構成

- `src/main.cpp`：シーン、CPU側の光輸送、集積、カメラ操作。
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/environment.cpp`：TrueHDRIの読み込みと環境光の参照。
- `src/viewport.cpp`：D3D11のSkybox、球との合成、SDRの表示変換。
- `src/viewport.hlsl`：Skybox、球のラスタライズ用シェーダー、共通のSDR表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D11バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。
