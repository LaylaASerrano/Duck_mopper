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

## Speaker (NS4168 I2S amp)

| Amp pin | Pi |
|---|---|
| VDD / VIN | 5 V (pin 2) |
| GND | GND (pin 6) |
| BCLK | GPIO 18 (pin 12) |
| LRCLK / WS | GPIO 19 (pin 35) |
| SDATA / DIN | GPIO 21 (pin 40) |

Speaker goes on the amp's two speaker outputs only (never to GND). Then, once:

```
bash scripts/setup_audio.sh     # installs mpg123, turns on I2S audio
sudo reboot
```

The Pi quacks (`sounds/quack.mp3`) when node 1 sees an object. Too loud: lower
`VOLUME` in `src/sound.py`.

## Test, one piece at a time

```
mosquitto_sub -v -t 'duckmopper/#'     # both nodes' telemetry should scroll by
python src/sound.py                    # plays sounds/quack.mp3 on the speaker
python src/camera.py                   # saves test.jpg
python src/detector.py                 # first run downloads CLIP (~600 MB)
python src/main.py                     # everything; dashboard at http://<pi's IP>:5000
python src/main.py --no-tilt-check     # same, but Start works without node 2 (testing only)
```
