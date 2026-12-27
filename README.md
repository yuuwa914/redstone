# Redstone Tweaks 再現版 (RedstoneTweaksRepro)

Zitsuin さんの **Redstone Tweaks 0.1.2-beta**（Minecraft Bedrock Android /
LeviLauncher 向け preload-native MOD）を、配布バイナリ
`libRedstoneTweaks.so` の静的解析（シンボル・文字列・逆アセンブル）だけから
再現したプロジェクトです。オリジナルのバイナリは実行していません。
解析で判明した仕様と、近似・未確認の部分は [ANALYSIS.md](ANALYSIS.md) に
まとめています。

## 機能

Mod Menu に独立して ON/OFF できる 5 モジュールを登録します（初期状態は
すべて OFF）。

| モジュール | 表示内容 |
|---|---|
| Redstone Dust - Signal Strength | レッドストーンダストの信号強度 0–15 を上面に数字表示 |
| Repeater - Signal Delay | リピーターの遅延。向きに合わせて表示、1–4 / 0–3 切替可 |
| Display Fill Level | コンポスター / 大釜の充填レベル。数字 / テクスチャ数字 / 充填バー |
| Daylight Detector - Signal Strength | 日照センサーの信号 0–15 を側面 4 面に表示 |
| Note Block - Note & Instrument | 音階 0–24 と楽器イニシャル（例 `12H`）。全 6 面表示・電源インジケータ可 |

各モジュール共通で、表示距離（水平/垂直）、位置オフセット、回転、数字サイズ、
カスタムカラー（RGB レインボー、色、明るさ）、影、設定リセットを持ちます。

設定は `config/redstonetweaks.cfg` に保存されます。旧形式の
`config/redstone.cfg` / `config/repeater.cfg` がある場合は初回に読み込んで
統合ファイルへ移行し、旧ファイルは `.migrated` を付けてリネームします。

## 対応バージョン（2026-12-27 時点の最新）

- Minecraft Bedrock **26.71**（Android 表示 `1.26.71.1`、12月15日配信の
  ホットフィックス）を対象にしています。Preview/Beta 27.0.22 は対象外です。
- LeviLauncher-Android **v1.7.8 以降**（26.70 対応は v1.7.3 で追加）、
  preloader-android SDK **0.2.3**（最新タグ）でビルドします。
- ただし、シグネチャと構造体オフセットが 26.71 の `libminecraftpe.so` で
  そのまま解決するかは未検証です。確認方法は2つあります。
  1. 実機で一度起動すると `config/redstonetweaks-diagnostics.txt` に
     各シグネチャの解決可否とフック状態が書かれます。
  2. PC で `python3 tools/check_signatures.py <libminecraftpe.so か APK>`
     を実行すると、全シグネチャの一致数とブロック状態オフセットを
     静的に検査できます（APK の場合は中の
     `lib/arm64-v8a/libminecraftpe.so` を自動で読みます。分割 APK の
     場合は `config.arm64_v8a` スプリット側を指定してください）。
- どちらかで MISS が出たら、その結果（または `libminecraftpe.so` 自体）を
  渡してもらえれば、26.71 用にシグネチャを更新します。

## ビルド

結生さんの既存 MOD と同じ構成です（CMake + preloader-android 0.2.3）。

- GitHub に push すると `.github/workflows/build.yml` が
  arm64-v8a / android-24 / Release でビルドし、artifact
  `RedstoneTweaks-levipack`（`manifest.json` + `libRedstoneTweaks.so`）を
  生成します。
- ローカルでは Android NDK を指定して通常どおり CMake ビルドできます。

アイコン（`icon.png`）はオリジナルの配布物からコピーしていないため
含まれていません。必要なら自分のアイコンを追加し、manifest に
`"icon": "icon.png"` を足してください。

## 検証状況

- ホスト g++（C++20、`jni.h` / `android/log.h` / fmt のスタブ使用）で
  構文チェックとオブジェクト生成、`PLGetModRegistration` のエクスポートを
  確認済み。
- Android NDK での実ビルドと実機（Pixel 10a）での表示確認は未実施です。
  シグネチャや構造体オフセットはオリジナルと同じ値を使っていますが、
  ゲームバージョンが違うと解決に失敗し、その場合はフックを張らずに
  メニューと設定だけが動く状態になります（オリジナルと同じ挙動）。

## 実機で確認してほしいこと

1. Mod Menu に 5 モジュールが出て、ON/OFF と設定変更が再起動後も残るか
2. ダスト 0 / 15、リピーター遅延 1–4（向き 4 方向）、日照センサー、
   コンポスター、大釜、音符ブロックの表示値が正しいか
3. 数字がブロック面に張り付いて見えるか（浮く・沈む・裏返る場合は
   オフセット/回転の既定値か面の向きがずれている可能性）
4. クラッシュしないか（特にワールド入退出、モジュール全 ON で移動）

## 26.71 シグネチャ照合結果（2026-12-27）

実機の Minecraft 1.26.71.1 `libminecraftpe.so` で全シグネチャが
一意に一致することを確認済みです（nativeBlockStateOffset=304）。
オリジナルのシグネチャは大半が 26.71 で不一致だったため、
26.71 用に書き換えています。tessBegin は x8 の隠し戻り値ポインタに
対応済みです。

残る未確認事項は実機での表示と、プレイヤー/render 構造体
オフセットの妥当性です。起動後に
`config/redstonetweaks-diagnostics.txt` の `runtime` 行を見ると、
位置・BlockSource・テッセレーター・カメラが取れているか分かります。
