# ソースコード整理結果

## 採用したスケッチ

| 保存先 | 元ファイル | 位置付け |
|---|---|---|
| `sketches/arducam_capture_test/` | `Arduino/arducam_capture_test/` | Phase 1：カメラ単体撮影 |
| `sketches/esp32_wifi_test/` | `Arduino/esp32_wifi_test/` | Phase 2：Wi-Fi接続確認 |
| `sketches/arducam_web_camera/` | `Arduino/arducam_web_camera/` | Phase 3：Webカメラ |
| `sketches/arducam_slack_camera/` | `Arduino/arducam_slack_camera/` | Phase 4〜5：Slack API連携・Socket Mode統合版 |

Phase 0のGUI操作はArduinoスケッチではないため、このZIPには含まれていない。
Phase 4単独のスケッチはアーカイブ内に存在せず、Slack API連携とPhase 5のSocket Mode機能は統合版に含まれている。
Phase 6はファームウェア変更ではなく、PCから切り離した実機運用の確認なので、独立したソースファイルは存在しない。

## 除外したスケッチ

- `Blinking_LED`
- `CdsCellControll1`
- `CdsCellControll2`
- `LED_Controll`〜`LED_Controll6`
- `Serial_Export`
- `sketch_nov8a`（ステッピングモーター制御の別用途コード）

これらは今回のArducam Slackカメラとは別用途のため除外した。

## ライブラリ

採用スケッチの `#include` と `library.properties` を確認し、次の3ライブラリのみを残した。

- Arducam_Mega 3.0.0
- ArduinoJson 7.4.3
- WebSockets 2.7.2

各ライブラリの `src` と、ライセンス・ライブラリ情報を残し、サンプル、テスト、ビルド補助ファイルは除外した。

## 認証情報

元アーカイブのスケッチにはWi-Fi認証情報およびSlack Tokenがソースコードに直接記載されていた。
整理版ではそれらの値をすべて削除し、`.env` から生成する `secrets.h` に分離した。
