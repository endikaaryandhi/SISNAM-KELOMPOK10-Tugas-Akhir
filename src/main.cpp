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

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// Konfigurasi WiFi & MQTT Wokwi
const char* ssid = "Wokwi-GUEST";
const char* password = "";
const char* mqtt_server = "mqtt-dashboard.com"; // <-- Sudah diubah ke mqtt-dashboard.com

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
  String message;
  for (int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  Serial.println("Perintah Kasir Masuk: " + message);

  // Format pesan: START [detik] (Contoh: "START 7200" untuk 2 jam)
  if (message.startsWith("START")) {
    timeLeft = message.substring(6).toInt();
    isActive = true;
    digitalWrite(RELAY_PIN, HIGH); // Relay menyala, Lampu HIDUP
    client.publish(topic_status, "{\"status\":\"STARTED\", \"lamp\":\"ON\"}");
  }
  else if (message == "STOP") {
    isActive = false;
    timeLeft = 0;
    digitalWrite(RELAY_PIN, LOW); // Relay mati, Lampu MATI
    client.publish(topic_status, "{\"status\":\"STOPPED\", \"lamp\":\"OFF\"}");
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
  digitalWrite(RELAY_PIN, LOW); // Pastikan lampu mati di awal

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
    // Coba reconnect setiap 5 detik tanpa menghentikan timer (delay)
    if (now - lastReconnectAttempt > 5000) {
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
    delay(50); // Mencegah bouncing
    if (digitalRead(BTN_PIN) == LOW) {
      if (isActive) {
        isActive = false;
        timeLeft = 0;
        digitalWrite(RELAY_PIN, LOW);
        if (client.connected()) client.publish(topic_status, "{\"status\":\"STOPPED_MANUAL\", \"lamp\":\"OFF\"}");
      } else {
        isActive = true;
        timeLeft = 3600; // Jika tombol ditekan, aktif 1 jam (3600 detik)
        digitalWrite(RELAY_PIN, HIGH);
        if (client.connected()) client.publish(topic_status, "{\"status\":\"STARTED_MANUAL\", \"lamp\":\"ON\"}");
      }
    }
  }
  lastBtnState = currentBtnState;

  // 3. Logika Timer (Berjalan setiap 1000ms / 1 Detik)
  if (isActive && millis() - lastTick >= 1000) {
    lastTick = millis();
    timeLeft--;

    // Jika Waktu Habis
    if (timeLeft <= 0) {
      isActive = false;
      digitalWrite(RELAY_PIN, LOW);
      if (client.connected()) client.publish(topic_status, "{\"status\":\"TIME_UP\", \"lamp\":\"OFF\"}");
    }
    // Publish update waktu ke kasir setiap 1 menit (60 detik)
    else if (timeLeft % 60 == 0) {
      String payload = "{\"time_left\":" + String(timeLeft) + "}";
      if (client.connected()) client.publish(topic_status, payload.c_str());
    }
  }

  // 4. Update Tampilan Layar OLED
  display.clearDisplay();

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("MEJA 1 - STATUS:");

  display.setCursor(0, 20);
  if (isActive) {
    display.setTextSize(2);

    // Kalkulasi Jam, Menit, Detik
    int h = timeLeft / 3600;
    int m = (timeLeft % 3600) / 60;
    int s = timeLeft % 60;

    // Format teks agar rapi (Contoh: 01:05:09)
    if (h < 10) display.print("0");
    display.print(h);
    display.print(":");
    if (m < 10) display.print("0");
    display.print(m);
    display.print(":");
    if (s < 10) display.print("0");
    display.print(s);

  } else {
    display.setTextSize(2);
    display.print("OPEN"); // Meja siap disewa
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