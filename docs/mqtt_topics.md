# MQTT topics and message formats

## Node 1 (drive)

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/node1/cmd` | to node 1 | `start`, `stop`, or `estop` | QoS 1, not retained. `stop` and `estop` do the same thing: wheels and scrubbers stop and stay stopped until `start`. |
| `duckmopper/node1/telemetry` | from node 1 | `{"node":"node1","uptime_ms":61234,"dist_cm":42.5,"state":"DRIVING","err":null}` | Every 500 ms. `dist_cm` is -1 and `err` is `"no_echo"` when there is no echo. |
| `duckmopper/node1/status` | from node 1 | `online` or `offline` | Retained. `offline` is the last-will message. |

`state` is one of `DRIVING`, `PAUSE_BEFORE_BACKUP`, `BACKUP`, `TURNING`, `PAUSE_AFTER_TURN`, `STOPPED`.

## Node 2 (IMU / environment)

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/node2/telemetry` | from node 2 | `{"node":"node2","uptime_ms":61234,"temp_c":22.5,"humidity_pct":41.0,"pitch_deg":1.2,"roll_deg":-0.4,"tilted":false,"err":null}` | Every 500 ms. A missing reading is `null`. `err` is `null`, `"imu_missing"`, `"bme_missing"`, or `"bme_read_fail"` (most serious first). |
| `duckmopper/node2/status` | from node 2 | `online` or `offline` | Retained. `offline` is the last-will message. |

On a tilt past 30° for 200 ms, node 2 publishes `estop` to `duckmopper/node1/cmd` itself. Sensors are checked once a second; one that's unplugged is reported in `err` and set up again when it's plugged back in.

`uptime_ms` is the node's own clock (time since boot). The Pi adds the real time when it logs the message.

## Pi

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/nav/cmd` | to navigation | `start` or `stop` | QoS 1. From the dashboard. `start` is refused if the robot is tilted or node 2 is silent. |
| `duckmopper/nav/log` | from navigation | text, e.g. `start refused, robot is tilted` | What navigation did and why. Shown on the dashboard. |
| `duckmopper/nav/object` | from navigation | `{"node":"nav","dist_cm":38.2}` | Once each time node 1 goes from `DRIVING` into its back-up-and-turn (it saw an object). The Pi plays `sounds/quack.mp3`, and the dashboard quacks on the laptop if its Sound button is on. |
| `duckmopper/vision/spill` | from vision | `{"node":"vision","spill":true,"score":0.73,"err":null}` | About every 0.5 s, plus however long CLIP takes. If the camera or model fails, `spill` and `score` are `null` and `err` says why. |

Navigation sends `estop` to node 1 if node 2 reports a tilt, reports `imu_missing`, or sends nothing for 2 s while node 1 is running. The gateway logs every `duckmopper/#` message to `duckmopper.db` (table `messages`: `ts`, `node`, `topic`, `payload`, `err`).
