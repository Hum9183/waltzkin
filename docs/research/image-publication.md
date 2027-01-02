# レンダリング画像の公開条件

[Waltzkin](../../README.md) · [モデルと材質](../assets.md) · [Dragon の形状検査](dragon.md)

2027-01-02 確認。公開 GitHub リポジトリの README に載せる場合、**Waltzkin で組み込み形状か生成した Ear を描いた静止画**を候補にします。**Stanford Dragon は README への掲載許可を確認できていません。** 以下は配布条件と、このプロジェクトでの判断です。画像や外部モデルは同梱していません。

## 素材ごとの判断

| 画像に使うもの | README での扱い | 確認した範囲 |
|---|---|---|
| [Spheres](../../assets/builtin/models/spheres.json)・[Paint](../../assets/builtin/models/paint.json)・[Sheet](../../assets/builtin/meshes/sheet.ply) | 掲載候補 | 組み込みの解析球と2三角形の板。外部のスキャン形状を使わない |
| [Ear](../../tests/subsurface/subsurface_ear.py) | 掲載候補 | 数式で生成した耳型。192分割で再生成した146,688面の PLY が検証用ファイルとバイト一致 |
| Stanford Dragon | 許可の範囲が判明するまで掲載を保留 | 加工後も Stanford のスキャン由来。数値による検証は[調査記録](dragon.md)に掲載 |
| TrueHDRI の下記3環境 | 照明・背景として利用可 | 公式の各素材ページで HDRI とライト情報の CC0 提供を確認 |
| Arnold など別のレンダラーの出力を含む比較図 | 使った製品の条件も個別に確認 | モデル、照明、比較対象の出力をすべて確認する必要がある |

### Stanford Dragon

[Stanford 公式配布ページ](https://graphics.stanford.edu/data/3Dscanrep/)の「Dragon」「Please acknowledge...」「Inappropriate uses of these models」を確認しました。

- **モデルとデータ**　研究利用、無償ミラー、無償再配布を認め、出所の明記を求めています。商用利用や販売製品への収録には、学術誌・書籍の例外を除き許可が必要です。
- **画像**　モデルから自分で作った画像も対象です。Stanford Computer Graphics Laboratory をクレジットした学術論文・書籍への掲載を明記しています。公開 README、紹介サイト、SNS について同じ許可が及ぶかは明記されていません。
- **表現**　Dragon は文化的な意義を持つ対象とされています。品位に配慮し、アニメーション、モーフィング、ブーリアン演算、破壊・溶解などの表現を避けるよう求めています。

**実データの照合**　手元の配布アーカイブ中の `dragon_vrip.ply` は展開済みの原本とバイト一致しました。原本の重複頂点を統合して面積ゼロの108面を除くと、頂点座標と面の向き・接続が描画用の435,545頂点・871,306面と一致しました。公式ページに記載された面数とは異なるため、ここには実ファイルの値を記載しています。再番号付けや材質の変更によって利用条件が外れるとは判断していません。

**公開判断**　[GitHub 利用規約 D.3〜D.5](https://docs.github.com/en/site-policy/github-terms/github-terms-of-service#d-user-generated-content) では公開内容を GitHub が表示・複製し、他のユーザーがフォークできる権利も必要です。研究目的、無料公開、クレジットだけを根拠に README 掲載可とは判断できません。Waltzkin の [MIT License](../../LICENSE) で第三者の素材に関する権利を付与することもできません。

掲載を希望する場合は配布ページの窓口 `scanrep-question@graphics.stanford.edu` に、静止画のみ、公開 GitHub README、無償閲覧とフォーク、モデル非同梱、コードは MIT という条件を示し、許可範囲と画像のライセンス表記を確認します。出典案は「Stanford Dragon — Stanford Computer Graphics Laboratory」です。

### TrueHDRI と背景

[Eitai Bridge](https://www.bandainamcostudios.com/projects/truehdri/library/eitaibridge_20190111_1215)・[BNS Cafe](https://www.bandainamcostudios.com/projects/truehdri/library/bnscafe_20190318_1047)・[Mifune Bridge](https://www.bandainamcostudios.com/projects/truehdri/library/mifunebridge_20190311_2140) は商用を含む利用・加工・再配布が可能で、クレジットは任意です。表記する場合は「©Bandai Namco Studios Inc.」。[CC0 の注意事項](https://creativecommons.org/publicdomain/zero/1.0/deed.ja)に従い、識別可能な人物や商標などは別に確認します。背景を非表示にしても鏡面への映り込みは残ります。

### 比較画像

今回の [Kick の検証](anisotropic-ggx.md#異方性金属と-arnold)には透かし付き出力が含まれます。[Autodesk の説明](https://help.autodesk.com/cloudhelp/2027/ENU/AR-Maya/files/am-Arnold_for_Maya_User_Guide/getting-started/arnold_for_maya_getting_started_am_Watermarks_html.html)ではライセンス確認をスキップした場合にも透かしが付きます。透かしの有無から契約の種類や掲載権限は特定できません。[一般条件第9節](https://www.autodesk.com/company/terms-of-use/en/general-terms)の評価版の制限が適用されるかを含め、利用した契約は未確認です。
