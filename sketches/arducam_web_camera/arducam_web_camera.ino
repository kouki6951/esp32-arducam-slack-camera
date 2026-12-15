
#include <WiFi.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <Arducam_Mega.h>
#include "secrets.h"

// Wi-Fi credentials are loaded from secrets.h.
// LittleFSの初回フォーマット許可
const bool FORMAT_IF_FAILED = true;

// カメラ設定
const int CS = 17;
const char* PHOTO_PATH = "/arducam_capture.bin";

Arducam_Mega camera(CS);
WebServer server(80);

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

// 写真を撮影して一時保存する
bool captureToFile(
  CAM_IMAGE_MODE resolution,
  uint32_t &jpegOffset,
  uint32_t &jpegLength
) {
  Serial.println("Taking picture...");

  CamStatus result = camera.takePicture(
    resolution,
    CAM_IMAGE_PIX_FMT_JPG
  );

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
    "w"
  );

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
      (uint32_t)camera.getReceivedLength()
    );

    uint8_t count = camera.readBuff(
      buffer,
      request
    );

    if (count == 0) {
      readSuccess = false;
      break;
    }

    for (int i = 0; i < count; i++) {
      uint8_t current = buffer[i];
      uint32_t position = received + i;

      // JPEG開始マーカー FF D8
      if (position > 0 &&
          previous == 0xFF &&
          current == 0xD8 &&
          soi == -1) {
        soi = position - 1;
      }

      // JPEG終了マーカー FF D9
      if (soi >= 0 &&
          previous == 0xFF &&
          current == 0xD9) {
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

  if (!readSuccess ||
      received != total ||
      soi < 0 ||
      eoi <= soi + 2) {

    LittleFS.remove(PHOTO_PATH);

    Serial.println("JPEG check: FAILED");
    return false;
  }

  jpegOffset = soi;
  jpegLength = eoi - soi + 1;

  Serial.println("JPEG check: OK");

  Serial.printf(
    "FIFO size: %lu bytes\n",
    (unsigned long)total
  );

  Serial.printf(
    "JPEG size: %lu bytes\n",
    (unsigned long)jpegLength
  );

  Serial.printf(
    "Trailing bytes: %lu\n",
    (unsigned long)(received - eoi - 1)
  );

  return true;
}

// GET /
void handleRoot() {
  server.send(
    200,
    "text/html; charset=UTF-8",
    HTML
  );
}

// GET /capture
void handleCapture() {
  uint32_t offset = 0;
  uint32_t length = 0;

  if (!captureToFile(
        getResolution(),
        offset,
        length
      )) {

    server.send(
      500,
      "text/plain",
      "Capture failed"
    );

    return;
  }

  File file = LittleFS.open(
    PHOTO_PATH,
    "r"
  );

  if (!file || !file.seek(offset)) {
    if (file) file.close();

    server.send(
      500,
      "text/plain",
      "File read failed"
    );

    return;
  }

  server.sendHeader(
    "Cache-Control",
    "no-store"
  );

  server.setContentLength(length);

  server.send(
    200,
    "image/jpeg",
    ""
  );

  auto client = server.client();

  uint8_t buffer[1024];

  uint32_t remaining = length;

  while (remaining > 0 &&
         client.connected()) {

    size_t request = min(
      (uint32_t)sizeof(buffer),
      remaining
    );

    size_t count = file.read(
      buffer,
      request
    );

    if (count == 0) {
      break;
    }

    size_t written = client.write(
      buffer,
      count
    );

    if (written != count) {
      break;
    }

    remaining -= count;

    yield();
  }

  file.close();

  if (remaining == 0) {
    Serial.println(
      "Image sent successfully"
    );
  } else {
    Serial.println(
      "Image transfer interrupted"
    );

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

  json += "}";

  server.send(
    200,
    "application/json",
    json
  );
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // カメラの初期化
  Serial.println("Initializing camera...");

  if (camera.begin() != CAM_ERR_SUCCESS) {
    Serial.println(
      "Camera initialization failed"
    );

    while (true) {
      delay(1000);
    }
  }

  Serial.println("Camera initialized");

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
      Serial.println("\nWi-Fi timeout");
      return;
    }
  }

  Serial.println();
  Serial.println("Wi-Fi connected");

  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());

  // ルーティング
  server.on("/", HTTP_GET, handleRoot);

  server.on(
    "/capture",
    HTTP_GET,
    handleCapture
  );

  server.on(
    "/status",
    HTTP_GET,
    handleStatus
  );

  server.begin();

  Serial.println("Web server started");

  Serial.print("Open: http://");
  Serial.println(WiFi.localIP());
}

void loop() {
  server.handleClient();
  delay(2);
}
