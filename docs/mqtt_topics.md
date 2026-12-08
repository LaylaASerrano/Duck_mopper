# MQTT topics and message formats

## Node 1 (drive)

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/node1/cmd` | to node 1 | `start`, `stop`, or `estop` | QoS 1, not retained. `stop` and `estop` do the same thing: wheels and scrubbers stop and stay stopped until `start`. |
| `duckmopper/node1/telemetry` | from node 1 | `{"dist_cm":42.5,"state":"DRIVING"}` | Every 500 ms. `dist_cm` is -1 when there is no echo. |
| `duckmopper/node1/status` | from node 1 | `online` or `offline` | Retained. `offline` is the last-will message. |

`state` is one of `DRIVING`, `PAUSE_BEFORE_BACKUP`, `BACKUP`, `TURNING`, `PAUSE_AFTER_TURN`, `STOPPED`.

## Node 2 (IMU / environment)

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/node2/telemetry` | from node 2 | `{"temp_c":22.5,"humidity":41.0,"pitch":1.2,"roll":-0.4,"tilted":false}` | Every 500 ms. |
| `duckmopper/node2/status` | from node 2 | `online` or `offline` | Retained. `offline` is the last-will message. |

On a tilt past 30° for 200 ms, node 2 publishes `estop` to `duckmopper/node1/cmd` itself.

## Pi

| Topic | Direction | Payload | Notes |
|---|---|---|---|
| `duckmopper/nav/cmd` | to navigation | `start` or `stop` | QoS 1. From the dashboard. `start` is refused if the robot is tilted or node 2 is silent. |
| `duckmopper/nav/log` | from navigation | text, e.g. `start refused, robot is tilted` | What navigation did and why. Shown on the dashboard. |
| `duckmopper/vision/spill` | from vision | `{"spill":true,"score":0.73}` | About every 0.5 s, plus however long CLIP takes. |

Navigation sends `estop` to node 1 if node 2 reports a tilt or sends nothing for 2 s while node 1 is running. The gateway logs every `duckmopper/#` message to `duckmopper.db` (table `messages`: `ts`, `topic`, `payload`).
