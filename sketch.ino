#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// Konfigurasi Pin sesuai diagram.json
#define RELAY_PIN 14
#define BTN_PIN 12
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

constexpr unsigned long RECONNECT_INTERVAL_MS = 5000;
constexpr unsigned long TIMER_INTERVAL_MS = 1000;
constexpr unsigned long BUTTON_DEBOUNCE_MS = 50;
constexpr unsigned long NOTIFICATION_DURATION_MS = 3000;
constexpr long DEFAULT_MANUAL_TIME_SECONDS = 3600;

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// Konfigurasi WiFi & MQTT Wokwi
const char* ssid = "Wokwi-GUEST";
const char* password = "";
const char* mqtt_server = "mqtt-dashboard.com";

WiFiClient espClient;
PubSubClient client(espClient);

// Topik MQTT (Gunakan topik ini di HiveMQ Webclient)
const char* topic_control = "endika/billiard/table1/control";
const char* topic_status = "endika/billiard/table1/status";

// Variabel Sistem
long timeLeft = 0; // dalam detik
bool isActive = false;
unsigned long lastTick = 0;
unsigned long lastReconnectAttempt = 0;
bool lastBtnState = HIGH;
String statusMessage = "";
unsigned long statusMessageUntil = 0;

void setRelayState(bool enabled) {
  digitalWrite(RELAY_PIN, enabled ? HIGH : LOW);
}

void showStatusMessage(const String& message) {
  statusMessage = message;
  statusMessageUntil = millis() + NOTIFICATION_DURATION_MS;
}

bool isStatusMessageVisible() {
  return statusMessage.length() > 0 && millis() < statusMessageUntil;
}

long parseDurationFromMessage(const String& message, size_t prefixLength) {
  String value = message.substring(prefixLength);
  value.trim();
  return value.toInt();
}

String formatTime(long seconds) {
  if (seconds < 0) {
    seconds = 0;
  }

  int hours = seconds / 3600;
  int minutes = (seconds % 3600) / 60;
  int secs = seconds % 60;

  String formatted;
  if (hours < 10) formatted += "0";
  formatted += String(hours);
  formatted += ":";
  if (minutes < 10) formatted += "0";
  formatted += String(minutes);
  formatted += ":";
  if (secs < 10) formatted += "0";
  formatted += String(secs);

  return formatted;
}

void publishStatus(const String& payload) {
  if (client.connected()) {
    client.publish(topic_status, payload.c_str());
  }
}

void publishSessionState(const char* status) {
  String payload = "{\"status\":\"";
  payload += status;
  payload += "\",\"lamp\":\"";
  payload += (isActive ? "ON" : "OFF");
  payload += "\"}";
  publishStatus(payload);
}

void startSession(long durationSeconds, const char* status) {
  if (durationSeconds <= 0) {
    Serial.println("Durasi START tidak valid");
    return;
  }

  timeLeft = durationSeconds;
  isActive = true;
  lastTick = millis();
  setRelayState(true);
  showStatusMessage("SEWA DIMULAI");
  publishSessionState(status);
}

void stopSession(const char* status) {
  isActive = false;
  timeLeft = 0;
  lastTick = millis();
  setRelayState(false);
  showStatusMessage("SEWA DIHENTIKAN");
  publishSessionState(status);
}

void addTime(long additionalSeconds) {
  if (additionalSeconds <= 0) {
    Serial.println("Durasi ADD tidak valid");
    return;
  }

  timeLeft += additionalSeconds;
  if (timeLeft < 0) {
    timeLeft = 0;
  }

  if (!isActive) {
    isActive = true;
    setRelayState(true);
  }

  lastTick = millis();
  showStatusMessage("WAKTU DITAMBAH");

  String payload = "{\"status\":\"TIME_ADDED\",\"message\":\"WAKTU DITAMBAH\",\"time_left\":";
  payload += String(timeLeft);
  payload += "}";
  publishStatus(payload);
}

void setup_wifi() {
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Connected!");
}

// Fungsi yang dipanggil saat ada pesan MQTT masuk dari Webclient (Kasir)
void callback(char* topic, byte* payload, unsigned int length) {
  (void)topic;

  String message;
  for (int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  message.trim();
  Serial.println("Perintah Kasir Masuk: " + message);

  if (message.startsWith("START ")) {
    long durationSeconds = parseDurationFromMessage(message, 6);
    startSession(durationSeconds, "STARTED");
  }
  else if (message.startsWith("ADD ")) {
    long additionalSeconds = parseDurationFromMessage(message, 4);
    addTime(additionalSeconds);
  }
  else if (message == "STOP") {
    stopSession("STOPPED");
  }
}

// Fungsi reconnect MQTT yang tidak membekukan sistem
boolean reconnect() {
  // ClientID khusus untuk ESP32
  if (client.connect("ESP32_Billiard_T1_Endika")) {
    Serial.println("MQTT Terhubung");
    client.subscribe(topic_control); // Mulai mendengarkan perintah kasir
    return true;
  }
  return false;
}

void setup() {
  Serial.begin(115200);

  // Inisialisasi Pin
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BTN_PIN, INPUT_PULLUP);
  setRelayState(false); // Pastikan lampu mati di awal

  // Inisialisasi Layar OLED
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println(F("SSD1306 gagal diinisialisasi"));
    for (;;);
  }
  display.clearDisplay();
  display.setTextColor(WHITE);
  display.setTextSize(1);
  display.setCursor(0, 25);
  display.print("Connecting WiFi...");
  display.display();

  setup_wifi();

  // Port ESP32 tetap 1883 (TCP) meskipun Webclient pakai 8884 (WSS)
  client.setServer(mqtt_server, 1883);
  client.setCallback(callback);
}

void loop() {
  // 1. Logika Reconnect MQTT Non-Blocking
  if (!client.connected()) {
    unsigned long now = millis();
    if (now - lastReconnectAttempt > RECONNECT_INTERVAL_MS) {
      lastReconnectAttempt = now;
      if (reconnect()) {
        lastReconnectAttempt = 0;
      }
    }
  } else {
    client.loop(); // Proses antrean pesan MQTT
  }

  // 2. Logika Tombol Darurat/Manual di Meja (Debounced)
  bool currentBtnState = digitalRead(BTN_PIN);
  if (currentBtnState == LOW && lastBtnState == HIGH) {
    delay(BUTTON_DEBOUNCE_MS); // Mencegah bouncing
    if (digitalRead(BTN_PIN) == LOW) {
      if (isActive) {
        stopSession("STOPPED_MANUAL");
      } else {
        startSession(DEFAULT_MANUAL_TIME_SECONDS, "STARTED_MANUAL");
      }
    }
  }
  lastBtnState = currentBtnState;

  // 3. Logika Timer (Berjalan setiap 1000ms / 1 Detik)
  if (isActive && millis() - lastTick >= TIMER_INTERVAL_MS) {
    lastTick = millis();
    if (timeLeft > 0) {
      timeLeft--;
    }

    // Jika Waktu Habis
    if (timeLeft <= 0) {
      stopSession("TIME_UP");
    }
    // Publish update waktu ke kasir setiap 1 menit (60 detik)
    else if (timeLeft % 60 == 0) {
      String payload = "{\"time_left\":" + String(timeLeft) + "}";
      publishStatus(payload);
    }
  }

  // 4. Update Tampilan Layar OLED
  display.clearDisplay();
  display.setTextColor(WHITE);

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("MEJA 1 - STATUS:");

  display.setCursor(0, 20);
  if (isActive) {
    display.setTextSize(2);
    display.print(formatTime(timeLeft));

  } else {
    display.setTextSize(2);
    display.print("OPEN"); // Meja siap disewa
  }

  display.setTextSize(1);
  display.setCursor(0, 42);
  if (isStatusMessageVisible()) {
    display.print(statusMessage);
  } else if (isActive) {
    display.print("Timer sedang berjalan");
  } else {
    display.print("Meja siap disewa");
  }

  // Status Indikator di bagian bawah layar
  display.setTextSize(1);
  display.setCursor(0, 50);
  if (WiFi.status() == WL_CONNECTED && client.connected()) {
    display.print("Koneksi: ONLINE");
  } else {
    display.print("Koneksi: OFFLINE");
  }

  display.display();
}