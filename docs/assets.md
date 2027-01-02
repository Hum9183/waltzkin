# モデルと材質

[Waltzkin](../README.md) · [モデルと照明を使った画像の公開条件](research/image-publication.md)

## モデルプリセットの追加

[Spheres](../assets/builtin/models/spheres.json) は形状、配置、各球の `materialSlot` と、モデル固有の `materialPresets` をまとめて定義します。プリセットのキーがモデル内の ID です。各プリセットの `name` は表示名で、`assignments` は全スロット名（例 `Slot_01`）と[材質 ID](../assets/builtin/materials) の対応を指定します。Blender Lookdev もこのファイルから球の配置とプリセット一覧を読み込みます。

`defaultMaterialPreset` に初期プリセット ID を指定できます。省略時は各要素の初期材質が Default（予約 ID `default`）になります。単一材質のモデルでは `materialPresets` 自体を省略できます。組み込みモデルを変更せず独自プリセットを追加する場合は、モデル JSON をユーザーモデル用フォルダに別のファイル名でコピーします。

材質定義は [不透明な誘電体](../assets/builtin/materials/dielectric.json)、[金属](../assets/builtin/materials/metal.json)、[異方性比較用の金属](../assets/builtin/materials/brushed.json)、[塗装](../assets/builtin/materials/paint.json)、[ガラス](../assets/builtin/materials/glass.json)、[表面下散乱](../assets/builtin/materials/subsurface.json) に分類しています。Spheres のプリセット ID は `standard`、`metal`、`brushed`、`glass`、`colored_glass`、`subsurface` です。モデル直下に材質定義や割り当て配列は置けません。

材質 ID は `ファイル名（拡張子なし）.材質キー` です。例えば `glass.json` の `materials` 内の `green-0` は `glass.green-0` で参照します。異なるファイルで同じキーを使えます。組み込みとユーザーでファイル名は重複できません。ファイル名の本体とキーには空白、ピリオド、カンマを使えません。Override All と Assignments では、分類にカーソルを合わせると Windows のサブメニューが横に開きます。現在の材質にはチェックが付きます。メニューを開いている間は背面の設定項目のホバーを無効にします。

組み込み材質 ID では粗さを100倍した数値を使います（`glass.green-0`、`glass.green-25`、`glass.green-50`）。Brushed Metal はその後ろに方向を付けます。GUI は材質の `name` と `roughness` から `Chrome (Roughness 0.1)` のような表示名を生成します。JSON の名前に粗さを含める必要はありません。

**Materials → Assignments** で各球やメッシュのスロットを編集できます。**Override All** をオンにすると全体に選択材質を適用し、個別設定は保持したまま無効表示になります。オフで個別設定に戻ります。個別の割り当てを変更するとプリセット名に `*` が付きます。個別設定と一括変更はプリセットごとに保持し、**Reset** は選択中のプリセットだけを初期状態に戻します。変更はセッション内だけで JSON を書き換えません。control.ps1 の assign は1始まりのスロット番号と材質 ID を使用します。

ユーザーモデルは各球・メッシュの `material` に初期材質 ID を指定できます。省略時は `dielectric.gray-50` です。メッシュ要素内の `"materials": {"Face": "dielectric.white-50", "Eyes": "glass.glass-0"}` で、インポート後のスロット名ごとに上書きできます。指定したスロットや材質が存在しない場合は読み込みエラーになります。Assimp が同名の異なる材質を返した場合は末尾に _2 以降を付けます。未使用のスロットは復元しません。透過の内部追跡は入射した材質を使うため、一つの閉じたガラスには同じ材質を割り当ててください。

モデルに複数のメッシュを配置する場合、各メッシュに一意な固定の `id` が必要です（空文字と `/` は不可）。プリセットでは `CarA / Body` のように `id` とスロット名を組み合わせます。単一メッシュで `id` を省略するとスロット名だけを使います。メッシュ要素の `materials` 内では常に元のスロット名を使います。

単体材質（assets/user/materials/custom-glass.json）の例です。単体ファイルのキーは `default` なので、参照 ID は `custom-glass.default` です。

```json
{
  "name": "Custom Glass",
  "baseColor": [1, 1, 1],
  "ior": 1.5,
  "transmission": 1,
  "roughness": 0.15
}
```

単体材質の ID はファイル名から拡張子を除いた部分です。ライブラリ形式では materials のキーを使います。材質 ID はファイル間で一意にし、空白や予約語 off、reset は使えません。材質名の括弧内の数値は粗さです。

ユーザー用フォルダは Git 管理外の assets/settings.json で指定できます。各項目を省略するか空文字にすると、以下の既定の配置を使用します。相対パスは assets/ 基準で、起動時に読み込みます。

```json
{
  "userModelsFolder": "user/models",
  "userMaterialsFolder": "user/materials",
  "lightingFile": "user/lighting.json"
}
```

CPU パストレーサーでは球内を進む各区間の弦長を直接求め、自己交差回避用のずれが吸収距離に入らないようにしています。Colored Glass は透過材質の吸収を比較するパストレ用のセットです。緑、琥珀、青、赤の順に並び、IOR は 1.5 です。色は比較用の例で、実測値ではありません。

表面下散乱は閉じた単一の均質な物体に指定します。組み込みは左から Marble、Apple、Potato、Skin 1、上から粗さ 0.1、0.5、0.9 です。[実測値と単位換算](research/subsurface.md#実測由来の材質)を参照してください。次は中段の Marble です。

```json
{
  "name": "Marble",
  "baseColor": [
    0.83,
    0.79,
    0.75
  ],
  "roughness": 0.5,
  "ior": 1.5,
  "subsurface": {
    "meanFreePath": [
      0.045618357,
      0.038108304,
      0.033254631
    ],
    "albedo": [
      0.999042015,
      0.99843756,
      0.997638921
    ]
  }
}
```

`meanFreePath` は衝突までの平均距離（シーン単位、各0.0001〜10000、共通の数値または RGB 配列）です。組み込み材質と同様に `albedo` を明示すると、1回の衝突後に散乱として残る割合（リニア RGB、各0〜1）を直接指定できます。

`"subsurface": {"meanFreePath": 0.18}` のように `albedo` を省くと、線形の `baseColor` から Van de Hulst 近似で単一散乱アルベドを求めます。基準は内外の屈折率が等しい半無限媒質です。[屈折率に差がある場合の測定値](research/subsurface.md#白色炉での反射率)を参照してください。どちらの方式でもラスタ代替表示には `baseColor` を使います。`metallic`、`transmission` は0、`thinWalled` は false にします。ガラスの吸収指定は併用できません。共有 JSON を読む外部ツールでの SSS 対応は未確認です。

[Sheet](../assets/builtin/models/sheet.json) は1枚の面に無色と緑の薄板（例 `glass.thin-10`、`glass.thin-green-10`）をプリセットで割り当てます。CPU パストレで薄板を指定するには `"thinWalled": true`（既定は false）、`roughness` 0〜1、`transmission` 1、`metallic` 0 を使います。薄板の `transmissionColor` は表面反射を除き、内部を垂直に1回通るときのリニア RGB 透過率（各成分0〜1、省略時は白）です。板厚を単位にするので `transmissionDepth` は指定できません。表裏を別々にモデリングすると板2枚として計算されます。

厚みのある透過材質ではリニア RGB の透過率 `transmissionColor`（各成分 0〜1）と基準距離 `transmissionDepth`（シーン単位で 0.0001〜10000）を対で指定できます。内部を距離 d だけ通ると、各成分に `transmissionColor ^ (d / transmissionDepth)` を掛けます。両方省略すると吸収はありません。

`spheres` の各要素に `center` と `radius` を指定します。1セットにつき1〜64球を登録できます。金属の `baseColor` は正面反射率を表すリニア RGB です。任意の `edgeTint` は金属における Arnold Standard Surface の Specular Color に相当し、各成分の範囲は 0〜1、既定値は白 `[1, 1, 1]` です。ラスタでは Belcour 選択時に `edgeTint` を反映します。既定の Schlick は `baseColor` のみを使います。材質に `specularColor`、`n`、`k` のいずれかを含むモデルは読み込めません。

Metal の正面反射率は約 660、549、451 nm の測定値から計算しています。斜め方向の反射率は、白いエッジを仮定した近似です。
[Johnson and Christy の金・銀・銅の測定](https://doi.org/10.1103/PhysRevB.6.4370) · [クロムの測定](https://doi.org/10.1103/PhysRevB.9.5056)

## 金属の異方性

パストレでは、`metallic` が1の不透明な金属に異方性を指定できます。次の例は Brushed Metal 中段の銅です。

```json
{
  "name": "Copper 0 deg",
  "metallic": 1,
  "baseColor": [0.943329674, 0.619450163, 0.539170892],
  "roughness": 0.35,
  "anisotropy": 0.95,
  "anisotropyRotationDegrees": 0
}
```

- `anisotropy` は0〜1です。省略時と0は従来の等方性です。数値が大きいほど、直交する2方向で反射の広がりに差がつきます。
- `anisotropyRotationDegrees` は反射が広がる軸の角度です。既定は0°、周期は180°です。球では0°は緯線方向、90°は経線方向です。溝を想定すると溝を横切る向きに広がります。
- 静的メッシュもシーンの上方向（+Y）とシェーディング法線から基準軸を計算します。UV やファイル内の接線は使いません。法線が ±Y に平行な点では +X を基準にします。極付近では向きが急変します。

ラスタでは `roughness` のみを使い、反射は等方性になります。[検証と制約](research/anisotropic-ggx.md#通常版の金属)

上の例を Arnold 7.4.4.2 の Standard Surface と比較するときは、同じ接線方向で `specular_anisotropy` を **0.855** にするとハイライトの幅が揃います。Waltzkin の異方性0.95では粗さが約0.617を超えると広い軸の幅が1を超えます。[球と平面の実測](research/anisotropic-ggx.md#異方性金属と-arnold)

この範囲を比較するため、同じ銅を粗さ0.9にした `brushed.copper-90-0` を単体で選べます。**Path Tracing → Metal → Limit GGX width (Arnold-like)** をオンにすると、広い軸の幅だけが約2.127から1に変わります。狭い軸の幅は約0.308のままです。材質の粗さ・異方性・回転角や Arnold 側の値は変更しません。幅制限はレンダラーの設定で、材質 JSON に追加する項目はありません。

## 塗装面の傷

[Paint](../assets/builtin/models/paint.json) の青い球は `clean`、`isotropic`、`anisotropic`（初期状態）で比較できます。[材質定義](../assets/builtin/materials/paint.json)直下の `scratches` は不透明な誘電体用です。金属の上に傷を付ける場合は、[クリアコート](#クリアコート)内に指定します。

```json
{
  "name": "Blue Paint",
  "baseColor": [0.008, 0.028, 0.08],
  "roughness": 0.08,
  "ior": 1.5,
  "scratches": {
    "seed": 711, "maxLength": 0.022, "width": 0.00055, "density": 6,
    "roughness": 0.245, "anisotropy": 1
  }
}
```

- `maxLength` は傷を生成する円板の直径（0.0001〜2）、`width` は最大幅（0.000001〜maxLength）。どちらもモデルの `radius` を1とします。円板ごとに幅を変え、両端を細くします。
- `density` は一辺 maxLength の立方体に置く円板の平均枚数（0〜32）。`seed` は配置を決める整数（0〜4294967295、既定0）。配置を固定して比較するにはこれらと寸法を揃えます。
- 外側の `roughness` は無傷の面、内側は傷の粗さです。傷の `anisotropy` は0で等方性、1で傷を横切る方向と沿う方向の GGX の幅の比が10対1になります。いずれも0〜1です。

この例では誘電体の鏡面反射と拡散下地を組み合わせます。独立したクリアコート層や溝の形状は持ちません。[測定と制約](research/anisotropic-ggx.md#通常版の塗装面)

## クリアコート

CPU パストレでは不透明な下地に無色の誘電体を1層重ねられます。Paint の `copper`、`copper_coat`、`copper_scratches` は同じ銅の下地を使います。以下は最後のプリセットの材質です。

```json
{
  "name": "Copper, Scratched Coat",
  "metallic": 1,
  "baseColor": [0.943329674, 0.619450163, 0.539170892],
  "roughness": 0.5,
  "coat": {
    "weight": 1, "roughness": 0.08, "ior": 1.5,
    "scratches": {
      "seed": 711, "maxLength": 0.022, "width": 0.00055, "density": 6,
      "roughness": 0.245, "anisotropy": 1
    }
  }
}
```

- `coat` を省くと下地のみです。`coat` 内の `weight` は被覆率（0〜1、既定1）、`ior` は屈折率（1〜3、既定1.5）、`roughness` はコートの粗さ（0〜1、既定0.1）です。`weight` が0または `ior` が1ならコートを省略します。
- コート独自の `anisotropy`（0〜1）と `anisotropyRotationDegrees`（度）を指定できます。どちらも既定は0で、[金属の異方性](#金属の異方性)と同じ軸を使います。
- 任意の `coat.scratches` は[塗装面の傷](#塗装面の傷)と同じ形式です。傷の中ではコートの粗さ・異方性・向きだけが変わります。材質直下の `scratches`、透過、表面下散乱とは併用できません。

コートと下地の法線は共通です。層を通過する光の屈折や層間の多重反射は近似に含めていません。[白色炉の測定と制約](research/anisotropic-ggx.md#クリアコート)

上の例を Arnold 7.4.4.2 の Standard Surface と比べる場合、傷の中で `coat_anisotropy` を **0.90** にすると、Waltzkin の 1 と同じ幅の直接反射を再現できました。傷の外側は両方とも 0 です。[粗さ0.245での実測と下地の違い](research/anisotropic-ggx.md#arnold-実測)

## 静的メッシュ

モデル JSON に `meshes` を指定すると PLY、FBX、glTF、GLB、OBJ の静的な形状を読み込みます。信頼できるローカルファイルを使用してください。`assets/user/models/sample.json` の例です。

```json
{
  "name": "Sample",
  "meshes": [
    {"file": "../meshes/sample.ply", "material": "glass.glass-0", "center": [0,0,0], "radius": 3.75}
  ]
}
```

`file` は JSON 基準です。ノード変換後の境界ボックスの中心を `center` に合わせ、最遠頂点までの距離が `radius` になるよう均一に拡縮します。ファイル内の材質パラメーターは使わず、面に割り当てられたスロットを使います。不透明面の反射にはファイルの頂点法線を使い、法線がなければ Assimp がメッシュ内の同位置の頂点で角度制限なしに平均します。材質などで分割された別メッシュ間では平均しません。角を残したい場合は法線を含めて書き出してください。レイのオフセット、Shadow Map のバイアス、パストレのガラス境界には幾何法線を使います。UV、テクスチャ、アニメーション、同じセット内での `spheres` との混在には未対応です。ラスタでは全メッシュの材質スロット合計が64以下のモデルに対応します。65以上はパストレで表示します。厚みのある透過材質には閉じた非交差の形状を使い、カメラは外側に置いてください。

閉じたメッシュの白色炉測定には通常ビルド後に `.\tests\mesh_furnace.cmd "メッシュの絶対パス"` を実行します。任意の第2引数は内部レイのオフセット倍率（既定値 1）です。結果は[Dragon の測定記録](research/dragon.md)を参照してください。終了コード 0 は測定の正常終了を表し、精度の合格判定は行いません。
