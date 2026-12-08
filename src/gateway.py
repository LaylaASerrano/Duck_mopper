# MQTT: receives every duckmopper message, time-stamps it, and stores it in SQLite.
# Columns: ts (Pi receive time, Unix seconds), node (from the topic: node1, node2,
# nav, vision), topic, payload (raw), err (the message's "err" field, if any).
import sqlite3
import time
from pathlib import Path

import paho.mqtt.client as mqtt

from navigation import parse_json

# ----------- Constants ----------
MQTT_HOST = "localhost"
MQTT_PORT = 1883
TOPICS = "duckmopper/#"     # everything: telemetry, status, commands, vision
DB_PATH = Path(__file__).resolve().parent.parent / "duckmopper.db"


class Gateway:
    def __init__(self, db_path=DB_PATH):
        # MQTT callbacks run on paho's thread, not the one that opened the DB
        self.db = sqlite3.connect(db_path, check_same_thread=False)
        # A log from before the node/err columns: keep it, start a new table
        cols = [row[1] for row in self.db.execute("PRAGMA table_info(messages)")]
        if cols and "node" not in cols:
            self.db.execute("ALTER TABLE messages RENAME TO messages_old")
        self.db.execute("CREATE TABLE IF NOT EXISTS messages "
                        "(ts REAL, node TEXT, topic TEXT, payload TEXT, err TEXT)")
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
        text = msg.payload.decode(errors="replace")
        node = (msg.topic.split("/") + [""])[1]     # duckmopper/<node>/...
        try:
            data = parse_json(text)
            err = data.get("err") if isinstance(data, dict) else None
        except ValueError:
            err = None                          # plain text: "online", "start", ...
        self.db.execute("INSERT INTO messages VALUES (?, ?, ?, ?, ?)",
                        (time.time(), node, msg.topic, text, err))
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
