# waltzkin

CPUパストレーサーとリアルタイムレンダラーで同じシーンを比較するためのWindows向けLookDevプロジェクトです。

現在はCPUで球の映り込みと影を計算し、D3D11で描いたSkyboxに合成します。比較シーンは左から白・18%グレー・黒・クローム、上から粗さ0.10・0.50・0.80の4列×3行です。球のラスタライズによる比較描画は今後の実装です。

## 起動

Visual Studio 2022 CommunityのC++デスクトップ開発ツールを使います。別の場所にインストールした場合は、`run.cmd` 内の `vcvars64.bat` のパスを変更してください。

TrueHDRIの永代橋素材をローカルの `assets/truehdri/` に配置します。このディレクトリはGitの追跡対象外です。

- `TrueHDRI_EitaiBridge_20190111_1215_L1000_Clipped_sRGB.hdr`
- `TrueHDRI_EitaiBridge_20190111_1215_LightData.csv`

VS Codeでは **Ctrl+Shift+B**、PowerShellでは `.\run.cmd` でビルドして起動します。ビルドだけなら `.\run.cmd --build-only` です。実行ファイルは `build/waltzkin.exe` に生成されます。

## 操作と表示

- **Alt＋左ドラッグ**で回転、**Alt＋中ドラッグ**で平行移動、**Alt＋右ドラッグ**でドリー。
- 視点を動かすと古い集積を中断し、新しい視点の低解像度パストレを表示します。操作を止めると表示領域の解像度で最大256 sppまで集積します。Skyboxは操作中も表示領域の解像度です。
- **LookDev** パネルから露出、Soft Clip、Kneeを変更できます。表示の変更では集積をリセットしません。初期値は−3.735 EV、Knee 0.80です。

## ソース構成

- `src/main.cpp`：シーン、CPU側の光輸送、集積、カメラ操作。
- `src/brdf.hlsli`：共通BRDFの式。CPU側は `src/brdf.cpp` から読み込みます。
- `src/environment.cpp`：TrueHDRIの読み込みと環境光の参照。
- `src/viewport.cpp`：D3D11のSkybox、球との合成、SDRの表示変換。
- `third_party/imgui/`：Dear ImGui v1.92.5のコアとWin32・D3D11バックエンド。ライセンスは同ディレクトリの `LICENSE.txt` を参照してください。
