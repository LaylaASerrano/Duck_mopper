# Live dashboard: a web page showing sensor data and robot state, with Start / Stop.
# Open http://<pi's IP>:5000 from any device on the same network.
# No login: anyone on the network can start the robot.
import logging
import threading
import time

import paho.mqtt.client as mqtt
from flask import Flask, jsonify, request, send_file

from navigation import MQTT_HOST, MQTT_PORT, TOPIC_NAV_CMD, TOPIC_NAV_OBJECT, parse_json
from sound import QUACK

# ----------- Constants ----------
HTTP_HOST = "0.0.0.0"       # listen on every network interface, not just the Pi itself
HTTP_PORT = 5000
TOPICS = "duckmopper/#"


class Dashboard:
    def __init__(self):
        # topic -> {"payload": parsed JSON or plain text, "ts": time.time()}
        # Written by the MQTT thread, read by Flask
        self.latest = {}
        # How many objects node 1 has seen. A count, not just the latest message, so
        # the page (polling once a second) quacks once per object even if two come close.
        self.objects = 0

        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message

        self.app = Flask(__name__)
        self.app.add_url_rule("/", view_func=lambda: PAGE)
        self.app.add_url_rule("/api/state", view_func=self.api_state)
        self.app.add_url_rule("/api/cmd", view_func=self.api_cmd, methods=["POST"])
        self.app.add_url_rule("/quack.mp3", "quack", lambda: send_file(QUACK))
        logging.getLogger("werkzeug").setLevel(logging.WARNING)    # no log line per poll

    def start(self):
        """Starts MQTT and the web server in the background."""
        self.client.connect_async(MQTT_HOST, MQTT_PORT)
        self.client.loop_start()
        threading.Thread(target=self.app.run, daemon=True, kwargs={
            "host": HTTP_HOST, "port": HTTP_PORT, "use_reloader": False}).start()
        print(f"dashboard: http://<pi's IP>:{HTTP_PORT}")

    def stop(self):
        self.client.loop_stop()
        self.client.disconnect()

    def on_connect(self, client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            print(f"dashboard: MQTT connect failed: {reason_code}")
            return
        client.subscribe(TOPICS)

    def on_message(self, client, userdata, msg):
        text = msg.payload.decode(errors="replace")
        try:
            payload = parse_json(text)
        except ValueError:
            payload = text      # "online", "start", nav log lines, ...
        self.latest[msg.topic] = {"payload": payload, "ts": time.time()}
        if msg.topic == TOPIC_NAV_OBJECT:
            self.objects += 1

    def api_state(self):
        return jsonify(now=time.time(), topics=dict(self.latest), objects=self.objects)

    def api_cmd(self):
        cmd = (request.get_json(silent=True) or {}).get("cmd")
        if cmd not in ("start", "stop"):
            return jsonify(error="cmd must be start or stop"), 400
        # Through navigation, so a start gets its safety check
        self.client.publish(TOPIC_NAV_CMD, cmd, qos=1)
        return jsonify(ok=True)


PAGE = """<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Duck Mopper</title>
<style>
  body { font-family: system-ui, sans-serif; margin: 1rem; background: #f4f4f4; color: #222; }
  .cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(220px, 1fr)); gap: 1rem; }
  .card { background: #fff; border-radius: 8px; padding: 1rem; box-shadow: 0 1px 3px #0002; }
  .card h2 { margin: 0 0 .5rem; font-size: 1.1rem; }
  .row { display: flex; justify-content: space-between; padding: .15rem 0; }
  .ok { color: #2e7d32; font-weight: 600; }
  .bad { color: #c62828; font-weight: 600; }
  .dim { color: #888; }
  button { font-size: 1.2rem; padding: .6rem 1.6rem; margin-right: .5rem; border: 0;
           border-radius: 6px; color: #fff; cursor: pointer; }
  #start { background: #2e7d32; }  #stop { background: #c62828; }  #sound { background: #555; }
  #log { min-height: 1.2em; }
  .banner { display: none; background: #c62828; color: #fff; font-size: 1.3rem;
           font-weight: 600; padding: .8rem 1rem; border-radius: 8px; margin-bottom: 1rem; }
</style></head>
<body>
<h1>Duck Mopper</h1>
<div><button id="start">Start</button><button id="stop">Stop</button><button id="sound">Sound: off</button></div>
<p id="log" class="dim"></p>
<div id="tiltoff" class="banner">Tilt check is OFF (--no-tilt-check): the robot can run without node 2</div>
<div id="alert" class="banner"></div>
<div class="cards" id="cards"></div>
<script>
const STALE_S = 3;          // nodes send every 0.5 s
const VISION_STALE_S = 10;  // CLIP is slow on a Pi
let data = {now: 0, topics: {}, objects: 0};

// Quack on this computer's speakers when node 1 sees an object. Browsers only allow
// sound after a click on the page, hence the Sound button.
const quack = new Audio("/quack.mp3");
let soundOn = false;
let lastObjects = null;     // null until the first poll, so opening the page doesn't quack
function playQuack() {
  quack.currentTime = 0;
  quack.play().catch(() => {});
}
document.getElementById("sound").onclick = e => {
  soundOn = !soundOn;
  e.target.textContent = `Sound: ${soundOn ? "on" : "off"}`;
  e.target.style.background = soundOn ? "#1565c0" : "#555";
  if (soundOn) playQuack();   // test quack, and unlocks sound in the browser
};
function checkObjects() {
  if (lastObjects !== null && data.objects > lastObjects && soundOn) playQuack();
  lastObjects = data.objects;
}

function get(topic, staleS = STALE_S) {
  const m = data.topics[topic];
  return m && data.now - m.ts <= staleS ? m.payload : null;
}
const num = (v, unit) => (typeof v === "number" ? v.toFixed(1) + unit : "–");
const errRow = m => ["Error", m.err ?? "none", m.err ? "bad" : "ok"];

// Online/offline row, then either "no data" or the rows built from fresh telemetry
function nodeRows(node, telemetryRows) {
  const online = data.topics[`duckmopper/${node}/status`]?.payload === "online";
  const t = get(`duckmopper/${node}/telemetry`);
  return [["Status", online ? "online" : "offline", online ? "ok" : "bad"],
          ...(t ? [...telemetryRows(t), errRow(t)] : [["Telemetry", "no data", "bad"]])];
}

function render() {
  const cards = [
    ["Node 1 (drive)", nodeRows("node1", t => [
      ["State", t.state, t.state === "STOPPED" ? "dim" : "ok"],
      ["Distance", t.dist_cm < 0 ? "no echo" : num(t.dist_cm, " cm")],
      ["Objects seen", data.objects]])],
    ["Node 2 (IMU / env)", nodeRows("node2", t => [
      ["Tilted", t.tilted ? "YES" : "no", t.tilted ? "bad" : "ok"],
      ["Pitch", num(t.pitch_deg, "°")], ["Roll", num(t.roll_deg, "°")],
      ["Temperature", num(t.temp_c, " °C")], ["Humidity", num(t.humidity_pct, " %")]])],
  ];

  const v = get("duckmopper/vision/spill", VISION_STALE_S);
  cards.push(["Camera", !v ? [["Camera", "no data", "bad"]] : v.err ? [errRow(v)] :
    [["Spill", v.spill ? "YES" : "no", v.spill ? "bad" : "ok"],
     ["Score", v.score.toFixed(2)], errRow(v)]]);

  // The ML result as an alert, not just a row
  const alert = document.getElementById("alert");
  alert.textContent = v?.spill ? `Spill detected (score ${v.score.toFixed(2)})` : "";
  alert.style.display = v?.spill ? "block" : "none";
  document.getElementById("tiltoff").style.display =
    data.topics["duckmopper/nav/tilt_check"]?.payload === "off" ? "block" : "none";

  const root = document.getElementById("cards");
  root.replaceChildren(...cards.map(([title, rows]) => {
    const card = document.createElement("div");
    card.className = "card";
    const h = document.createElement("h2");
    h.textContent = title;
    card.append(h);
    for (const [label, value, cls] of rows) {
      const row = document.createElement("div");
      row.className = "row";
      const a = document.createElement("span"), b = document.createElement("span");
      a.textContent = label;
      b.textContent = value;
      if (cls) b.className = cls;
      row.append(a, b);
      card.append(row);
    }
    return card;
  }));

  const log = data.topics["duckmopper/nav/log"];
  document.getElementById("log").textContent =
    log ? `${Math.round(data.now - log.ts)} s ago: ${log.payload}` : "";
}

async function poll() {
  try {
    data = await (await fetch("/api/state")).json();
    checkObjects();
    render();
  } catch (e) {
    document.getElementById("log").textContent = "can't reach the dashboard server";
  }
}

async function send(cmd) {
  await fetch("/api/cmd", {method: "POST", headers: {"Content-Type": "application/json"},
                           body: JSON.stringify({cmd})});
  setTimeout(poll, 300);
}
document.getElementById("start").onclick = () => send("start");
document.getElementById("stop").onclick = () => send("stop");
setInterval(poll, 1000);
poll();
</script>
</body></html>
"""


if __name__ == "__main__":
    # Test on its own (needs the broker running): open http://localhost:5000
    dash = Dashboard()
    dash.start()
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        pass
    finally:
        dash.stop()
