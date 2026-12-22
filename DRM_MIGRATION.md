# Linux / DRM-KMS 移行ガイド

3台縦積みモノクロCRT展示機を Windows から Linux（Debian 13 Minimal / DRM-KMS 3-CRTC 直出し）で稼働させる手順。

## 1. 推奨ディストロ
- **Debian 13 (Trixie) Minimal**（Netinst・デスクトップ環境なし・SSH server ON）
- 3台同時出力には 3 CRTC 以上を持つ GPU（例: 4x DP の NVIDIA + `nouveau`、Intel N100/Core i、AMD APU 等）

## 2. セットアップ（Debian 側）
```bash
sudo apt update
sudo apt install -y git build-essential pkg-config libsdl2-dev libdrm-dev libasound2-dev libdrm-tests alsa-utils
sudo usermod -aG video,render,audio,input $USER
sudo reboot
```
音声の初期ミュート解除（3.5mm アナログ出力）:
```bash
amixer -c 0 sset Master 85% unmute
sudo alsactl store
```

## 3. ビルド & 3台同時 DRM/KMS 起動
```bash
git clone https://github.com/sen10f/crt-lpf-tower.git
cd crt-lpf-tower
make smoke
```

接続中のコネクタ名を確認:
```bash
./build/lpf-tower-drm --list-connectors
```

起動例:
```bash
# 接続中ポートを自動割当（最大3台）
./run-drm.sh

# 上・中・下のポートを明示指定（例: DP-2=上, DP-3=中, DP-4=下）
./run-drm.sh --connectors DP-2,DP-3,DP-4

# 解像度を変更したい場合（既定は 480p: 720x480 → 640x480 → preferred）
./run-drm.sh --connectors DP-2,DP-3,DP-4 --mode 640x480

# HUD無しで起動
./run-drm.sh --connectors DP-2,DP-3,DP-4 --no-hud
```

### 実行中の操作（SSH または本体キーボード）
- `k`: 手動キック / `h`: HUD ON/OFF / `l`: 3台アライメントグリッド ON/OFF
- `e`: ランダムシード再抽選 / `m`: ミュート / `p` or `Space`: 一時停止
- `1`–`5`: プリセット読込 / `n`: 自動モーフィング ON/OFF
- `q` / `Esc` / `Ctrl+C`: 安全終了（起動前のTTY画面を自動復元）
- 別ターミナルから `params.cfg` を編集・保存すると0.2秒以内に3台CRTへ即時ホットリロード

## 4. 展示機自動起動（`systemd` 雛形）
```ini
# /etc/systemd/system/lpf-tower.service
[Unit]
Description=LPF Tower 3xCRT DRM/KMS Installation
After=sound.target systemd-udev-settle.service

[Service]
Type=simple
User=youruser
WorkingDirectory=/home/youruser/crt-lpf-tower
Environment=SDL_AUDIODRIVER=alsa
ExecStart=/home/youruser/crt-lpf-tower/build/lpf-tower-drm --connectors DP-2,DP-3,DP-4 --no-hud
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
```
