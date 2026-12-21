# LPF TOWER // 3x Monochrome CRT Installation Engine

縦積みモノクロブラウン管×3台向け「沈殿するローパスフィルタ」自作 C++/SDL2 音響・映像エンジン。

## 特徴
- **手元コントロールパネル（依存ゼロ SDL2 UI）**: CRT 3台を純粋映像のままフルスクリーン展開しつつ、作業モニター側で全24パラメータをリアルタイム調整
- **`params.cfg` 双方向ホットリロード**:
  - パネルでスライダーを動かすと自動で `params.cfg` へ書き出し
  - エディタで `params.cfg` を編集・保存すると約0.2秒以内に実機CRT・音・パネルへ即時反映
- **プリセット保存＆自動モーフィング (`presets/preset1..5.cfg`)**:
  - 好みの状態を最大5スロットへ保存し、`MORPH` ONで保存済みプリセット間を滑らかに自動補間ループ

## ビルド & 起動
```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
.\build\lpf-tower.exe
```

### 実機モノクロCRT×3台 起動例
```powershell
# ディスプレイ番号確認
.\build\lpf-tower.exe --list-displays

# CRT 3台へフルスクリーン展開 + 手元モニター[0]にコントロールパネル表示
.\build\lpf-tower.exe --displays 4,3,2 --raw

# 展示本番（パネル無し）
.\build\lpf-tower.exe --displays 4,3,2 --raw --no-panel
```

### 起動オプション
- `--displays T,M,B` : 上・中・下CRTへ割り当てるディスプレイ番号を指定してフルスクリーン展開
- `--display N` : 1画面プレビューを指定ディスプレイでフルスクリーン起動
- `--raw` : 擬似走査線・ビネット＆CRT側HUDを初期OFF（実機CRT出力向け）
- `--no-panel` : コントロールパネルを開かずに起動（実行中 `P` キーで開閉可）
- `--panel-display N` : コントロールパネルを開くディスプレイ番号（既定 `0`）
- `--config <path>` : 使用する設定ファイルパス（既定: プロジェクトルートの `params.cfg`）
- `--windowed` / `--multi` / `--list-displays` / `--smoke`

## コントロールパネル操作
- **スライダー左ドラッグ**: リアルタイム変更（離すと自動で `params.cfg` へ保存）
- **スライダー右クリック**: デフォルト値へリセット＋保存
- **マウスホイール**: カーソル下のスライダーを微調整＋保存
- **プリセット `P1`–`P5`**:
  - 左クリック: プリセット読込（`params.cfg` へも反映）
  - 右クリック / `Shift+クリック`: 現在状態をスロットへ保存（`presets/presetN.cfg`）
- **`MORPH`**: 保存済みプリセット（2個以上）間を `MORPH SEC` 秒ごとに滑らか自動補間ループ

## 調整可能パラメータ (`params.cfg`)
- **AUDIO**: `bpm`, `gravity`, `density`, `resonance`, `space_mix`, `drone_gain`, `kick_gain`, `master_gain`
- **VISUAL**: `scope_gain`, `grain_gain`, `grain_size`, `sediment_gain`, `shock_gain`, `invert_amt`, `invert_mode` (`0`:重なり反転 / `1`:ソラリゼーション / `2`:重なり＋キック全反転[0.5s安全制限付]), `trail_top`, `trail_mid`, `trail_bot`
- **CRT GAIN / MORPH**: `crt1_gain`, `crt2_gain`, `crt3_gain`, `gamma`, `morph_sec`
- **LAYOUT（3台一体ベゼル配置・プリセット切替/MORPHでも固定保護）**: `gap_12`, `gap_23`（上-中/中-下ベゼル隙間、画面高さ比）, `crt1_off_x/y`, `crt1_scale`, `crt2_off_x/y`, `crt2_scale`, `crt3_off_x/y`, `crt3_scale`

### 3台一体キャリブレーション手順
1. パネルの **`LAYOUT`** タブを開き、**`[ALGN]`**（または `L` キー）でアライメントグリッド表示
2. 中央垂直線が3台で一直線になるよう各CRTの `OFF X` を調整
3. 各CRTの画面サイズ・上下位置を `SCALE` / `OFF Y` で揃える
4. **3台をまたぐ大きなX字対角線が真っ直ぐ一直線に繋がる**よう `BEZEL 1-2` / `BEZEL 2-3` を調整（等速落下バーでベゼル通過タイミングも確認可能）
5. `L` キーでグリッド解除（設定は自動で `params.cfg` へ保存）

## キー操作
| キー | 機能 |
|---|---|
| `P` | コントロールパネル開閉 |
| `Ctrl+S` | `params.cfg` へ手動保存 |
| `F1`–`F5` / `Shift+F1`–`F5` | プリセット1–5 読込 / 保存 |
| `1` / `2` / `3` | CRT1(上) / CRT2(中) / CRT3(下) 出力ディスプレイ切替 |
| `A` / `Shift+A` | 3画面一括フルスクリーン展開 / 解除 |
| `F` / `Tab` / `0` | 個別フルスクリーン / 1⇄3ウィンドウ切替 / プレビュー先切替 |
| `K` / `M` / `Space` | 手動キック / ミュート / 一時停止 |
| `G` / `D` / `R` / `W` / `T` | 重力 / 密度 / レゾナンス / 空間Wet / 残光（`Shift`で減） |
| `H` / `S` / `Esc` | CRT側HUD / 擬似走査線 / 終了 |
