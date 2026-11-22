#include <Arduino.h>
#include <Wire.h>               // I2C bus shared by the IMU and BME280
#include <Adafruit_Sensor.h>    // sensors_event_t used by both Adafruit drivers
#include <Adafruit_MPU6050.h>   // IMU
#include <Adafruit_BME280.h>    // temp / humidity / pressure
#include <WiFi.h>
#include <PubSubClient.h>       // MQTT

// WiFi and broker settings. Copy secrets.example.h to secrets.h to enable MQTT.
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif

// ESP32 #2: IMU, BME280, tilt safety stop, MQTT. Audio is handled by the Pi.

// ----------- Constants ----------
const int SDA_PIN = 21, SCL_PIN = 22;   // I2C

// ----------- Sensor objects ----------
Adafruit_MPU6050 imu;
Adafruit_BME280 bme;

// TODO A3: setupBme() / readBme()
// TODO A4: setupImu() / readImu()
// TODO A5: pitch / roll (complementary filter)
// TODO A6: tilt safety stop
// TODO A7: WiFi + MQTT (see node 1's networkTask)

void setup(){
    Serial.begin(115200);
    Wire.begin(SDA_PIN, SCL_PIN);
}

#ifdef HARDWARE_TEST
// TODO A2: I2C scanner
void loop(){
}
#else
void loop(){
}
#endif
