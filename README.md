# Duck Mopper

## ESP32s (both nodes)

1. Copy `src/secrets.example.h` to `src/secrets.h` in **both** `firmware/node1_drive` and
   `firmware/node2_imu_env`. Fill in the WiFi name/password (2.4 GHz only, ESP32s can't
   see 5 GHz) and the Pi's IP address. Without `secrets.h` a node runs with MQTT off.
2. Give the Pi a fixed IP (DHCP reservation in the router), or the nodes lose it on reboot.
3. Flash each node: `pio run -t upload`, then `pio device monitor` and look for `MQTT connected`.

## Pi (64-bit Raspberry Pi OS)

```
sudo apt install mosquitto mosquitto-clients python3-picamera2 mpg123
sudo cp mosquitto.conf /etc/mosquitto/conf.d/duckmopper.conf
sudo systemctl restart mosquitto

python3 -m venv --system-site-packages .venv
source .venv/bin/activate
pip install -r requirements.txt
```

## Test, one piece at a time

```
mosquitto_sub -v -t 'duckmopper/#'     # both nodes' telemetry should scroll by
python src/sound.py                    # plays sounds/quack.mp3 on the speaker
python src/camera.py                   # saves test.jpg
python src/detector.py                 # first run downloads CLIP (~600 MB)
python src/main.py                     # everything; dashboard at http://<pi's IP>:5000
```
