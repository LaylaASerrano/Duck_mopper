# MQTT: receives every duckmopper message, time-stamps it, and stores it in SQLite
# for the dashboard to read.
import sqlite3
import time
from pathlib import Path

import paho.mqtt.client as mqtt

# ----------- Constants ----------
MQTT_HOST = "localhost"
MQTT_PORT = 1883
TOPICS = "duckmopper/#"     # everything: telemetry, status, commands, vision
DB_PATH = Path(__file__).resolve().parent.parent / "duckmopper.db"


class Gateway:
    def __init__(self, db_path=DB_PATH):
        # MQTT callbacks run on paho's thread, not the one that opened the DB
        self.db = sqlite3.connect(db_path, check_same_thread=False)
        self.db.execute("CREATE TABLE IF NOT EXISTS messages "
                        "(ts REAL, topic TEXT, payload TEXT)")
        self.db.commit()

        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message

    def start(self):
        self.client.connect_async(MQTT_HOST, MQTT_PORT)
        self.client.loop_start()

    def stop(self):
        self.client.loop_stop()
        self.client.disconnect()
        self.db.close()

    def on_connect(self, client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            print(f"gateway: MQTT connect failed: {reason_code}")
            return
        client.subscribe(TOPICS)
        print("gateway: MQTT connected")

    def on_message(self, client, userdata, msg):
        self.db.execute("INSERT INTO messages VALUES (?, ?, ?)",
                        (time.time(), msg.topic, msg.payload.decode(errors="replace")))
        self.db.commit()


if __name__ == "__main__":
    # Test: run it, let the nodes send for a bit, Ctrl+C, then
    #   sqlite3 duckmopper.db "SELECT * FROM messages ORDER BY ts DESC LIMIT 10"
    gw = Gateway()
    gw.start()
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        pass
    finally:
        gw.stop()
