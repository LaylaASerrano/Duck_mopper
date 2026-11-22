#include <Arduino.h>
#include <Wire.h>               // I2C bus shared by the IMU and BME280
#include <Adafruit_Sensor.h>    // sensors_event_t used by both Adafruit drivers
#include <Adafruit_MPU6050.h>   // IMU
#include <Adafruit_BME280.h>    // temp / humidity / pressure
#include <WiFi.h>
#include <PubSubClient.h>       // MQTT
#include <math.h>
#include <atomic>

// WiFi and broker settings. Copy secrets.example.h to secrets.h to enable MQTT.
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif

// ESP32 #2: IMU, BME280, tilt safety stop, MQTT. Audio is handled by the Pi.

// ----------- Constants ----------
const int SDA_PIN = 21, SCL_PIN = 22;   // I2C
struct bmeReading {
    float tempC;
    float humidity; // percentage
};

struct imuReading {
    float ax, ay, az; // m/s^2
    float gx, gy, gz; // rad/s
};

// ----------- Sensor objects ----------
Adafruit_MPU6050 imu;
Adafruit_BME280 bme;

// TODO A3: setupBme() / readBme()

bool setupBme(){
    return bme.begin(0x76);
}

bmeReading readBme(){
    bmeReading r;
    r.tempC = bme.readTemperature();
    r.humidity = bme.readHumidity();
    return r;
}


// TODO A4: setupImu() / readImu()

bool setupImu(){
    if (!imu.begin()) return false;
    imu.setAccelerometerRange(MPU6050_RANGE_8_G);
    imu.setGyroRange(MPU6050_RANGE_500_DEG);
    return true;
}

imuReading readImu(){
    sensors_event_t a, g, tmp;
    imu.getEvent(&a, &g, &tmp);
    return{a.acceleration.x, a.acceleration.y, a.acceleration.z,
            g.gyro.x, g.gyro.y, g.gyro.z};

}
// TODO A5: pitch / roll (complementary filter)

float pitchDeg = 0, rollDeg = 0;

void updateAttitude(const imuReading &m){
    rollDeg = atan2(m.ay, m.az) * RAD_TO_DEG;
    pitchDeg = atan2(-m.ax, sqrt(m.ay*m.ay + m.az*m.az)) * RAD_TO_DEG;
}

// TODO A6: tilt safety stop

const float tilt_lim_deg = 30.0f;
const uint32_t tilt_hold_ms = 200;

bool tiltTripped = false;
uint32_t tiltStart_ms = 0;

// Set here, published by the network task (PubSubClient isn't safe to call from two cores)
std::atomic<bool> estopPending{false};

void sendEstop(){
    Serial.println("tilting sending estop");
    estopPending = true;
}

void checkTilt(){
    bool tilted = fabsf(pitchDeg) > tilt_lim_deg || fabs(rollDeg) > tilt_lim_deg;
    uint32_t now = millis();

    if(!tilted){
        tiltStart_ms = 0;
        tiltTripped = false;
        return;
    }

    if (tiltStart_ms == 0) tiltStart_ms = now;

    if (!tiltTripped && now - tiltStart_ms >= tilt_hold_ms){
        tiltTripped = true;
        sendEstop();
    }


}

// TODO A7: WiFi + MQTT (see node 1's networkTask)
// Latest temp/humidity for telemetry, written by loop() every 500 ms
volatile float lastTempC = NAN, lastHumidity = NAN;

#ifdef HAVE_SECRETS
const char* TOPIC_NODE1_CMD = "duckmopper/node1/cmd";
const char* TOPIC_STATUS    = "duckmopper/node2/status";
const char* TOPIC_TELEMETRY = "duckmopper/node2/telemetry";
const unsigned long TELEMETRY_INT = 500;
const unsigned long RECONNECT_INT = 5000;

WiFiClient netClient;
PubSubClient mqtt(netClient);

void networkTask(void*){
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    mqtt.setServer(MQTT_HOST, MQTT_PORT);

    unsigned long lastTry = 0, lastSend = 0;
    bool tried = false;
    for (;;){
        if (WiFi.status() == WL_CONNECTED && !mqtt.connected()
                && (!tried || millis() - lastTry >= RECONNECT_INT)){
            tried = true;
            lastTry = millis();
            if (mqtt.connect("duckmopper-node2", TOPIC_STATUS, 1, true, "offline")){
                mqtt.publish(TOPIC_STATUS, "online", true);
                Serial.println("MQTT connected");
            }
        }
        if (mqtt.connected()){
            mqtt.loop();
            // Stays pending until it actually goes out
            if (estopPending && mqtt.publish(TOPIC_NODE1_CMD, "estop")){
                estopPending = false;
            }
            if (millis() - lastSend >= TELEMETRY_INT){
                lastSend = millis();
                char buf[112];
                snprintf(buf, sizeof(buf),
                         "{\"temp_c\":%.1f,\"humidity\":%.1f,\"pitch\":%.1f,\"roll\":%.1f,\"tilted\":%s}",
                         lastTempC, lastHumidity, pitchDeg, rollDeg,
                         tiltTripped ? "true" : "false");
                mqtt.publish(TOPIC_TELEMETRY, buf);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
#endif

void startNetwork(){
#ifdef HAVE_SECRETS
    xTaskCreatePinnedToCore(networkTask, "network", 8192, nullptr, 1, nullptr, 0);
#else
    Serial.println("No secrets.h: MQTT off.");
#endif
}

// TODO A2: I2C scanner
void scanI2C(){
    Serial.println("scanning i2c bus ");
    for (uint8_t addr = 1; addr < 127; addr ++){
        Wire.beginTransmission(addr);
        if(Wire.endTransmission() == 0){
            Serial.printf("found device at 0x%02X\n", addr);
        }
    }
}

void setup(){
    Serial.begin(115200);
    Wire.begin(SDA_PIN, SCL_PIN);

#ifdef HARDWARE_TEST
    scanI2C();      // before the sensor checks so it still runs if one is missing
#endif

    if(!setupBme()) {Serial.println("bme not found"); while(1);}
    if(!setupImu()) {Serial.println("imu not found"); while(1);}

#ifndef HARDWARE_TEST
    startNetwork();
#endif
}

#ifdef HARDWARE_TEST
void loop(){
}
#else
void loop(){
    static uint32_t lastImu = 0, lastPrint = 0;
    uint32_t now = millis();

    if(now - lastImu >= 10){            // 100 Hz IMU + filter + tilt check
        lastImu = now;
        updateAttitude(readImu());
        checkTilt();
    }

    if(now - lastPrint >= 500){         // 2 Hz print (later: MQTT telemetry)
        lastPrint = now;
        bmeReading env = readBme();
        lastTempC = env.tempC;
        lastHumidity = env.humidity;
        Serial.printf("T %.1f H %.1f | pitch %.1f roll %.1f %s\n",
                      env.tempC, env.humidity,
                      pitchDeg, rollDeg, tiltTripped ? "TRIPPED" : "");
    }

}
#endif
