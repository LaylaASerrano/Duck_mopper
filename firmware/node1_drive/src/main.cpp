#include <Arduino.h>
#include <atomic>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <PubSubClient.h>

// WiFi and broker settings. Copy secrets.example.h to secrets.h to enable MQTT;
// without it the robot still runs from the button.
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif

// ESP32 #1: ultrasonic sensor, wheel and scrubber motors, emergency stop, MQTT.

// ----------- Constants and structers ----------
// servo
Servo broom_serv, sponge1_serv, sponge2_serv;
const int BROOM_PIN = 19, SPONGE_1_PIN = 21, SPONGE_2_PIN = 18; // servos

// motors: two drivers, front and back. If a wheel spins backwards, swap its two pins.
// NOTE: 12 breaks boot, 14 twitches at boot, 34-39 are input-only (no PWM)
struct Motor {
    const char* name;
    int in1, in2;
};

// Variable names must match the real wheel: setLeft()/setRight() group by them.
Motor backLeft   = {"back left",   25, 26};   // back driver, motor A purple
Motor backRight  = {"back right",  32, 33};   // back driver, motor B yellow
Motor frontRight = {"front right", 16, 17};   // front driver, motor B orange
Motor frontLeft  = {"front left",   4, 13};   // front driver, motor A green
Motor* motors[4] = {&backLeft, &backRight, &frontRight, &frontLeft};   // menu keys 1-4

// LEDC channels for the motor pins, two per motor in the order above. ESP32Servo
// gives the three servos channels 0, 1 and 8, and the core silently shares a channel
// that is already in use, so the motors must stay off those three.
const int MOTOR_CH[8] = {2, 3, 4, 5, 6, 7, 10, 11};

// 1 kHz: cheap drivers (L298N etc.) switch too slowly for 20 kHz and lose most of
// their output there. Costs a faint motor hum.
const int PWM_FREQ = 1000;
const int PWM_RES  = 8;       // 8-bit: duty 0..255
const int DRIVE_SPEED = 230;  // 0..255; raise if the wheels still stall

// sensor
const int TRIG_PIN = 22, ECHO_PIN = 23; // ECHO needs the 5V -> 3.3V divider
const float DETECT_CM = 50.0;

// emergency stop: momentary button from this pin to GND
const int ESTOP_PIN = 27;
const int BOOT_BTN_PIN = 0;    // the board's BOOT button works the same as the e-stop button
const unsigned long RESUME_HOLD = 2000;   // hold this long to start from STOPPED
const unsigned long RELEASE_TIME = 50;    // must read released this long (debounce)

// timing
const unsigned long SENS_INT = 60;
const unsigned long PAUSE_TIME = 100;
const unsigned long BACKUP_TIME = 400;

// state "machine "
enum State {
    DRIVING, PAUSE_BEFORE_BACKUP, BACKUP, TURNING, PAUSE_AFTER_TURN, STOPPED
};

State state = STOPPED;   // never moves on power-up: needs the button or an MQTT start
unsigned long stateStart = 0;
unsigned long turnTime = 0;
unsigned long lastSensorRead = 0;
float lastDist = -1;


// ---------------  motor control ------------

void setMotor(Motor& m, int speed){ // -255-255
    speed = constrain(speed, -255, 255);
    if (speed > 0) {
        ledcWrite(m.in1, speed);
        ledcWrite(m.in2, 0);
    }else if (speed < 0) {
        ledcWrite(m.in1, 0);
        ledcWrite(m.in2, -speed);
    } else {
        ledcWrite(m.in1, 0);
        ledcWrite(m.in2, 0);
    }
}

void setLeft(int speed) { setMotor(frontLeft, speed);  setMotor(backLeft, speed);}
void setRight(int speed){ setMotor(frontRight, speed); setMotor(backRight, speed);}
void drive(int l, int r){ setLeft(l); setRight(r);}

void forward()   { drive(DRIVE_SPEED, DRIVE_SPEED);}
void backward()  { drive(-DRIVE_SPEED, -DRIVE_SPEED);}
void spinLeft()  { drive(-DRIVE_SPEED, DRIVE_SPEED);}
void spinRight() { drive(DRIVE_SPEED, -DRIVE_SPEED);}
void stopBot() {drive(0, 0);}

void setupMotors() {
    for (int i = 0; i < 4; i++){
        int pins[2] = {motors[i]->in1, motors[i]->in2};
        for (int j = 0; j < 2; j++){
            if (!ledcAttachChannel(pins[j], PWM_FREQ, PWM_RES, MOTOR_CH[2 * i + j])){
                Serial.printf("LEDC attach failed on pin %d (%s)\n", pins[j], motors[i]->name);
            }
        }
    }
    stopBot();
}

// --------------- Servo --------------------
const unsigned long SWEEP_TIME = 400;   // ms per stroke
const int SWEEP_MIN = 30, SWEEP_MAX = 150, SWEEP_PARK = 90;

struct Sweeper {
    Servo* a;            // main servo
    Servo* b;            // optional partner, moves mirrored (nullptr if none)
    bool on;
    bool atMin;
    unsigned long lastFlip;
};

Sweeper broom  = {&broom_serv, nullptr, false, false, 0};
Sweeper sponge = {&sponge1_serv, &sponge2_serv, false, false, 0};

void writeSweeper(Sweeper& w, int angle) {
    w.a->write(angle);
    if (w.b) w.b->write(180 - angle);     // mirrored partner
}

void startSweep(Sweeper& w) {
    if (w.on) return;
    w.on = true;
    w.lastFlip = millis() - SWEEP_TIME;   // move on the very next update
}

void stopSweep(Sweeper& w) {
    w.on = false;
    writeSweeper(w, SWEEP_PARK);
}

void updateSweep(Sweeper& w) {
    if (!w.on) return;
    if (millis() - w.lastFlip >= SWEEP_TIME) {
        w.lastFlip = millis();
        w.atMin = !w.atMin;
        writeSweeper(w, w.atMin ? SWEEP_MIN : SWEEP_MAX);
    }
}

void updateScrubbers() {
    updateSweep(broom);
    updateSweep(sponge);
}

// Continuous-rotation servos: 90 = stop, further from 90 = faster.
void spongeSpin(int speed) {              // -90..90, 0 = stop
    speed = constrain(speed, -90, 90);
    sponge1_serv.write(90 + speed);
    sponge2_serv.write(90 - speed);       // mirrored mount; flip sign if needed
}

// Call before setupMotors(): ESP32Servo picks LEDC channels without checking what
// ledcAttach already took, so a servo attached second would share a motor's channel.
void setupServos(){
    Servo* servos[] = {&broom_serv, &sponge1_serv, &sponge2_serv};
    const int pins[] = {BROOM_PIN, SPONGE_1_PIN, SPONGE_2_PIN};
    for (int i = 0; i < 3; i++){
        servos[i]->setPeriodHertz(50);
        servos[i]->attach(pins[i], 500, 2400);
    }
}


// -------------- sensor ---------------
// Interrupt-driven: the echo pin's rising and falling edges are timed in an ISR,
// so nothing blocks waiting for the echo (pulseIn could freeze loop() for 30 ms).
const unsigned long ECHO_TIMEOUT_US = 30000;   // longer than this = no echo (30 ms = 5 m)

volatile unsigned long echoStart_us = 0;
volatile unsigned long echoWidth_us = 0;
volatile bool echoDone = false;
volatile unsigned long echoEdges = 0;   // for the hardware test: should be 2 per ping

void IRAM_ATTR echoIsr(){
    echoEdges = echoEdges + 1;
    if (digitalRead(ECHO_PIN)) {
        echoStart_us = micros();
    } else {
        echoWidth_us = micros() - echoStart_us;
        echoDone = true;
    }
}

void triggerPing(){
    echoDone = false;
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
}

// Every SENS_INT: read the previous ping's result (it had SENS_INT to come back),
// then send the next ping.
void updateSensor(){
    if (millis() - lastSensorRead >= SENS_INT){
        lastSensorRead = millis();
        bool ok = echoDone && echoWidth_us <= ECHO_TIMEOUT_US;
        lastDist = ok ? echoWidth_us * 0.0343f / 2.0f : -1;
        triggerPing();
    }
}

bool obstacleDetected(){
    return lastDist > 0 && lastDist < DETECT_CM;
}

void setupSensor(){
    pinMode(TRIG_PIN, OUTPUT);
    // Pulldown: if the echo wire is loose or the sensor has no 5 V, a floating pin
    // fires the interrupt nonstop and freezes loop(). This holds it low instead.
    pinMode(ECHO_PIN, INPUT_PULLDOWN);
    digitalWrite(TRIG_PIN, LOW);
    attachInterrupt(digitalPinToInterrupt(ECHO_PIN), echoIsr, CHANGE);
}

// ---------------- state machine ----------------
const char* stateName(State s){
    switch (s){
        case DRIVING: return "DRIVING";
        case PAUSE_BEFORE_BACKUP: return "PAUSE_BEFORE_BACKUP";
        case BACKUP: return "BACKUP";
        case TURNING: return "TURNING";
        case PAUSE_AFTER_TURN: return "PAUSE_AFTER_TURN";
        case STOPPED: return "STOPPED";
    }

    return "UNKNOWN";
}

void enterState(State next){
    state = next;
    stateStart = millis();
    Serial.printf("state: %s\n", stateName(next));
}

void startRobot(){
    if (state != STOPPED) return;
    startSweep(broom);
    startSweep(sponge);
    forward();
    enterState(DRIVING);
}

// Latches: nothing moves again until startRobot().
void stopRobot(){
    stopBot();
    stopSweep(broom);
    stopSweep(sponge);
    if (state != STOPPED) enterState(STOPPED);
}

void updateRobot(){
    unsigned long elapsed = millis() - stateStart;
    switch (state){
        case DRIVING:
            if (obstacleDetected()){
                Serial.printf("Obstacle at %.1f cm\n", lastDist);
                stopBot();
                enterState(PAUSE_BEFORE_BACKUP);
            }
            break;
        case PAUSE_BEFORE_BACKUP:
            if (elapsed >= PAUSE_TIME){
                backward();
                enterState(BACKUP);
            }
            break;
        case BACKUP:
            if (elapsed >= BACKUP_TIME){
                turnTime = random(300, 900);
                if (random(2)) spinLeft(); else spinRight();
                enterState(TURNING);
            }
            break;
        case TURNING:
            if (elapsed >= turnTime){
                stopBot();
                enterState(PAUSE_AFTER_TURN);
            }
            break;
        case PAUSE_AFTER_TURN:
            if (elapsed >= PAUSE_TIME){
                forward();
                enterState(DRIVING);
            }
            break;
        case STOPPED:
            break;
    }
}

// ---------------- emergency stop ----------------
// A press stops at once. From STOPPED, a 2 s hold starts the robot. The button
// must be seen released between actions, so a stuck button can't restart it.
bool btnWasUp = false;
unsigned long btnDownAt = 0;
unsigned long btnUpAt = 0;

void updateEStop(){
    bool pressed = digitalRead(ESTOP_PIN) == LOW || digitalRead(BOOT_BTN_PIN) == LOW;
    if (!pressed){
        if (btnUpAt == 0) btnUpAt = millis();
        if (millis() - btnUpAt >= RELEASE_TIME) btnWasUp = true;
        btnDownAt = 0;
        return;
    }
    btnUpAt = 0;
    if (!btnWasUp) return;

    if (state != STOPPED){
        Serial.println("E-stop: button");
        stopRobot();
        btnWasUp = false;
        return;
    }
    if (btnDownAt == 0) btnDownAt = millis();
    if (millis() - btnDownAt >= RESUME_HOLD){
        btnWasUp = false;
        startRobot();
    }
}

void setupEStop(){
    pinMode(ESTOP_PIN, INPUT_PULLUP);
    pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
}

// ---------------- WiFi and MQTT ----------------
// See docs/mqtt_topics.md. Connecting can block for seconds, so this runs in its
// own task on core 0 and loop() keeps driving and watching the e-stop on core 1.
enum Command { CMD_NONE, CMD_START, CMD_STOP };
std::atomic<Command> pendingCmd{CMD_NONE};   // set by the network task, used in loop()

void handleCommand(){
    Command cmd = pendingCmd.exchange(CMD_NONE);
    if (cmd == CMD_START) startRobot();
    if (cmd == CMD_STOP){
        Serial.println("E-stop: MQTT");
        stopRobot();
    }
}

#ifdef HAVE_SECRETS
const char* TOPIC_CMD       = "duckmopper/node1/cmd";
const char* TOPIC_STATUS    = "duckmopper/node1/status";
const char* TOPIC_TELEMETRY = "duckmopper/node1/telemetry";
const unsigned long TELEMETRY_INT = 500;
const unsigned long RECONNECT_INT = 5000;

WiFiClient netClient;
PubSubClient mqtt(netClient);

void onMqttMessage(char* topic, byte* payload, unsigned int len){
    String msg;
    for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
    if (msg == "start") pendingCmd = CMD_START;
    else if (msg == "stop" || msg == "estop") pendingCmd = CMD_STOP;
}

void networkTask(void*){
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    // Some networks (TAMU_IoT) only let in registered devices: this is what to register
    Serial.printf("WiFi MAC %s, joining %s\n", WiFi.macAddress().c_str(), WIFI_SSID);
    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqttMessage);

    unsigned long lastTry = 0, lastSend = 0;
    bool tried = false;
    bool hadWifi = false;
    unsigned long lastWifiMsg = 0;
    for (;;){
        // Say what the network is doing, so a node that never connects shows why
        bool wifi = WiFi.status() == WL_CONNECTED;
        if (wifi != hadWifi){
            hadWifi = wifi;
            if (wifi) Serial.printf("WiFi connected, IP %s\n", WiFi.localIP().toString().c_str());
            else Serial.println("WiFi lost");
        }
        if (!wifi && millis() - lastWifiMsg >= RECONNECT_INT){
            lastWifiMsg = millis();
            Serial.printf("WiFi: still joining %s (status %d)\n", WIFI_SSID, WiFi.status());
        }
        if (WiFi.status() == WL_CONNECTED && !mqtt.connected()
                && (!tried || millis() - lastTry >= RECONNECT_INT)){
            tried = true;
            lastTry = millis();
            if (mqtt.connect("duckmopper-node1", TOPIC_STATUS, 1, true, "offline")){
                mqtt.publish(TOPIC_STATUS, "online", true);
                mqtt.subscribe(TOPIC_CMD, 1);
                Serial.println("MQTT connected");
            } else {
                // -2: nothing answered at MQTT_HOST (wrong IP, or mosquitto not
                // open to the network); 5: broker wants a password
                Serial.printf("MQTT: can't connect to %s:%d (state %d), retrying in 5 s\n",
                              MQTT_HOST, MQTT_PORT, mqtt.state());
            }
        }
        if (mqtt.connected()){
            mqtt.loop();
            if (millis() - lastSend >= TELEMETRY_INT){
                lastSend = millis();
                float dist = lastDist;      // one read: loop() on the other core writes it
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "{\"node\":\"node1\",\"uptime_ms\":%lu,\"dist_cm\":%.1f,"
                         "\"state\":\"%s\",\"err\":%s}",
                         millis(), dist, stateName(state),
                         dist < 0 ? "\"no_echo\"" : "null");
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
    Serial.println("No secrets.h: MQTT off, use the button.");
#endif
}

// ----- setup function for all hardware -----
void setup(){
    Serial.begin(115200);
    randomSeed(esp_random());
    setupSensor();
    setupEStop();
    setupServos();
    setupMotors();

#ifdef HARDWARE_TEST
    Serial.println("Setup done. Hardware test: type a key in the serial monitor.");
#else
    startNetwork();
    Serial.println("Setup done. Hold BOOT (or the e-stop button) 2 s, or send MQTT start.");
#endif
}


#ifdef HARDWARE_TEST
// --------- hardware test: runs each part in turn and prints what should be happening
void testSensor(unsigned long ms){
    Serial.println("-- sensor (-1 = no echo; edges should be 2 per ping)");
    unsigned long start = millis();
    while (millis() - start < ms){
        noInterrupts(); unsigned long edges = echoEdges; echoEdges = 0; interrupts();
        updateSensor();
        Serial.printf("%.1f cm  edges=%lu  echo pin=%d%s\n", lastDist, edges,
                      digitalRead(ECHO_PIN), obstacleDetected() ? "  OBSTACLE" : "");
        delay(250);
    }
}

void testMove(const char* name, void (*move)()){
    Serial.printf("-- motors: %s\n", name);
    move();
    delay(1000);
    stopBot();
    delay(500);
}

// One wheel at a time, forward then backward, to check wiring and direction.
void testMotor(Motor& m){
    Serial.printf("-- motor: %s forward\n", m.name);
    setMotor(m, DRIVE_SPEED);  delay(800);
    Serial.printf("-- motor: %s backward\n", m.name);
    setMotor(m, -DRIVE_SPEED); delay(800);
    setMotor(m, 0);    delay(400);
}

// Power check: adds one more motor every 1.5 s. If the wheels stall once two or
// three are running, the battery can't supply them all at once.
void testStagger(){
    Serial.println("-- stagger: adding one motor every 1.5 s (watch when they stall)");
    for (int i = 0; i < 4; i++){
        setMotor(*motors[i], DRIVE_SPEED);
        Serial.printf("   %d running (added %s)\n", i + 1, motors[i]->name);
        delay(1500);
    }
    stopBot();
}

void testServo(const char* name, Servo& servo){
    Serial.printf("-- servo: %s\n", name);
    servo.write(45);  delay(600);
    servo.write(135); delay(600);
    servo.write(90);  delay(600);
}

// Runs broom + sponges together for ms, without blocking: the loop keeps
// spinning, so the sensor keeps updating at the same time.
void testScrubbers(unsigned long ms){
    Serial.println("-- scrubbers: broom + sponges sweeping, sensor still live");
    startSweep(broom);
    startSweep(sponge);
    unsigned long start = millis();
    unsigned long lastPrint = 0;
    while (millis() - start < ms){
        updateScrubbers();
        updateSensor();
        if (millis() - lastPrint >= 500){
            lastPrint = millis();
            Serial.printf("   sensor: %.1f cm\n", lastDist);
        }
    }
    stopSweep(broom);
    stopSweep(sponge);
}

// -------- main loop (hardware test build) ----------
// Nothing moves until you type a key in the serial monitor. Lift the robot first.
void printMenu(){
    Serial.println();
    Serial.println("== hardware test: type a key ==");
    for (int i = 0; i < 4; i++) Serial.printf("  %d  motor: %s\n", i + 1, motors[i]->name);
    Serial.println("  f  all forward     b  all backward");
    Serial.println("  l  spin left       r  spin right");
    Serial.println("  g  power check: start motors one at a time");
    Serial.println("  u  ultrasonic sensor (3 s)");
    Serial.println("  5  servo: broom    6  servo: sponge 1    7  servo: sponge 2");
    Serial.println("  c  scrubbers (broom + sponges, 4 s)");
    Serial.println("  a  run everything in order");
    Serial.println("  s  stop all        h  this menu");
}

void runAll(){
    testSensor(3000);
    for (Motor* m : motors) testMotor(*m);
    testMove("forward", forward);
    testMove("backward", backward);
    testMove("spin left", spinLeft);
    testMove("spin right", spinRight);
    testServo("broom", broom_serv);
    testServo("sponge 1", sponge1_serv);
    testServo("sponge 2", sponge2_serv);
    testScrubbers(4000);
}

void loop(){
    static bool menuShown = false;
    if (!menuShown){ printMenu(); menuShown = true; }
    if (!Serial.available()) return;

    char key = tolower(Serial.read());
    switch (key){
        case '1': case '2': case '3': case '4': testMotor(*motors[key - '1']); break;
        case 'f': testMove("forward", forward); break;
        case 'b': testMove("backward", backward); break;
        case 'l': testMove("spin left", spinLeft); break;
        case 'r': testMove("spin right", spinRight); break;
        case 'g': testStagger(); break;
        case 'u': testSensor(3000); break;
        case '5': testServo("broom", broom_serv); break;
        case '6': testServo("sponge 1", sponge1_serv); break;
        case '7': testServo("sponge 2", sponge2_serv); break;
        case 'c': testScrubbers(4000); break;
        case 'a': runAll(); break;
        case 's': stopBot(); stopSweep(broom); stopSweep(sponge); Serial.println("-- stopped"); break;
        case 'h': case '?': printMenu(); return;
        case '\r': case '\n': case ' ': return;   // ignore Enter from line-based monitors
        default: Serial.printf("unknown key '%c', h for menu\n", key); return;
    }
    Serial.println("-- done (h for menu)");
}

#else
// -------- main loop ----------
void loop(){
    updateEStop();
    handleCommand();
    updateSensor();
    updateRobot();
    updateScrubbers();
}
#endif
