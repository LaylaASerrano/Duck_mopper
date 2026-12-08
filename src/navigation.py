# Safety supervisor: passes start / stop from the dashboard to node 1, refuses to
# start when it isn't safe, and e-stops node 1 if node 2 reports a tilt or goes quiet.
# Node 1 does its own obstacle avoidance and node 2 e-stops on tilt by itself;
# this is the backup for when node 2 drops off the network. See docs/mqtt_topics.md.
import json
import re
import time

import paho.mqtt.client as mqtt

import sound

# ----------- Constants ----------
MQTT_HOST = "localhost"         # broker runs on the Pi (mosquitto.conf)
MQTT_PORT = 1883

TOPIC_NODE1_CMD       = "duckmopper/node1/cmd"
TOPIC_NODE1_TELEMETRY = "duckmopper/node1/telemetry"
TOPIC_NODE2_TELEMETRY = "duckmopper/node2/telemetry"
TOPIC_NAV_CMD         = "duckmopper/nav/cmd"      # from dashboard: "start" / "stop"
TOPIC_NAV_LOG         = "duckmopper/nav/log"      # what navigation did and why, for the dashboard
TOPIC_NAV_OBJECT      = "duckmopper/nav/object"   # node 1 saw an object; the dashboard quacks
TOPIC_NAV_TILT_CHECK  = "duckmopper/nav/tilt_check"  # "on" / "off", retained; dashboard warns on off

LOOP_HZ = 10                    # safety checks per second
TELEMETRY_TIMEOUT_S = 2.0       # node 2 sends every 0.5 s; this long with nothing = lost

# Node 1's obstacle-avoidance states (it enters these when the ultrasonic sees something)
AVOID_STATES = ("PAUSE_BEFORE_BACKUP", "BACKUP", "TURNING", "PAUSE_AFTER_TURN")


def parse_json(text):
    # The ESP32s print a missing reading as nan, which isn't valid JSON
    return json.loads(re.sub(r"-?\bnan\b", "null", text))


class Navigator:
    def __init__(self, tilt_check=True):
        # False (--no-tilt-check): runs without node 2. A tilt node 2 does report
        # still stops the robot, but node 2 being silent or missing its IMU doesn't.
        self.tilt_check = tilt_check

        # Latest data: written by the MQTT thread, read by update()
        self.node1_state = "STOPPED"    # from node 1 telemetry
        self.tilted = False             # from node 2 telemetry
        self.imu_ok = False             # node 2 reports err "imu_missing" without it
        self.last_node2_s = 0.0         # time.monotonic() of node 2's last message
        self.estop_sent = False         # so it e-stops once, not every loop

        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message

    def connect(self):
        # async + loop_start: keeps retrying in the background if the broker isn't up yet
        self.client.connect_async(MQTT_HOST, MQTT_PORT)
        self.client.loop_start()

    def on_connect(self, client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            print(f"nav: MQTT connect failed: {reason_code}")
            return
        # Subscribing here, not in connect(), re-subscribes after a reconnect
        client.subscribe([(TOPIC_NODE1_TELEMETRY, 0), (TOPIC_NODE2_TELEMETRY, 0),
                          (TOPIC_NAV_CMD, 1)])
        client.publish(TOPIC_NAV_TILT_CHECK, "on" if self.tilt_check else "off",
                       qos=1, retain=True)
        print("nav: MQTT connected")
        if not self.tilt_check:
            self.log("WARNING: tilt check is off (--no-tilt-check)")

    def on_message(self, client, userdata, msg):
        text = msg.payload.decode(errors="replace").strip()
        if msg.topic == TOPIC_NAV_CMD:
            self.handle_cmd(text)
            return
        if msg.topic == TOPIC_NODE2_TELEMETRY:
            self.last_node2_s = time.monotonic()    # it's alive even if the JSON is bad
        try:
            data = parse_json(text)
        except ValueError:
            print(f"nav: bad JSON on {msg.topic}: {text!r}")
            return
        if msg.topic == TOPIC_NODE1_TELEMETRY:
            prev = self.node1_state
            self.node1_state = data.get("state", self.node1_state)
            # Node 1 left DRIVING for its back-up-and-turn: it saw an object.
            # Telemetry is every 500 ms, so it may already be past PAUSE_BEFORE_BACKUP.
            if prev == "DRIVING" and self.node1_state in AVOID_STATES:
                sound.play()                                    # Pi speaker
                client.publish(TOPIC_NAV_OBJECT, json.dumps(    # dashboard (laptop speaker)
                    {"node": "nav", "dist_cm": data.get("dist_cm")}))
            if self.node1_state == "STOPPED":
                self.estop_sent = False
        elif msg.topic == TOPIC_NODE2_TELEMETRY:
            self.tilted = bool(data.get("tilted", False))
            self.imu_ok = data.get("err") != "imu_missing"

    def handle_cmd(self, cmd):
        if cmd == "stop":
            self.send("stop")
        elif cmd == "start":
            reason = self.unsafe()
            if reason:
                self.log(f"start refused, {reason}")
            else:
                self.send("start")
        else:
            print(f"nav: unknown command {cmd!r}")

    def log(self, text):
        print(f"nav: {text}")
        self.client.publish(TOPIC_NAV_LOG, text)

    def send(self, cmd: str):
        self.log(f"sent {cmd} to node 1")
        self.client.publish(TOPIC_NODE1_CMD, cmd, qos=1)

    def unsafe(self):
        """Why it isn't safe to run (a string), or None if it is."""
        node2_fresh = time.monotonic() - self.last_node2_s <= TELEMETRY_TIMEOUT_S
        if self.tilted and (self.tilt_check or node2_fresh):
            return "robot is tilted"
        if not self.tilt_check:
            return None
        if not node2_fresh:
            return "no data from node 2 (tilt sensor)"
        if not self.imu_ok:
            return "node 2's IMU is missing, can't check tilt"
        return None

    def update(self):
        if self.node1_state == "STOPPED" or self.estop_sent:
            return
        reason = self.unsafe()
        if reason:
            self.log(f"e-stop, {reason}")
            self.send("estop")
            self.estop_sent = True

    def run(self):
        """Blocks until Ctrl+C, then stops the robot."""
        self.connect()
        try:
            while True:
                self.update()
                time.sleep(1 / LOOP_HZ)
        except KeyboardInterrupt:
            pass
        finally:
            # If the supervisor goes away, the robot shouldn't keep driving unwatched
            self.send("stop")
            time.sleep(0.5)     # give the publish a moment to go out
            self.client.loop_stop()
            self.client.disconnect()


if __name__ == "__main__":
    # Test on its own: start it with
    #   mosquitto_pub -t duckmopper/nav/cmd -m start
    # Add --no-tilt-check to run without node 2.
    import sys
    Navigator(tilt_check="--no-tilt-check" not in sys.argv).run()
