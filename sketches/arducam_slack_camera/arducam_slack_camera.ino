
#include <WiFiClientSecure.h>
#include <WebSocketsClient.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <WiFi.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <Arducam_Mega.h>
#include "secrets.h"

// Wi-Fi and Slack credentials are loaded from secrets.h.
// LittleFSの初回フォーマット許可
const bool FORMAT_IF_FAILED = false;

// カメラ設定
const int CS = 17;
const char* PHOTO_PATH = "/arducam_capture.bin";

Arducam_Mega camera(CS);
WebServer server(80);

// Phase 5: Slack撮影の設定
// 必要なら true にすると、電源投入後から定期撮影が有効になる。
const bool AUTO_CAPTURE_ON_BOOT = false;
const unsigned long AUTO_CAPTURE_INTERVAL_MS = 5UL * 60UL * 1000UL;
const CAM_IMAGE_MODE SLACK_RESOLUTION = CAM_IMAGE_MODE_QXGA; // 2048x1536
const bool SLACK_REMOTE_ENABLED = true;
const unsigned long SOCKET_RETRY_MS = 10000UL;
const unsigned long SOCKET_CONNECT_TIMEOUT_MS = 20000UL;
// SLACK_ALLOWED_USER is loaded from secrets.h.
bool autoCaptureEnabled = AUTO_CAPTURE_ON_BOOT;
unsigned long lastCaptureAttempt = 0;
// ESP-IDF 5.5.x / Arduino ESP32 3.3.12+ の組み込みCAバンドル。
// WebSocketsライブラリにも同じ信頼済みCAを渡し、TLS検証を維持する。
extern const uint8_t slackCaStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t slackCaEnd[] asm("_binary_x509_crt_bundle_end");
WebSocketsClient slackSocket;
bool socketStarted = false;
bool socketReady = false;
bool socketRefresh = false;
bool snapPending = false;
String snapUser;
String lastEnvelope;
String lastTrigger;
unsigned long lastSocketAttempt = 0;
unsigned long socketStartedAt = 0;


// Web画面
const char HTML[] = R"HTML(
<!DOCTYPE html>
<html lang="ja">
<head>
  <meta charset="UTF-8">
  <meta name="viewport"
        content="width=device-width, initial-scale=1">

  <title>ESP32 Web Camera</title>

  <style>
    * {
      box-sizing: border-box;
    }

    body {
      background: #0d1117;
      color: #e6edf3;
      font-family: sans-serif;
      text-align: center;
      margin: 0;
      padding: 24px;
    }

    .container {
      max-width: 1000px;
      margin: auto;
    }

    .panel {
      background: #161b22;
      border: 1px solid #30363d;
      border-radius: 12px;
      padding: 20px;
    }

    .preview {
      background: #080b10;
      border: 1px solid #30363d;
      border-radius: 8px;
      min-height: 200px;
      margin-bottom: 20px;
      display: flex;
      align-items: center;
      justify-content: center;
    }

    img {
      display: block;
      max-width: 100%;
      height: auto;
      border-radius: 8px;
    }

    button, select {
      padding: 12px 18px;
      border-radius: 6px;
      border: 1px solid #30363d;
      font-size: 16px;
      margin: 4px;
    }

    select {
      background: #21262d;
      color: white;
    }

    button {
      background: #238636;
      color: white;
      cursor: pointer;
    }

    button:disabled {
      opacity: 0.5;
    }

    #status {
      color: #8b949e;
    }

    a {
      color: #58a6ff;
    }
  </style>
</head>

<body>
  <div class="container">

    <h1>ESP32 Web Camera</h1>
    <p>Arducam MEGA B0400 / 3MP</p>

    <div class="panel">

      <div class="preview">
        <img id="image" alt="Camera Preview">
      </div>

      <select id="resolution">
        <option value="qvga">320 x 240</option>
        <option value="vga">640 x 480</option>
        <option value="hd">1280 x 720</option>
        <option value="qxga">2048 x 1536</option>
      </select>

      <button id="captureButton"
              onclick="capture()">
        写真を撮影
      </button>

      <p id="status">撮影待機中</p>

      <a href="/status" target="_blank">
        デバイス情報
      </a>

    </div>
  </div>

  <script>
    function capture() {
      const button =
        document.getElementById("captureButton");

      const resolution =
        document.getElementById("resolution").value;

      const image =
        document.getElementById("image");

      const status =
        document.getElementById("status");

      button.disabled = true;
      status.textContent = "撮影中...";

      const start = performance.now();

      image.onload = function() {
        const seconds =
          ((performance.now() - start) / 1000)
            .toFixed(2);

        status.textContent =
          "撮影完了 / " +
          image.naturalWidth + " x " +
          image.naturalHeight + " / " +
          seconds + "秒";

        button.disabled = false;
      };

      image.onerror = function() {
        status.textContent = "撮影失敗";
        button.disabled = false;
      };

      image.src =
        "/capture?res=" + resolution +
        "&t=" + Date.now();
    }
  </script>

</body>
</html>
)HTML";

// 解像度を取得
CAM_IMAGE_MODE getResolution() {
  String res = server.arg("res");

  if (res == "qxga") {
    return CAM_IMAGE_MODE_QXGA;
  }

  if (res == "hd") {
    return CAM_IMAGE_MODE_HD;
  }

  if (res == "vga") {
    return CAM_IMAGE_MODE_VGA;
  }

  return CAM_IMAGE_MODE_QVGA;
}

// 撮影前の試し撮り（自動露出・ホワイトバランスの安定化）
// 試し撮り画像は保存・送信せず、カメラのFIFOから読み捨てる。
bool warmUpCamera(CAM_IMAGE_MODE resolution) {
  const int WARMUP_FRAMES = 5;
  const unsigned long WARMUP_INTERVAL_MS = 1000;
  uint8_t dummyBuffer[200];

  Serial.println("Camera warming up...");

  for (int i = 0; i < WARMUP_FRAMES; i++) {
    CamStatus result = camera.takePicture(
      resolution,
      CAM_IMAGE_PIX_FMT_JPG);

    if (result != CAM_ERR_SUCCESS) {
      Serial.println("Warmup capture failed");
      return false;
    }

    uint32_t total = camera.getTotalLength();
    uint32_t received = 0;

    if (total == 0) {
      Serial.println("Warmup image empty");
      return false;
    }

    while (camera.getReceivedLength() > 0) {
      uint8_t request = min(
        (uint32_t)sizeof(dummyBuffer),
        (uint32_t)camera.getReceivedLength());

      uint32_t count = camera.readBuff(dummyBuffer, request);

      if (count == 0 || count > request || count > total - received) {
        Serial.println("Warmup read failed");
        return false;
      }

      received += count;
      yield();
    }

    if (received != total) {
      Serial.println("Warmup image incomplete");
      return false;
    }

    Serial.printf("Warmup: %d/%d\n", i + 1, WARMUP_FRAMES);
    delay(WARMUP_INTERVAL_MS);
  }

  return true;
}

// 写真を撮影して一時保存する
bool captureToFile(
  CAM_IMAGE_MODE resolution,
  uint32_t& jpegOffset,
  uint32_t& jpegLength) {
  // Web撮影・Slack送信の両方で試し撮りを行う。
  if (!warmUpCamera(resolution)) {
    return false;
  }

  Serial.println("Taking picture...");

  CamStatus result = camera.takePicture(
    resolution,
    CAM_IMAGE_PIX_FMT_JPG);

  if (result != CAM_ERR_SUCCESS) {
    Serial.println("Capture failed");
    return false;
  }

  uint32_t total = camera.getTotalLength();

  if (total == 0) {
    Serial.println("Empty image");
    return false;
  }

  // 一時ファイルを開く
  File file = LittleFS.open(
    PHOTO_PATH,
    "w");

  if (!file) {
    Serial.println("File open failed");
    return false;
  }

  uint8_t buffer[200];

  uint32_t received = 0;
  int32_t soi = -1;
  int32_t eoi = -1;

  uint8_t previous = 0;

  bool readSuccess = true;

  while (camera.getReceivedLength() > 0) {
    uint8_t request = min(
      (uint32_t)sizeof(buffer),
      (uint32_t)camera.getReceivedLength());

    uint8_t count = camera.readBuff(
      buffer,
      request);

    if (count == 0) {
      readSuccess = false;
      break;
    }

    for (int i = 0; i < count; i++) {
      uint8_t current = buffer[i];
      uint32_t position = received + i;

      // JPEG開始マーカー FF D8
      if (position > 0 && previous == 0xFF && current == 0xD8 && soi == -1) {
        soi = position - 1;
      }

      // JPEG終了マーカー FF D9
      if (soi >= 0 && previous == 0xFF && current == 0xD9) {
        eoi = position;
      }

      previous = current;
    }

    if (file.write(buffer, count) != count) {
      Serial.println("File write failed");
      readSuccess = false;
      break;
    }

    received += count;
    yield();
  }

  file.close();

  if (!readSuccess || received != total || soi < 0 || eoi <= soi + 2) {

    LittleFS.remove(PHOTO_PATH);

    Serial.println("JPEG check: FAILED");
    return false;
  }

  jpegOffset = soi;
  jpegLength = eoi - soi + 1;

  Serial.println("JPEG check: OK");

  Serial.printf(
    "FIFO size: %lu bytes\n",
    (unsigned long)total);

  Serial.printf(
    "JPEG size: %lu bytes\n",
    (unsigned long)jpegLength);

  Serial.printf(
    "Trailing bytes: %lu\n",
    (unsigned long)(received - eoi - 1));

  return true;
}

// GET /
void handleRoot() {
  server.send(
    200,
    "text/html; charset=UTF-8",
    HTML);
}

// GET /capture
void handleCapture() {
  uint32_t offset = 0;
  uint32_t length = 0;

  if (!captureToFile(
        getResolution(),
        offset,
        length)) {

    server.send(
      500,
      "text/plain",
      "Capture failed");

    return;
  }

  File file = LittleFS.open(
    PHOTO_PATH,
    "r");

  if (!file || !file.seek(offset)) {
    if (file) file.close();

    server.send(
      500,
      "text/plain",
      "File read failed");

    return;
  }

  server.sendHeader(
    "Cache-Control",
    "no-store");

  server.setContentLength(length);

  server.send(
    200,
    "image/jpeg",
    "");

  auto client = server.client();

  uint8_t buffer[1024];

  uint32_t remaining = length;

  while (remaining > 0 && client.connected()) {

    size_t request = min(
      (uint32_t)sizeof(buffer),
      remaining);

    size_t count = file.read(
      buffer,
      request);

    if (count == 0) {
      break;
    }

    size_t written = client.write(
      buffer,
      count);

    if (written != count) {
      break;
    }

    remaining -= count;

    yield();
  }

  file.close();

  if (remaining == 0) {
    Serial.println(
      "Image sent successfully");
  } else {
    Serial.println(
      "Image transfer interrupted");

    client.stop();
  }

  Serial.println("--------------------");
}

// GET /status
void handleStatus() {
  String json = "{";

  json += "\"ip\":\"";
  json += WiFi.localIP().toString();
  json += "\",";

  json += "\"rssi\":";
  json += String(WiFi.RSSI());
  json += ",";

  json += "\"free_heap\":";
  json += String(ESP.getFreeHeap());
  json += ",";

  json += "\"filesystem_total\":";
  json += String(LittleFS.totalBytes());
  json += ",";

  json += "\"filesystem_used\":";
  json += String(LittleFS.usedBytes());
  json += ",";

  json += "\"uptime_ms\":";
  json += String(millis());

  json += ",\"auto_capture\":";
  json += (autoCaptureEnabled ? "true" : "false");
  json += ",\"auto_interval_ms\":";
  json += String(AUTO_CAPTURE_INTERVAL_MS);
  json += ",\"slack_socket_ready\":";
  json += (socketReady ? "true" : "false");

  json += "}";

  server.send(
    200,
    "application/json",
    json);
}


// TLS通信に必要な時刻同期
bool syncClock() {
  if (time(nullptr) >= 1700000000) {
    return true;
  }

  configTime(
    0, 0,
    "ntp.nict.jp",
    "pool.ntp.org");

  unsigned long start = millis();

  while (time(nullptr) < 1700000000) {
    if (millis() - start > 20000) {
      Serial.println("NTP sync failed");
      return false;
    }

    delay(500);
  }

  Serial.println("Clock synchronized");
  return true;
}

// Slack APIへのPOSTリクエスト
bool slackPostWithToken(
  const char* url,
  const char* contentType,
  const String& body,
  JsonDocument& response,
  const char* token) {
  WiFiClientSecure client;

  // TLS証明書を検証する
  client.useBuiltinCACertBundle();

  HTTPClient https;

  https.setConnectTimeout(15000);
  https.setTimeout(30000);

  if (!https.begin(client, url)) {
    Serial.println("HTTPS begin failed");
    return false;
  }

  https.addHeader(
    "Authorization",
    String("Bearer ") + token);

  https.addHeader(
    "Content-Type",
    contentType);

  int code = https.POST(body);

  Serial.printf("HTTP status: %d\n", code);

  if (code != 200) {
    https.end();
    return false;
  }

  String payload = https.getString();

  https.end();

  DeserializationError error =
    deserializeJson(response, payload);

  if (error) {
    Serial.println("JSON parse failed");
    return false;
  }

  if (!response["ok"].as<bool>()) {
    Serial.print("Slack API error: ");
    Serial.println(
      response["error"].as<const char*>());

    return false;
  }

  return true;
}

bool slackPost(const char* url, const char* contentType,
               const String& body, JsonDocument& response) {
  return slackPostWithToken(url, contentType, body, response, SLACK_TOKEN);
}

// STEP 1: アップロード先URLの取得
bool getUploadURL(
  uint32_t length,
  String& uploadURL,
  String& fileID) {
  Serial.println("[1/3] Getting upload URL");

  JsonDocument response;

  String body = "filename=esp32_camera.jpg";
  body += "&length=";
  body += String(length);

  if (!slackPost(
        "https://slack.com/api/files.getUploadURLExternal",
        "application/x-www-form-urlencoded",
        body,
        response)) {
    return false;
  }

  uploadURL =
    response["upload_url"].as<String>();

  fileID =
    response["file_id"].as<String>();

  if (!uploadURL.startsWith(
        "https://files.slack.com/")
      || fileID.length() == 0) {
    Serial.println("Invalid upload response");
    return false;
  }

  Serial.println("Upload URL acquired");

  return true;
}

// STEP 2: JPEGバイナリのアップロード
bool uploadImage(
  const String& uploadURL,
  uint32_t offset,
  uint32_t length) {
  Serial.println("[2/3] Uploading JPEG");

  File file = LittleFS.open(
    PHOTO_PATH,
    "r");

  if (!file) {
    Serial.println("Image file open failed");
    return false;
  }

  if (file.size() < offset + length || !file.seek(offset)) {

    file.close();

    Serial.println("Invalid image range");
    return false;
  }

  WiFiClientSecure client;
  client.useBuiltinCACertBundle();

  HTTPClient https;

  https.setConnectTimeout(15000);
  https.setTimeout(30000);

  if (!https.begin(client, uploadURL)) {
    file.close();

    Serial.println("Upload connection failed");
    return false;
  }

  https.addHeader(
    "Content-Type",
    "application/octet-stream");

  // JPEG部分だけをファイルから分割送信
  int code = https.sendRequest(
    "POST",
    &file,
    length);

  Serial.printf(
    "Upload HTTP status: %d\n",
    code);

  https.end();
  file.close();

  if (code != 200) {
    Serial.println("Image upload failed");
    return false;
  }

  Serial.println("Image uploaded");

  return true;
}

// STEP 3: アップロード完了・投稿
bool completeUpload(
  const String& fileID, const String& threadTS) {
  Serial.println("[3/3] Completing upload");

  JsonDocument request;

  request["channel_id"] = SLACK_CHANNEL;
  if (threadTS.length() > 0) request["thread_ts"] = threadTS;

  request["initial_comment"] =
    "ESP32 Camera: Photo captured";

  request["files"][0]["id"] = fileID;

  request["files"][0]["title"] =
    "ESP32 Camera Photo";

  String body;

  serializeJson(request, body);

  JsonDocument response;

  return slackPost(
    "https://slack.com/api/files.completeUploadExternal",
    "application/json",
    body,
    response);
}

// 撮影からSlack送信まで実行する
bool captureAndSendToSlack(const String& threadTS) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi disconnected");
    return false;
  }

  if (!syncClock()) {
    return false;
  }

  uint32_t offset = 0;
  uint32_t length = 0;

  // Slack用の解像度（先頭の設定から変更可能）
  if (!captureToFile(
        SLACK_RESOLUTION,
        offset,
        length)) {
    Serial.println("Capture failed");
    return false;
  }

  String uploadURL;
  String fileID;

  if (!getUploadURL(
        length,
        uploadURL,
        fileID)) {
    return false;
  }

  if (!uploadImage(
        uploadURL,
        offset,
        length)) {
    return false;
  }

  if (!completeUpload(fileID, threadTS)) {
    return false;
  }

  Serial.println("--------------------");
  Serial.println("Slack upload: SUCCESS");
  Serial.println("--------------------");

  return true;
}



// /snap は通常の投稿ではないため、Socket Mode で直接受信する。
// ACK は撮影前に送信する。撮影はイベントコールバック外で実行する。
void onSlackSocketEvent(WStype_t type, uint8_t* payload, size_t length) {
  if (type == WStype_DISCONNECTED) {
    socketReady = false;
    socketRefresh = true;
    return;
  }
  if (type == WStype_CONNECTED) {
    Serial.println("Slack WebSocket connected");
    return;
  }
  if (type != WStype_TEXT) return;

  JsonDocument message;
  if (deserializeJson(message, payload, length)) {
    Serial.println("Socket JSON parse failed");
    return;
  }
  String eventType = message["type"].as<String>();
  if (eventType == "hello") {
    socketReady = true;
    Serial.println("Slack Socket Mode READY: /snap");
    return;
  }
  if (eventType == "disconnect") {
    socketRefresh = true;
    return;
  }

  String envelope = message["envelope_id"].as<String>();
  if (!envelope.length()) return;
  JsonDocument ack;
  ack["envelope_id"] = envelope;
  bool accepted = false;
  String user;
  String trigger;
  const char* reply = nullptr;

  if (eventType == "slash_commands") {
    JsonObjectConst command = message["payload"].as<JsonObjectConst>();
    String name = command["command"].as<String>();
    String channel = command["channel_id"].as<String>();
    user = command["user_id"].as<String>();
    trigger = command["trigger_id"].as<String>();
    if (name != "/snap") {
      reply = "Unknown command.";
    } else if (channel != SLACK_CHANNEL || !user.length() ||
               (SLACK_ALLOWED_USER[0] && user != SLACK_ALLOWED_USER)) {
      reply = "このチャンネルまたはユーザーには撮影権限がありません。";
    } else if (envelope == lastEnvelope ||
               (trigger.length() && trigger == lastTrigger)) {
      // 再配送をACKするが、二重撮影しない。
    } else if (snapPending) {
      reply = "撮影要求を処理中です。少し後に再実行してください。";
    } else {
      accepted = true;
      reply = "撮影を受け付けました。写真はチャンネルの受付メッセージのスレッドに届きます。";
    }
  }
  if (reply && message["accepts_response_payload"].as<bool>()) {
    ack["payload"]["response_type"] = "ephemeral";
    ack["payload"]["text"] = reply;
  }
  String ackText;
  serializeJson(ack, ackText);
  if (!slackSocket.sendTXT(ackText)) {
    Serial.println("Socket ACK failed");
    return;
  }
  if (accepted) {
    snapUser = user;
    lastEnvelope = envelope;
    lastTrigger = trigger;
    snapPending = true;
    Serial.println("/snap received and acknowledged");
  }
}

// 一時的なURLを再取得してWSS接続を作成する。
bool openSlackSocket() {
  if (!syncClock()) return false;
  JsonDocument response;
  if (!slackPostWithToken("https://slack.com/api/apps.connections.open",
                          "application/x-www-form-urlencoded", "",
                          response, SLACK_APP_TOKEN)) return false;
  String url = response["url"].as<String>();
  if (!url.startsWith("wss://")) return false;
  int slash = url.indexOf('/', 6);
  if (slash < 0) return false;
  String host = url.substring(6, slash);
  String path = url.substring(slash);
  // Slackが返したURLのみ接続。URLに含まれる秘密情報はログに出さない。
  if (!host.endsWith(".slack.com")) {
    Serial.println("Unexpected Slack WebSocket hostname");
    return false;
  }
  size_t caSize = (size_t)((uintptr_t)slackCaEnd - (uintptr_t)slackCaStart);
  if (caSize == 0) return false;
  socketRefresh = false;
  socketReady = false;
  slackSocket.beginSslWithBundle(host.c_str(), 443, path.c_str(),
                                 slackCaStart, caSize, "");
  slackSocket.setReconnectInterval(SOCKET_RETRY_MS);
  slackSocket.enableHeartbeat(15000, 5000, 2);
  socketStarted = true;
  socketStartedAt = millis();
  Serial.println("Connecting to Slack Socket Mode...");
  return true;
}

void closeSlackSocket() {
  if (socketStarted) slackSocket.disconnect();
  socketStarted = false;
  socketReady = false;
  socketRefresh = false;
}

void serviceSlackSocket() {
  if (!SLACK_REMOTE_ENABLED || WiFi.status() != WL_CONNECTED) {
    closeSlackSocket();
    return;
  }
  if (socketStarted) {
    slackSocket.loop();
    if (socketRefresh || (!socketReady &&
        millis() - socketStartedAt >= SOCKET_CONNECT_TIMEOUT_MS)) {
      closeSlackSocket();
      lastSocketAttempt = millis();
    }
  }
  if (!socketStarted && millis() - lastSocketAttempt >= SOCKET_RETRY_MS) {
    lastSocketAttempt = millis();
    openSlackSocket();
  }
}

// Slackのスラッシュコマンドには投稿のtsが存在しない。
// Botで受付メッセージを作成し、そのtsを画像のthread_tsに使う。
bool postSnapParent(const String& user, String& threadTS) {
  JsonDocument request;
  request["channel"] = SLACK_CHANNEL;
  request["text"] = String("撮影リクエスト /snap ( <@") + user + "> )";
  String body;
  serializeJson(request, body);
  JsonDocument response;
  if (!slackPost("https://slack.com/api/chat.postMessage", "application/json", body, response)) return false;
  threadTS = response["ts"].as<String>();
  return threadTS.length() > 0;
}

void postSnapFailure(const String& threadTS) {
  JsonDocument request;
  request["channel"] = SLACK_CHANNEL;
  request["thread_ts"] = threadTS;
  request["text"] = "撮影または画像送信に失敗しました。ESP32のログを確認してください。";
  String body;
  serializeJson(request, body);
  JsonDocument response;
  slackPost("https://slack.com/api/chat.postMessage", "application/json", body, response);
}

void runSlackCapture(const char* source) {
  // ESP32-WROOM のRAMを節約するため、画像送信中はWSSを閉じる。
  closeSlackSocket();
  Serial.printf("Slack capture requested: %s\n", source);
  if (!captureAndSendToSlack(String())) {
    Serial.println("Slack upload: FAILED");
  }
  lastCaptureAttempt = millis();
  lastSocketAttempt = millis() - SOCKET_RETRY_MS;
}

void runSnapCapture() {
  String user = snapUser;
  snapPending = false;
  closeSlackSocket();
  String threadTS;
  if (!postSnapParent(user, threadTS)) {
    Serial.println("/snap parent message failed");
  } else if (!captureAndSendToSlack(threadTS)) {
    Serial.println("/snap upload FAILED");
    postSnapFailure(threadTS);
  } else {
    Serial.println("/snap thread upload SUCCESS");
  }
  lastCaptureAttempt = millis();
  lastSocketAttempt = millis() - SOCKET_RETRY_MS;
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // カメラの初期化
  Serial.println("Initializing camera...");

  if (camera.begin() != CAM_ERR_SUCCESS) {
    Serial.println(
      "Camera initialization failed");

    while (true) {
      delay(1000);
    }
  }

  Serial.println("Camera initialized");

  camera.setAutoExposure(true);
  camera.setAutoISOSensitive(true);
  camera.setAutoWhiteBalanceMode((CAM_WHITE_BALANCE)0);
  camera.setAutoWhiteBalance(true);
  camera.setColorEffect((CAM_COLOR_FX)0);
  camera.setBrightness((CAM_BRIGHTNESS_LEVEL)1);
  camera.setEV((CAM_EV_LEVEL)3);

  delay(2000);

  // ファイルシステムの初期化
  if (!LittleFS.begin(FORMAT_IF_FAILED)) {
    Serial.println("LittleFS mount failed");

    while (true) {
      delay(1000);
    }
  }

  Serial.println("LittleFS initialized");

  // Wi-Fi接続
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  WiFi.begin(ssid, password);

  Serial.print("Connecting to Wi-Fi");

  unsigned long start = millis();

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");

    if (millis() - start >= 30000) {
      Serial.println("\nWi-Fi timeout; reconnecting in background");
      break;
    }
  }

  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("Wi-Fi connected");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Waiting for Wi-Fi reconnection");
  }

  // ルーティング
  server.on("/", HTTP_GET, handleRoot);

  server.on(
    "/capture",
    HTTP_GET,
    handleCapture);

  server.on(
    "/status",
    HTTP_GET,
    handleStatus);

  server.begin();

  Serial.println("Web server started");

  Serial.print("Open: http://");
  Serial.println(WiFi.localIP());

  lastCaptureAttempt = millis();
  slackSocket.onEvent(onSlackSocketEvent);
  lastSocketAttempt = millis() - SOCKET_RETRY_MS;
  Serial.println("Phase 5: /snap = thread photo, s = capture, a = auto on/off");
  Serial.printf("Auto capture: %s\n", autoCaptureEnabled ? "ON" : "OFF");
}

void loop() {
  server.handleClient();

  // 既存のシリアル撮影と、定期撮影の切り替え。
  while (Serial.available() > 0) {
    char command = Serial.read();
    if (command == 's') {
      runSlackCapture("serial");
    } else if (command == 'a') {
      autoCaptureEnabled = !autoCaptureEnabled;
      lastCaptureAttempt = millis();
      Serial.printf("Auto capture: %s\n", autoCaptureEnabled ? "ON" : "OFF");
    }
  }

  serviceSlackSocket();
  if (WiFi.status() == WL_CONNECTED) {
    if (snapPending) {
      runSnapCapture();
    }

    // 長時間delayせず、経過時間で自動撮影する。
    if (autoCaptureEnabled && millis() - lastCaptureAttempt >= AUTO_CAPTURE_INTERVAL_MS) {
      runSlackCapture("timer");
    }
  }

  delay(2);
}
