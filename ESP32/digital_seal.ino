#include <WiFi.h>
#include <PubSubClient.h>

// ===== WIFI =====
const char* ssid     = "putya";
const char* password = "bentardeh";

// ===== MQTT =====
const char* mqtt_server  = "broker.hivemq.com";
const char* topic_status = "ta/putya/digital-seal/status";
const char* topic_flow   = "ta/putya/digital-seal/flow";
const char* topic_volume = "ta/putya/digital-seal/volume";
const char* topic_peak   = "ta/putya/digital-seal/peak";
const char* topic_pulse  = "ta/putya/digital-seal/pulse";

// ===== PIN =====
#define SENSOR_PIN 25
#define BUZZER_PIN 5
#define FLOW_PIN   18

// ===== FLOW METER =====
volatile int pulseCount              = 0;
volatile unsigned long lastPulseTime = 0;

void IRAM_ATTR pulseCounter() {
  unsigned long now = micros();
  if (now - lastPulseTime > 5000) {
    pulseCount++;
    lastPulseTime = now;
  }
}

#define SAMPLE_SIZE 5
float pulseSamples[SAMPLE_SIZE] = {0};
int   sampleIndex                = 0;

float getRollingAverage() {
  float sum = 0;
  for (int i = 0; i < SAMPLE_SIZE; i++) sum += pulseSamples[i];
  return sum / SAMPLE_SIZE;
}

WiFiClient espClient;
PubSubClient client(espClient);

// ===== TIMING =====
unsigned long lastSensorTime    = 0;
unsigned long lastFlowTime      = 0;
unsigned long lastReconnectTime = 0;
unsigned long lastDisplayTime   = 0;
unsigned long startTime         = 0;

// ===== SEAL STATE =====
int           tamperCount        = 0;
bool          lastSensorState    = false;
unsigned long lastAlarmMillis    = 0;
bool          alarmEverTriggered = false;

// ===== FLOW STATE =====
float currentFlowLmin    = 0.0;
float peakFlowLmin       = 0.0;
float totalVolumeLiter   = 0.0;
unsigned long volumeTimestamp = 0;
unsigned long totalPulseDebug = 0;

#define PULSE_PER_LITER 398.0

// ===== AUTO RESET STATE =====
bool          flowEverStarted  = false;   // apakah sudah pernah ada aliran
unsigned long zeroFlowSince    = 0;       // kapan flow mulai jadi 0
bool          waitingForReset  = false;   // sedang menunggu konfirmasi reset
#define ZERO_FLOW_TIMEOUT 3000            // 3 detik flow=0 → reset

// ===== SESI PENGISIAN =====
int sesiKe = 1;  // counter sesi pengisian

// ===== VOLUME LOG =====
#define MAX_LOG 60

struct VolumeLog {
  unsigned long timestamp;
  float         volume;
  float         flowRate;
};

VolumeLog volumeHistory[MAX_LOG];
int       logCount = 0;
bool      logFull  = false;

void addVolumeLog(unsigned long tSec, float vol, float flow) {
  if (logCount < MAX_LOG) {
    volumeHistory[logCount].timestamp = tSec;
    volumeHistory[logCount].volume    = vol;
    volumeHistory[logCount].flowRate  = flow;
    logCount++;
  } else {
    logFull = true;
    for (int i = 0; i < MAX_LOG - 1; i++) {
      volumeHistory[i] = volumeHistory[i + 1];
    }
    volumeHistory[MAX_LOG - 1].timestamp = tSec;
    volumeHistory[MAX_LOG - 1].volume    = vol;
    volumeHistory[MAX_LOG - 1].flowRate  = flow;
  }
}

// ===== PRINT VOLUME LOG =====
void printVolumeLog() {
  int total = logFull ? MAX_LOG : logCount;
  Serial.println("=== VOLUME HISTORY LOG ===");
  Serial.println("  t(s)  | Volume (L) | Flow (L/min)");
  Serial.println("--------|------------|-------------");
  for (int i = 0; i < total; i++) {
    char line[50];
    snprintf(line, sizeof(line), "  %4lus  |   %7.3f  |   %6.2f",
             volumeHistory[i].timestamp,
             volumeHistory[i].volume,
             volumeHistory[i].flowRate);
    Serial.println(line);
  }
  if (logFull) {
    Serial.println("(log penuh, hanya 60 entri terakhir ditampilkan)");
  }
  Serial.println("==========================");
  Serial.println();
}

// ===== RESET DATA VOLUME =====
void resetVolume() {
  Serial.println("================================================");
  Serial.print(">>> SESI ");
  Serial.print(sesiKe);
  Serial.println(" SELESAI — Data volume direset untuk sesi berikutnya <<<");
  Serial.print(">>> Final Volume  : ");
  Serial.print(totalVolumeLiter, 3);
  Serial.println(" L");
  Serial.print(">>> Final Pulses  : ");
  Serial.println(totalPulseDebug);
  Serial.print(">>> Peak Flow     : ");
  Serial.print(peakFlowLmin, 2);
  Serial.println(" L/min");
  Serial.println("================================================");
  Serial.println();

  sesiKe++;
  totalVolumeLiter  = 0.0;
  totalPulseDebug   = 0;
  peakFlowLmin      = 0.0;
  volumeTimestamp   = 0;
  logCount          = 0;
  logFull           = false;
  flowEverStarted   = false;
  waitingForReset   = false;
  zeroFlowSince     = 0;
  memset(pulseSamples, 0, sizeof(pulseSamples));
}

// ===== CONNECT WIFI =====
void setup_wifi() {
  delay(10);
  Serial.println("Connecting to WiFi...");
  WiFi.begin(ssid, password);
  int retries = 0;
  while (WiFi.status() != WL_CONNECTED && retries < 20) {
    delay(500);
    Serial.print(".");
    retries++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nWiFi GAGAL, lanjut tanpa WiFi...");
  }
}

// ===== CONNECT MQTT =====
void reconnect() {
  if (client.connected()) {

  client.publish(
    topic_flow,
    String(currentFlowLmin, 2).c_str()
  );

  client.publish(
    topic_volume,
    String(totalVolumeLiter, 3).c_str()
  );

  client.publish(
  topic_peak,
  String(peakFlowLmin, 2).c_str()
);

client.publish(
  topic_pulse,
  String(totalPulseDebug).c_str()
);

}
  // if (client.connected()) return;
  // unsigned long now = millis();
  // if (now - lastReconnectTime < 5000) return;
  // lastReconnectTime = now;
  // Serial.print("Connecting MQTT...");
  // if (client.connect("ESP32Client_putya")) {
  //   Serial.println("connected");
  // } else {
  //   Serial.print("failed, rc=");
  //   Serial.println(client.state());
  // }
}

// ===== FORMAT LAST ALARM =====
String formatLastAlarm() {
  if (!alarmEverTriggered) return "Belum pernah";
  unsigned long elapsed = (millis() - lastAlarmMillis) / 1000;
  char buf[20];
  snprintf(buf, sizeof(buf), "%lu detik", elapsed);
  return String(buf);
}

// ===== DISPLAY STATUS =====
void printStatus() {
  bool sealBahaya = lastSensorState;

  Serial.println("=========================");

  // --- SEAL ---
  Serial.print("[SEAL] Status         : ");
  Serial.println(sealBahaya ? "BAHAYA" : "AMAN");

  Serial.print("[SEAL] Tamper Count   : ");
  Serial.print(tamperCount);
  Serial.println("x");

  Serial.print("[SEAL] Last alarm     : ");
  Serial.println(formatLastAlarm());

  Serial.println("-------------------------");

  // --- FLOW ---
  Serial.print("[FLOW] Sesi           : ");
  Serial.print(sesiKe);
  Serial.println("x");

  Serial.print("[FLOW] Flow Rate      : ");
  Serial.print(currentFlowLmin, 2);
  Serial.println(" L/min");

  Serial.print("[FLOW] Flow Rate      : ");
  Serial.print(currentFlowLmin * 60.0, 1);
  Serial.println(" L/hour");

  Serial.print("[FLOW] Peak Flow      : ");
  Serial.print(peakFlowLmin, 2);
  Serial.println(" L/min");

  Serial.print("[FLOW] Total Volume   : ");
  Serial.print(totalVolumeLiter, 3);
  Serial.print(" L (at t=");
  Serial.print(volumeTimestamp);
  Serial.println("s)");

  // --- LEAK ---
  String leakStatus = (currentFlowLmin > 0.05 && !sealBahaya) ? "BOCOR" : "OK";
  Serial.print("[LEAK] Status         : ");
  Serial.println(leakStatus);

  // --- DEBUG ---
  Serial.println("-------------------------");
  Serial.print("[DBG]  Total Pulses   : ");
  Serial.println(totalPulseDebug);

  if (waitingForReset) {
    Serial.println("[DBG]  Auto reset dalam 3 detik...");
  }

  Serial.println("=========================");
  Serial.println();
}

// ===== SETUP =====
void setup() {
  Serial.begin(115200);
  delay(1000);
  startTime = millis();
  Serial.println("=== SYSTEM START ===");

  pinMode(SENSOR_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  Serial.println("[OK] Sensor & Buzzer ready");

  pinMode(FLOW_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(FLOW_PIN), pulseCounter, FALLING);
  Serial.println("[OK] Flow meter interrupt ready");

  setup_wifi();
  client.setServer(mqtt_server, 1883);
}

// ===== LOOP =====
void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    reconnect();
    client.loop();
  }

  unsigned long now = millis();

  // ===== SENSOR & BUZZER (setiap 500ms) =====
  if (now - lastSensorTime >= 500) {
    lastSensorTime = now;

    int  rawState = digitalRead(SENSOR_PIN);
    bool isBahaya = (rawState == HIGH);

    if (isBahaya && !lastSensorState) {
      tamperCount++;
      lastAlarmMillis    = now;
      alarmEverTriggered = true;
    }

    lastSensorState = isBahaya;
    digitalWrite(BUZZER_PIN, isBahaya ? HIGH : LOW);

    String status = isBahaya ? "BAHAYA" : "AMAN";
    if (client.connected()) client.publish(topic_status, status.c_str());
  }

  // ===== FLOW METER (setiap 1000ms) =====
  if (now - lastFlowTime >= 1000) {
    unsigned long elapsed = now - lastFlowTime;
    lastFlowTime          = now;

    noInterrupts();
    int pulses = pulseCount;
    pulseCount = 0;
    interrupts();

    totalPulseDebug += pulses;

    float pulsesPerSecond = pulses / (elapsed / 1000.0);

    pulseSamples[sampleIndex] = pulsesPerSecond;
    sampleIndex = (sampleIndex + 1) % SAMPLE_SIZE;

    float avgPulse = getRollingAverage();

    currentFlowLmin = (avgPulse / PULSE_PER_LITER) * 60.0;

    if (currentFlowLmin > peakFlowLmin) peakFlowLmin = currentFlowLmin;

    totalVolumeLiter += currentFlowLmin * (elapsed / 1000.0) / 60.0;
    volumeTimestamp   = (now - startTime) / 1000;

    addVolumeLog(volumeTimestamp, totalVolumeLiter, currentFlowLmin);

    // ===== LOGIKA AUTO RESET =====
    if (currentFlowLmin > 0.05) {
      // Ada aliran → tandai sudah pernah mengalir
      flowEverStarted = true;
      waitingForReset = false;
      zeroFlowSince   = 0;
    } else if (flowEverStarted && currentFlowLmin <= 0.05) {
      // Flow berhenti setelah sebelumnya ada aliran
      if (zeroFlowSince == 0) {
        zeroFlowSince = now;  // catat kapan mulai berhenti
      }
      waitingForReset = true;

      // Kalau sudah 3 detik flow = 0 → reset
      if (now - zeroFlowSince >= ZERO_FLOW_TIMEOUT) {
        printVolumeLog();  // print log dulu sebelum reset
        resetVolume();
      }
    }

    if (client.connected()) {
      client.publish(topic_flow, String(currentFlowLmin, 2).c_str());
    }
  }

  // ===== DISPLAY (setiap 2000ms) =====
  if (now - lastDisplayTime >= 2000) {
    lastDisplayTime = now;
    printStatus();
  }

  // ===== PRINT LOG manual (ketik 'L') =====
  if (Serial.available()) {
    char cmd = Serial.read();
    if (cmd == 'L' || cmd == 'l') {
      printVolumeLog();
    }
  }
}