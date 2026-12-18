/*
  Smart Clip - ESP32 Health Dashboard Firmware
  Sensors: MAX30102 (heart-rate/SpO2 estimate), MPU6050 (step estimate)
  Dashboard: connect to Wi-Fi "SmartClip" / "smartclip123", then open
  http://192.168.4.1

  Required:
    - SparkFun MAX3010x Pulse and Proximity Sensor Library
    - spo2_algorithm.h and spo2_algorithm.cpp from SparkFun example resources
      (place both files in this sketch folder)

  I2C: SDA GPIO 21, SCL GPIO 22; both sensors share the bus.
  Prototype only: validate readings and calibrate with actual hardware.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <math.h>
#include "MAX30105.h"
#include "spo2_algorithm.h"

const char* WIFI_SSID = "SmartClip";
const char* WIFI_PASSWORD = "smartclip123";
WebServer server(80);

MAX30105 particleSensor;
constexpr uint8_t MPU6050_ADDR = 0x68;

int heartRate = 0;
int spo2 = 0;
long steps = 0;
bool validHeartRate = false;
bool validSpO2 = false;

constexpr int BUFFER_SIZE = 100;
uint32_t irBuffer[BUFFER_SIZE];
uint32_t redBuffer[BUFFER_SIZE];
int32_t calculatedHeartRate = 0;
int32_t calculatedSpO2 = 0;
int8_t heartRateValid = 0;
int8_t spo2Valid = 0;
int sampleCount = 0;

float baseline = 1.0f;
bool stepDetected = false;
unsigned long lastStepTime = 0;
constexpr float STEP_THRESHOLD = 0.18f;
constexpr unsigned long STEP_DELAY_MS = 280;

void writeMPU(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

void initializeMPU() {
  writeMPU(0x6B, 0x00); // Wake up
  writeMPU(0x1C, 0x00); // Accelerometer +/-2g
}

void readMPU() {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(0x3B);
  if (Wire.endTransmission(false) != 0) return;
  if (Wire.requestFrom((int)MPU6050_ADDR, 6) != 6) return;

  int16_t ax = (int16_t)((Wire.read() << 8) | Wire.read());
  int16_t ay = (int16_t)((Wire.read() << 8) | Wire.read());
  int16_t az = (int16_t)((Wire.read() << 8) | Wire.read());

  float x = ax / 16384.0f;
  float y = ay / 16384.0f;
  float z = az / 16384.0f;
  float magnitude = sqrtf(x*x + y*y + z*z);

  baseline = 0.95f * baseline + 0.05f * magnitude;
  float dynamicAcceleration = magnitude - baseline;
  unsigned long now = millis();

  if (dynamicAcceleration > STEP_THRESHOLD &&
      !stepDetected && now - lastStepTime > STEP_DELAY_MS) {
    steps++;
    stepDetected = true;
    lastStepTime = now;
  }
  if (dynamicAcceleration < 0.05f) stepDetected = false;
}

void readHeartSensor() {
  particleSensor.check();

  while (particleSensor.available()) {
    redBuffer[sampleCount] = particleSensor.getRed();
    irBuffer[sampleCount] = particleSensor.getIR();
    particleSensor.nextSample();
    sampleCount++;

    if (sampleCount >= BUFFER_SIZE) {
      maxim_heart_rate_and_oxygen_saturation(
        irBuffer, BUFFER_SIZE, redBuffer,
        &calculatedSpO2, &spo2Valid,
        &calculatedHeartRate, &heartRateValid
      );

      if (heartRateValid &&
          calculatedHeartRate > 40 && calculatedHeartRate < 220) {
        heartRate = calculatedHeartRate;
        validHeartRate = true;
      } else {
        validHeartRate = false;
      }

      if (spo2Valid && calculatedSpO2 >= 70 && calculatedSpO2 <= 100) {
        spo2 = calculatedSpO2;
        validSpO2 = true;
      } else {
        validSpO2 = false;
      }

      for (int i = 0; i < 75; i++) {
        redBuffer[i] = redBuffer[i + 25];
        irBuffer[i] = irBuffer[i + 25];
      }
      sampleCount = 75;
    }
  }
}

const char webpage[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Smart Clip Dashboard</title>
<style>
body{font-family:Arial,sans-serif;background:#101827;color:white;text-align:center;margin:0}
h1{padding-top:25px;color:#38bdf8}
.container{display:flex;flex-wrap:wrap;justify-content:center}
.card{background:#1e293b;margin:15px;padding:25px;width:230px;border-radius:15px;box-shadow:0 4px 12px #0005}
.value{font-size:42px;font-weight:bold;color:#38bdf8}
.unit{color:#cbd5e1}.status{color:#94a3b8;font-size:13px}
</style>
</head>
<body>
<h1>SMART CLIP</h1><p>Smart Health Companion</p>
<div class="container">
  <div class="card"><h2>Heart Rate</h2><div class="value" id="hr">--</div>
    <div class="unit">BPM</div><p class="status" id="hrStatus">Waiting for sensor</p></div>
  <div class="card"><h2>Oxygen Level</h2><div class="value" id="spo2">--</div>
    <div class="unit">SpO2 %</div><p class="status" id="spo2Status">Waiting for sensor</p></div>
  <div class="card"><h2>Pedometer</h2><div class="value" id="steps">0</div>
    <div class="unit">Steps</div><p class="status">Total steps counted</p></div>
</div>
<p id="connection">Connecting to Smart Clip...</p>
<script>
async function updateData(){
  try{
    const response=await fetch('/data',{cache:'no-store'});
    if(!response.ok) throw new Error('HTTP '+response.status);
    const data=await response.json();
    document.getElementById('hr').innerText=data.hrValid?data.heartRate:'--';
    document.getElementById('spo2').innerText=data.spo2Valid?data.spo2:'--';
    document.getElementById('steps').innerText=data.steps;
    document.getElementById('hrStatus').innerText=data.hrValid?'Reading available':'Place finger on sensor';
    document.getElementById('spo2Status').innerText=data.spo2Valid?'Reading available':'Place finger on sensor';
    document.getElementById('connection').innerText='Connected to Smart Clip';
  }catch(e){document.getElementById('connection').innerText='Connection lost';}
}
setInterval(updateData,1000);updateData();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html", webpage);
}

void handleData() {
  String json = "{";
  json += "\"heartRate\":" + String(heartRate) + ",";
  json += "\"spo2\":" + String(spo2) + ",";
  json += "\"steps\":" + String(steps) + ",";
  json += "\"hrValid\":";
  json += validHeartRate ? "true" : "false";
  json += ",";
  json += "\"spo2Valid\":";
  json += validSpO2 ? "true" : "false";
  json += "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  initializeMPU();

  if (!particleSensor.begin(Wire, I2C_SPEED_FAST)) {
    Serial.println("MAX30102 not detected. Check wiring and power.");
    while (true) delay(100);
  }

  particleSensor.setup(60, 4, 2, 100, 411, 4096);
  particleSensor.setPulseAmplitudeRed(0x1F);
  particleSensor.setPulseAmplitudeIR(0x1F);

  WiFi.softAP(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("Smart Clip Wi-Fi started");
  Serial.print("Dashboard IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", HTTP_GET, handleRoot);
  server.on("/data", HTTP_GET, handleData);
  server.begin();
  Serial.println("Dashboard server started");
}

void loop() {
  readHeartSensor();
  readMPU();
  server.handleClient();
  delay(10);
}
