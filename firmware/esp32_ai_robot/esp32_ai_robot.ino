#include <WiFi.h>
#include <HTTPClient.h>
#include <driver/i2s.h>

// ======================================================
// WIFI AND SERVER
// ======================================================
// Fill in your own Wi-Fi credentials before uploading.
const char* ssid = "YOUR_WIFI_NAME";
const char* password = "YOUR_WIFI_PASSWORD";

// Use the current IPv4 address of the PC running Flask.
const char* askUrl = "http://192.168.1.100:5000/ask";
const char* answerUrl = "http://192.168.1.100:5000/answer.wav";

// ======================================================
// INMP441 MICROPHONE
// Wiring: SCK=GPIO14, WS=GPIO15, SD=GPIO32, L/R=GND
// Diagnostic showed Slot A active and Slot B zero.
// Read both slots and copy Slot A (every other 32-bit word).
// ======================================================
#define MIC_WS   15
#define MIC_SD   32
#define MIC_SCK  14
#define I2S_MIC_PORT I2S_NUM_0
#define SAMPLE_RATE 16000

// ======================================================
// MAX98357A SPEAKER
// ======================================================
#define SPK_BCLK 26
#define SPK_LRC  25
#define SPK_DIN  22
#define I2S_SPK_PORT I2S_NUM_1

// ======================================================
// BUTTON
// ======================================================
#define BUTTON_PIN 4

// ======================================================
// L298N MOTOR DRIVER
// ======================================================
#define IN1 27
#define IN2 18
#define ENA 33
#define IN3 19
#define IN4 21
#define ENB 13

// ======================================================
// RECORDING
// Keep at 3 seconds while verifying microphone capture.
// 5-second buffers failed allocation on the current board.
// ======================================================
#define RECORD_SECONDS 3
#define NUM_SAMPLES (SAMPLE_RATE * RECORD_SECONDS)
#define WAV_HEADER_SIZE 44
#define AUDIO_DATA_SIZE (NUM_SAMPLES * 2)  // 16-bit mono PCM
#define TOTAL_BUFFER_SIZE (WAV_HEADER_SIZE + AUDIO_DATA_SIZE)

uint8_t* audioBuffer = nullptr;
bool micReady = false;
bool speakerReady = false;

// ======================================================
// TURN CALIBRATION
// Tune on your real floor. This value is a starting point.
// ======================================================
#define TURN_90_MS 500

// ======================================================
// ROBOT FUNCTIONS
// ======================================================
void stopRobot() {
  digitalWrite(IN1, LOW);
  digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW);
  digitalWrite(IN4, LOW);
  // Preserve your existing L298N enable wiring.
  digitalWrite(ENA, HIGH);
  digitalWrite(ENB, HIGH);
  Serial.println("ROBOT: STOP");
}

void moveForward() {
  digitalWrite(ENA, HIGH);
  digitalWrite(ENB, HIGH);
  digitalWrite(IN1, HIGH);
  digitalWrite(IN2, LOW);
  digitalWrite(IN3, HIGH);
  digitalWrite(IN4, LOW);
  Serial.println("ROBOT: FORWARD");
}

void moveBackward() {
  digitalWrite(ENA, HIGH);
  digitalWrite(ENB, HIGH);
  digitalWrite(IN1, LOW);
  digitalWrite(IN2, HIGH);
  digitalWrite(IN3, LOW);
  digitalWrite(IN4, HIGH);
  Serial.println("ROBOT: BACKWARD");
}

void turnLeft() {
  digitalWrite(ENA, HIGH);
  digitalWrite(ENB, HIGH);
  digitalWrite(IN1, LOW);
  digitalWrite(IN2, HIGH);
  digitalWrite(IN3, HIGH);
  digitalWrite(IN4, LOW);
  Serial.println("ROBOT: LEFT");
}

void turnRight() {
  digitalWrite(ENA, HIGH);
  digitalWrite(ENB, HIGH);
  digitalWrite(IN1, HIGH);
  digitalWrite(IN2, LOW);
  digitalWrite(IN3, LOW);
  digitalWrite(IN4, HIGH);
  Serial.println("ROBOT: RIGHT");
}

void executeRobotCommand(String action, int durationMs) {
  action.trim();
  action.toUpperCase();

  Serial.print("Robot command received: ");
  Serial.println(action);

  if (action == "FORWARD") {
    moveForward();
    if (durationMs > 0) {
      delay(durationMs);
      stopRobot();
    }
  } else if (action == "BACKWARD") {
    moveBackward();
    if (durationMs > 0) {
      delay(durationMs);
      stopRobot();
    }
  } else if (action == "LEFT") {
    turnLeft();
    delay(TURN_90_MS);
    stopRobot();
    Serial.println("LEFT turn complete");
  } else if (action == "RIGHT") {
    turnRight();
    delay(TURN_90_MS);
    stopRobot();
    Serial.println("RIGHT turn complete");
  } else if (action == "STOP" || action == "NONE") {
    stopRobot();
    if (action == "NONE") Serial.println("No movement command");
  } else {
    stopRobot();
    Serial.println("Unknown action; robot stopped");
  }
}

// ======================================================
// I2S MICROPHONE SETUP
// IMPORTANT: use RIGHT_LEFT and select Slot A in recordAudio,
// based on the microphone diagnostic output you shared.
// ======================================================
bool setupI2SMic() {
  i2s_config_t config = {};
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  config.sample_rate = SAMPLE_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 4;
  config.dma_buf_len = 512;
  config.use_apll = false;
  config.tx_desc_auto_clear = false;
  config.fixed_mclk = 0;

  i2s_pin_config_t pins = {};
  pins.bck_io_num = MIC_SCK;
  pins.ws_io_num = MIC_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = MIC_SD;

  esp_err_t err = i2s_driver_install(I2S_MIC_PORT, &config, 0, nullptr);
  if (err != ESP_OK) {
    Serial.printf("Mic I2S install failed: %d\n", (int)err);
    return false;
  }

  err = i2s_set_pin(I2S_MIC_PORT, &pins);
  if (err != ESP_OK) {
    Serial.printf("Mic I2S pin setup failed: %d\n", (int)err);
    i2s_driver_uninstall(I2S_MIC_PORT);
    return false;
  }

  i2s_zero_dma_buffer(I2S_MIC_PORT);
  Serial.println("INMP441 I2S ready (stereo slots; capturing Slot A)");
  return true;
}

// ======================================================
// I2S SPEAKER SETUP
// ======================================================
bool setupI2SSpeaker() {
  i2s_config_t config = {};
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = SAMPLE_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 8;
  config.dma_buf_len = 256;
  config.use_apll = false;
  config.tx_desc_auto_clear = true;
  config.fixed_mclk = 0;

  i2s_pin_config_t pins = {};
  pins.bck_io_num = SPK_BCLK;
  pins.ws_io_num = SPK_LRC;
  pins.data_out_num = SPK_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  esp_err_t err = i2s_driver_install(I2S_SPK_PORT, &config, 0, nullptr);
  if (err != ESP_OK) {
    Serial.printf("Speaker I2S install failed: %d\n", (int)err);
    return false;
  }

  err = i2s_set_pin(I2S_SPK_PORT, &pins);
  if (err != ESP_OK) {
    Serial.printf("Speaker I2S pin setup failed: %d\n", (int)err);
    i2s_driver_uninstall(I2S_SPK_PORT);
    return false;
  }

  i2s_zero_dma_buffer(I2S_SPK_PORT);
  Serial.println("MAX98357A I2S ready");
  return true;
}

// ======================================================
// WAV HEADER
// ======================================================
void writeWavHeader(uint8_t* header, uint32_t dataSize) {
  uint32_t chunkSize = 36 + dataSize;
  uint32_t rate = SAMPLE_RATE;
  uint32_t byteRate = rate * 2;
  uint16_t blockAlign = 2;
  uint16_t bitsPerSample = 16;
  uint32_t subchunk1Size = 16;
  uint16_t audioFormat = 1;
  uint16_t channels = 1;

  memcpy(header, "RIFF", 4);
  memcpy(header + 4, &chunkSize, 4);
  memcpy(header + 8, "WAVE", 4);
  memcpy(header + 12, "fmt ", 4);
  memcpy(header + 16, &subchunk1Size, 4);
  memcpy(header + 20, &audioFormat, 2);
  memcpy(header + 22, &channels, 2);
  memcpy(header + 24, &rate, 4);
  memcpy(header + 28, &byteRate, 4);
  memcpy(header + 32, &blockAlign, 2);
  memcpy(header + 34, &bitsPerSample, 2);
  memcpy(header + 36, "data", 4);
  memcpy(header + 40, &dataSize, 4);
}

// ======================================================
// RECORD AUDIO
// Read stereo slots, use Slot A (i=0,2,4...) because your
// diagnostic reported Slot A signal and Slot B zero.
// Convert the 32-bit I2S slot to signed 16-bit PCM via >>16.
// ======================================================
bool recordAudio() {
  if (!audioBuffer || !micReady) {
    Serial.println("ERROR: audio buffer or microphone not ready");
    return false;
  }

  // Discard one block to reduce stale buffered samples before recording.
  int32_t discard[512];
  size_t discarded = 0;
  i2s_read(I2S_MIC_PORT, discard, sizeof(discard), &discarded, 0);

  Serial.println("Recording... speak now!");
  writeWavHeader(audioBuffer, AUDIO_DATA_SIZE);

  int32_t i2sBuffer[512];
  size_t bytesRead = 0;
  int samplesRecorded = 0;
  uint8_t* dst = audioBuffer + WAV_HEADER_SIZE;

  int16_t minSample = 32767;
  int16_t maxSample = -32768;
  uint64_t sumSquares = 0;

  while (samplesRecorded < NUM_SAMPLES) {
    esp_err_t err = i2s_read(
      I2S_MIC_PORT, i2sBuffer, sizeof(i2sBuffer), &bytesRead, portMAX_DELAY
    );

    if (err != ESP_OK || bytesRead == 0) {
      Serial.printf("Microphone read failed: %d\n", (int)err);
      return false;
    }

    int count32 = bytesRead / sizeof(int32_t);

    // Stereo slot samples alternate; take the active Slot A only.
    for (int i = 0; i + 1 < count32 && samplesRecorded < NUM_SAMPLES; i += 2) {
      int16_t sample = (int16_t)(i2sBuffer[i] >> 16);

      dst[samplesRecorded * 2] = (uint8_t)(sample & 0xFF);
      dst[samplesRecorded * 2 + 1] = (uint8_t)(((uint16_t)sample >> 8) & 0xFF);

      if (sample < minSample) minSample = sample;
      if (sample > maxSample) maxSample = sample;
      sumSquares += (int64_t)sample * sample;
      samplesRecorded++;
    }
  }

  double rms = samplesRecorded
    ? sqrt((double)sumSquares / samplesRecorded)
    : 0.0;

  Serial.println("Recording finished.");
  Serial.printf("Recorded samples: %d\n", samplesRecorded);
  Serial.printf("PCM min=%d max=%d RMS=%.1f\n", minSample, maxSample, rms);
  Serial.printf("WAV bytes: %u\n", (unsigned)TOTAL_BUFFER_SIZE);
  return true;
}

// ======================================================
// SMALL JSON FIELD HELPERS (no extra JSON library needed)
// ======================================================
String getJsonStringField(const String& objectText, const char* fieldName) {
  String key = String("\"") + fieldName + "\"";
  int p = objectText.indexOf(key);
  if (p < 0) return "";

  p = objectText.indexOf(':', p + key.length());
  if (p < 0) return "";
  p++;
  while (p < (int)objectText.length() && isspace((unsigned char)objectText[p])) p++;
  if (p >= (int)objectText.length() || objectText[p] != '"') return "";

  int start = p + 1;
  int end = objectText.indexOf('"', start);
  if (end < 0) return "";
  return objectText.substring(start, end);
}

int getJsonIntOrNull(const String& objectText, const char* fieldName) {
  String key = String("\"") + fieldName + "\"";
  int p = objectText.indexOf(key);
  if (p < 0) return 0;

  p = objectText.indexOf(':', p + key.length());
  if (p < 0) return 0;
  p++;
  while (p < (int)objectText.length() && isspace((unsigned char)objectText[p])) p++;

  if (objectText.substring(p, p + 4) == "null") return 0;

  int endComma = objectText.indexOf(',', p);
  int endBrace = objectText.indexOf('}', p);
  int end = -1;
  if (endComma < 0) end = endBrace;
  else if (endBrace < 0) end = endComma;
  else end = min(endComma, endBrace);
  if (end < 0) end = objectText.length();

  String value = objectText.substring(p, end);
  value.trim();
  return value.toInt();
}

void executeCommandsFromJson(const String& response) {
  int keyPos = response.indexOf("\"commands\"");
  if (keyPos < 0) {
    Serial.println("No commands field in server JSON");
    stopRobot();
    return;
  }

  int arrayStart = response.indexOf('[', keyPos);
  int arrayEnd = response.indexOf(']', arrayStart);
  if (arrayStart < 0 || arrayEnd < 0) {
    Serial.println("Invalid commands array");
    stopRobot();
    return;
  }

  int cursor = arrayStart + 1;
  bool foundCommand = false;

  while (true) {
    int actionPos = response.indexOf("\"action\"", cursor);
    if (actionPos < 0 || actionPos >= arrayEnd) break;

    int objectStart = response.lastIndexOf('{', actionPos);
    int objectEnd = response.indexOf('}', actionPos);
    if (objectStart < 0 || objectEnd < 0 || objectEnd > arrayEnd) break;

    String commandObject = response.substring(objectStart, objectEnd + 1);
    String action = getJsonStringField(commandObject, "action");
    int durationMs = getJsonIntOrNull(commandObject, "duration_ms");

    if (action.length() > 0) {
      foundCommand = true;
      Serial.print("ACTION = ");
      Serial.println(action);
      Serial.print("DURATION = ");
      Serial.println(durationMs);
      executeRobotCommand(action, durationMs);
    }

    cursor = objectEnd + 1;
  }

  if (!foundCommand) {
    Serial.println("No movement command");
    stopRobot();
  }
}

// ======================================================
// SEND AUDIO TO SERVER AND PROCESS JSON
// ======================================================
bool sendAudioToServer() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi disconnected; cannot send audio");
    return false;
  }

  Serial.println("Sending audio to server...");

  HTTPClient http;
  http.setTimeout(90000);
  if (!http.begin(askUrl)) {
    Serial.println("Could not open server URL");
    return false;
  }

  http.addHeader("Content-Type", "audio/wav");
  int code = http.POST(audioBuffer, TOTAL_BUFFER_SIZE);

  Serial.print("HTTP response code: ");
  Serial.println(code);

  if (code != HTTP_CODE_OK) {
    if (code > 0) Serial.println(http.getString());
    http.end();
    return false;
  }

  String response = http.getString();
  http.end();

  Serial.println("Server JSON:");
  Serial.println(response);

  // The server returns commands as an array; parse every command,
  // including JSON containing spaces after colons.
  executeCommandsFromJson(response);
  return true;
}

// ======================================================
// PLAY ANSWER WAV
// Assumes server provides 16-kHz mono signed 16-bit PCM WAV with
// a standard 44-byte header (as created by the Python server).
// ======================================================
bool playAnswer() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi disconnected; cannot fetch answer.wav");
    return false;
  }

  Serial.println("Fetching answer.wav...");
  HTTPClient http;
  http.setTimeout(30000);

  if (!http.begin(answerUrl)) {
    Serial.println("Could not open answer URL");
    return false;
  }

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("Failed to fetch answer.wav, HTTP code: %d\n", code);
    http.end();
    return false;
  }

  int contentLength = http.getSize();
  Serial.printf("WAV HTTP size: %d bytes\n", contentLength);

  WiFiClient* stream = http.getStreamPtr();
  if (!stream) {
    Serial.println("No HTTP stream available");
    http.end();
    return false;
  }

  uint8_t header[WAV_HEADER_SIZE];
  size_t headerBytesRead = stream->readBytes(header, sizeof(header));
  if (headerBytesRead != sizeof(header) ||
      memcmp(header, "RIFF", 4) != 0 ||
      memcmp(header + 8, "WAVE", 4) != 0) {
    Serial.println("Invalid WAV header");
    http.end();
    return false;
  }

  if (speakerReady) {
    i2s_zero_dma_buffer(I2S_SPK_PORT);
  }

  uint8_t buffer[1024];
  size_t totalAudioBytes = 0;
  int64_t remaining = (contentLength >= (int)WAV_HEADER_SIZE)
    ? (int64_t)contentLength - WAV_HEADER_SIZE
    : -1;
  unsigned long lastDataMs = millis();

  while (true) {
    if (remaining == 0) break;

    int available = stream->available();
    if (available > 0) {
      size_t requestBytes = min((size_t)available, sizeof(buffer));
      if (remaining > 0 && requestBytes > (size_t)remaining) {
        requestBytes = (size_t)remaining;
      }

      size_t readCount = stream->readBytes(buffer, requestBytes);
      if (readCount == 0) {
        if (remaining < 0 && !http.connected()) break;
        if (millis() - lastDataMs > 5000) break;
        delay(1);
        continue;
      }

      // Keep PCM data aligned to 16-bit samples.
      if ((readCount & 1U) != 0U) {
        Serial.println("Warning: odd PCM read size; dropping final byte");
        readCount--;
      }

      size_t offset = 0;
      while (offset < readCount) {
        size_t written = 0;
        esp_err_t err = i2s_write(
          I2S_SPK_PORT,
          buffer + offset,
          readCount - offset,
          &written,
          portMAX_DELAY
        );

        if (err != ESP_OK || written == 0) {
          Serial.printf("I2S speaker write failed: %d\n", (int)err);
          http.end();
          return false;
        }
        offset += written;
      }

      totalAudioBytes += readCount;
      if (remaining > 0) remaining -= readCount;
      lastDataMs = millis();
    } else {
      if (remaining < 0 && !http.connected()) break;
      if (millis() - lastDataMs > 5000) {
        Serial.println("Audio stream timed out");
        break;
      }
      delay(2);
    }
  }

  // Older Arduino-ESP32 I2S drivers do not define i2s_wait_tx_done().
  // Allow the final queued DMA audio samples to finish playing.
  // Speaker config: 8 DMA buffers x 256 frames at 16 kHz = about 128 ms.
  delay(200);
  i2s_zero_dma_buffer(I2S_SPK_PORT);
  http.end();

  Serial.printf("PCM bytes sent to I2S: %u\n", (unsigned)totalAudioBytes);
  if (remaining > 0) {
    Serial.printf("Playback incomplete; %u PCM bytes remain\n", (unsigned)remaining);
    return false;
  }

  Serial.println("Answer playback finished");
  return totalAudioBytes > 0;
}

// ======================================================
// SETUP
// ======================================================
void setup() {
  Serial.begin(115200);
  delay(1000);

  pinMode(BUTTON_PIN, INPUT_PULLUP);

  pinMode(IN1, OUTPUT);
  pinMode(IN2, OUTPUT);
  pinMode(ENA, OUTPUT);
  pinMode(IN3, OUTPUT);
  pinMode(IN4, OUTPUT);
  pinMode(ENB, OUTPUT);
  stopRobot();

  Serial.println("Checking audio buffer memory...");
  Serial.printf("Free heap before allocation: %u bytes\n", ESP.getFreeHeap());
  Serial.printf("Largest free block: %u bytes\n", ESP.getMaxAllocHeap());
  Serial.printf("Required buffer: %u bytes\n", (unsigned)TOTAL_BUFFER_SIZE);

  // Allocate before Wi-Fi to reduce heap fragmentation.
  audioBuffer = (uint8_t*)malloc(TOTAL_BUFFER_SIZE);
  if (audioBuffer == nullptr) {
    Serial.println("FATAL: audio buffer allocation failed; stopping startup.");
    Serial.println("This version uses a 3-second buffer (96044 bytes).");
    while (true) delay(1000);
  }
  Serial.println("Audio buffer allocated successfully.");

  Serial.print("Connecting to WiFi");
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 30000) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi connection timed out. Check credentials.");
    while (true) delay(1000);
  }

  Serial.print("Connected! IP: ");
  Serial.println(WiFi.localIP());

  micReady = setupI2SMic();
  if (!micReady) {
    Serial.println("FATAL: microphone I2S setup failed.");
    while (true) delay(1000);
  }

  Serial.println();
  Serial.println("================================");
  Serial.println("AI ROBOT READY");
  Serial.println("================================");
  Serial.println("Press the button, wait for Recording... speak now!, then speak.");
}

// ======================================================
// MAIN LOOP
// ======================================================
void loop() {
  if (digitalRead(BUTTON_PIN) == LOW) {
    delay(50);

    if (digitalRead(BUTTON_PIN) == LOW) {
      if (recordAudio()) {
        bool success = sendAudioToServer();

        if (success) {
          // Replace microphone I2S with speaker I2S only during playback.
          i2s_driver_uninstall(I2S_MIC_PORT);
          micReady = false;

          speakerReady = setupI2SSpeaker();
          if (speakerReady) {
            playAnswer();
            i2s_driver_uninstall(I2S_SPK_PORT);
            speakerReady = false;
          }

          micReady = setupI2SMic();
          if (!micReady) {
            Serial.println("WARNING: could not restore microphone I2S.");
          }
        } else {
          Serial.println("Server request failed; microphone remains active.");
          stopRobot();
        }
      }

      while (digitalRead(BUTTON_PIN) == LOW) {
        delay(10);
      }

      Serial.println("Ready for next question.");
    }
  }
  delay(5);
}
