#include <Arducam_Mega.h>

const int CS = 17;

Arducam_Mega camera(CS);

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println("Initializing camera...");

  if (camera.begin() != CAM_ERR_SUCCESS) {
    Serial.println("Camera initialization failed");

    while (true) {
      delay(1000);
    }
  }

  Serial.println("Camera initialized");
}

void loop() {
  Serial.println("Taking picture...");

  CamStatus result = camera.takePicture(
    CAM_IMAGE_MODE_QVGA,
    CAM_IMAGE_PIX_FMT_JPG
  );

  if (result != CAM_ERR_SUCCESS) {
    Serial.println("Capture failed");
    delay(5000);
    return;
  }

  uint32_t length = camera.getTotalLength();
  uint32_t received = 0;

  uint8_t buffer[200];

  uint8_t previous = 0;
  uint8_t firstBytes[16] = {0};

  int32_t soi = -1;
  int32_t eoi = -1;

  while (camera.getReceivedLength() > 0) {

    uint8_t request = min(
      (uint32_t)sizeof(buffer),
      camera.getReceivedLength()
    );

    uint8_t count = camera.readBuff(
      buffer,
      request
    );

    if (count == 0) {
      Serial.println("Read error");
      break;
    }

    for (int i = 0; i < count; i++) {

      uint8_t current = buffer[i];
      uint32_t position = received + i;

      if (position < sizeof(firstBytes)) {
        firstBytes[position] = current;
      }

      // JPEG開始マーカー
      if (position > 0 &&
          previous == 0xFF &&
          current == 0xD8 &&
          soi == -1) {

        soi = position - 1;
      }

      // JPEG終了マーカー
      if (soi >= 0 &&
          previous == 0xFF &&
          current == 0xD9) {

        eoi = position;
      }

      previous = current;
    }

    received += count;

    yield();
  }

  Serial.printf("FIFO size: %lu bytes\n",
                (unsigned long)length);

  Serial.printf("Received: %lu bytes\n",
                (unsigned long)received);

  Serial.print("First bytes: ");

  for (uint32_t i = 0;
       i < min(received, (uint32_t)16);
       i++) {

    Serial.printf("%02X ", firstBytes[i]);
  }

  Serial.println();

  Serial.printf("SOI position: %ld\n", (long)soi);
  Serial.printf("EOI position: %ld\n", (long)eoi);

  if (soi >= 0 &&
      eoi > soi + 2 &&
      received == length) {

    uint32_t jpegSize = eoi - soi + 1;

    Serial.printf("JPEG size: %lu bytes\n",
                  (unsigned long)jpegSize);

    Serial.printf("Trailing bytes: %lu\n",
                  (unsigned long)(received - eoi - 1));

    Serial.println("JPEG check: OK");

  } else {

    Serial.println("JPEG check: FAILED");
  }

  Serial.println("------------------------");

  delay(5000);
}