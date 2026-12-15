# ESP32 Arducam Slack Camera

ESP32-WROOM と Arducam MEGA B0400 を使った遠隔撮影プロジェクト。

## 収録内容

- Phase 1：Arducam単体の撮影テスト
- Phase 2：ESP32のWi-Fi接続テスト
- Phase 3：ESP32上のWebカメラ
- Phase 4〜5：Slack API連携とSocket Mode `/snap` の統合版

Phase 0のGUI操作、Phase 4単独版、Phase 6の独立稼働専用スケッチは元アーカイブに存在しないため、作成していない。

## ディレクトリ

```text
ESP32-Arducam-Project/
├── .env.example
├── .gitignore
├── README.md
├── docs/
│   └── SOURCE_INVENTORY.md
├── libraries/
│   ├── Arducam_Mega/
│   ├── ArduinoJson/
│   └── WebSockets/
├── sketches/
│   ├── arducam_capture_test/
│   ├── esp32_wifi_test/
│   ├── arducam_web_camera/
│   └── arducam_slack_camera/
└── tools/
    ├── generate_secrets.py
    └── generate_secrets.bat
```

## 1. 認証情報を設定する

1. プロジェクト直下の `.env.example` をコピーする。
2. コピーしたファイル名を `.env` に変更する。
3. `.env` をメモ帳などで開き、以下を設定する。

```env
WIFI_SSID=自宅のWi-FiのSSID
WIFI_PASSWORD=自宅のWi-Fiパスワード

SLACK_BOT_TOKEN=xoxb-...
SLACK_APP_TOKEN=xapp-...
SLACK_CHANNEL_ID=C...
SLACK_ALLOWED_USER=
```

`SLACK_ALLOWED_USER` は任意。空欄の場合は、元の実装どおりチャンネル内のメンバーを許可する。特定のユーザーだけに制限する場合はSlackメンバーIDを設定する。

4. `tools/generate_secrets.bat` をダブルクリックする。
5. 各スケッチのフォルダーに `secrets.h` が生成されることを確認する。

Python 3 が必要。`python` または `py -3` コマンドで実行できる環境にする。

`.env` と `secrets.h` は `.gitignore` でGit管理対象外にしている。

## 2. Arduino IDEで開く

Arduino IDEの「ファイル > 環境設定」で、スケッチブックの場所をこのプロジェクトのルートフォルダーに設定する。
このフォルダー直下の `libraries` をArduino IDEがライブラリとして認識する。

その後、使いたい `.ino` をArduino IDEで開く。

例：
- `sketches/arducam_capture_test/arducam_capture_test.ino`
- `sketches/esp32_wifi_test/esp32_wifi_test.ino`
- `sketches/arducam_web_camera/arducam_web_camera.ino`
- `sketches/arducam_slack_camera/arducam_slack_camera.ino`

ESP32ボードパッケージなど、Arduino IDE側のボード設定は元の開発環境に合わせて選択する。

## 3. Git管理

利用可能なスナップショットに合わせてタグを付けている。

- `phase-1-camera-capture`
- `phase-2-wifi-test`
- `phase-3-web-camera`
- `phase-5-slack-socket-mode`
- `phase-6-independent`（Phase 5と同じファームウェア。Phase 6は運用形態の確認のみ）

Phase 4単独のソースは元アーカイブにないため、Phase 4の独立タグは作っていない。

## 4. 注意事項

`.env` から生成した認証情報は、コンパイル後のファームウェアには含まれる。`.env` 分離はGitへの誤登録を防ぐためのもので、ファームウェア解析への対策ではない。

今回の整理ではソースコードとライブラリを選別し、認証情報を除去した。Arduino IDEでのコンパイルと実機テストは、この環境から実施していないため、利用前に再ビルドして確認すること。
