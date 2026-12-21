# Linux / DRM-KMS 移行ガイド

3台縦積みモノクロCRT展示機を Windows から Linux（DRM/KMS 直出し）へ移行するための手順と設計メモ。

## 1. 推奨ディストロ

### 本命: **Debian 12 (Bookworm) / 13 (Trixie) Minimal**（Netinst・デスクトップ環境なし）
- **長期展示の安定性**: ローリング更新による破損リスクがなく、電源断からの復旧も堅牢
- **完全ヘッドレス構成**: X11 / Wayland / デスクトップマネージャを入れず、TTY + DRM/KMS のみで起動可能
- **パッケージ整備**: `libsdl2-dev` / `libdrm-dev` / `libasound2-dev` が `apt` 一発で揃う
- **無人運用**: `systemd` サービス1つで電源ON→自動起動→展示開始まで完結

※最新GPUや特殊なHDMI-AV変換器で最新カーネルが必須な場合のみ **Arch Linux (Minimal)** を検討。

### ハードウェア要件（重要）
- **x86_64 ミニPC推奨**（Intel N100 / N97 / Core i系・AMD Ryzen APU 等）
  - 3台のCRT同時出力には **3 CRTC 以上**（3画面同時独立出力対応GPU）が必要
  - Raspberry Pi 4/5 は同時3系統の独立出力に制約が多いため、3台構成は x86_64 ミニPC + HDMI→AV変換器×3 が最も確実

## 2. セットアップ（Debian Minimal）

```bash
# 必要ツール & ライブラリ
sudo apt update
sudo apt install -y git build-essential pkg-config libsdl2-dev libdrm-dev libasound2-dev libdrm-tests

# 非rootで DRM/KMS・オーディオを触るためのグループ追加（再ログイン反映）
sudo usermod -aG video,render,audio,input $USER
```

## 3. リポジトリ取得 & 動作確認

```bash
git clone https://github.com/sen10f/crt-lpf-tower.git
cd crt-lpf-tower
make smoke
```

接続中のDRMコネクタ・CRTC・対応モード確認:
```bash
ls /sys/class/drm/
modetest -c
```

## 4. DRM/KMS 3台同時出力のアーキテクチャ方針

### 注意点: SDL2 `kmsdrm` の制約
- `SDL_VIDEODRIVER=kmsdrm ./build/lpf-tower` で単画面の KMSDRM 起動は可能だが、**SDL2 の `kmsdrm` バックエンドは基本1ディスプレイ/1ウィンドウ制約**がある。

### 推奨構成: `libdrm` 3-CRTC フロントエンド (`src/main_drm.cpp`)
本エンジンのコアは **SDL2・OS完全非依存の純C++17ヘッダ** として分離済み:
- `src/dsp.hpp` / `src/engine.hpp` (`SedimentEngine`): 48kHz float32 ステレオ生成＆物理演算
- `src/renderer.hpp` (`MonochromeCrtRenderer`): 320×240×3 の ARGB8888 バッファ生成
- `src/params.hpp` (`ControlState` / `ConfigManager`): `params.cfg` ホットリロード＆プリセット補間

したがって Linux DRM/KMS 移行時は、**表示と音声の入口だけ差し替えればコア一切変更なしで移行可能**:
1. **映像出力**: `libdrm` (`/dev/dri/card0`) を開き、接続された3つのコネクタ (`HDMI-A-1/2/3` や `DP-1/2/3`) に別々の CRTC + Dumb Buffer (ダブルバッファ) を割り当て、`renderer.pixels(0..2)` を各バッファへスケーリング/オフセット転送し `drmModePageFlip`（VSync同期）
2. **音声出力**: SDL2 Audio のみ (`SDL_Init(SDL_INIT_AUDIO)`、映像ドライバ不要) または ALSA (`libasound`)
3. **ライブ調整**: `params.cfg` のホットリロードがそのまま動くため、別PCから SSH 越しに `params.cfg` を編集するだけで実機CRT 3台をリアルタイム調整可能（または Web/TUI パネルを追加）

## 5. 展示機自動起動（`systemd` 雛形）

```ini
# /etc/systemd/system/lpf-tower.service
[Unit]
Description=LPF Tower 3xCRT Installation
After=sound.target systemd-udev-settle.service

[Service]
Type=simple
User=youruser
WorkingDirectory=/home/youruser/crt-lpf-tower
ExecStart=/home/youruser/crt-lpf-tower/build/lpf-tower --raw --no-panel
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
```
