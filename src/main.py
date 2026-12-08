# Entry point on the Pi: starts the gateway, dashboard, vision, and navigation.
# Run from the repo root:  python src/main.py
# Without node 2 (bench testing):  python src/main.py --no-tilt-check
import argparse
import json
import threading

from camera import Camera
from dashboard import Dashboard
from detector import SPILL_THRESHOLD, SpillDetector
from gateway import Gateway
from navigation import Navigator

TOPIC_SPILL = "duckmopper/vision/spill"
VISION_INTERVAL_S = 0.5     # one CLIP check every this long (each takes a while on a Pi)


def vision_loop(client, stop):
    """Camera -> CLIP -> publish the result. Runs in its own thread."""
    def publish(spill, score, err=None):
        client.publish(TOPIC_SPILL, json.dumps(
            {"node": "vision", "spill": spill, "score": score, "err": err}))

    try:
        det = SpillDetector()   # slow: loads the model
        cam = Camera()
        cam.start()
    except Exception as e:
        # No camera / no model: keep reporting it so the dashboard shows why
        print(f"vision: can't start: {e}")
        while not stop.wait(5):
            publish(None, None, f"start failed: {e}")
        return

    was_spill = False
    try:
        while not stop.is_set():
            try:
                score = det.spill_score(cam.read())
            except Exception as e:
                print(f"vision: frame failed: {e}")
                publish(None, None, f"frame failed: {e}")
                stop.wait(1)
                continue
            spill = score > SPILL_THRESHOLD
            publish(spill, round(score, 2))
            if spill != was_spill:
                print(f"vision: {'SPILL' if spill else 'clear'} ({score:.2f})")
                was_spill = spill
            stop.wait(VISION_INTERVAL_S)
    finally:
        cam.stop()


def main():
    gateway = Gateway()
    gateway.start()

    parser = argparse.ArgumentParser()
    parser.add_argument("--no-tilt-check", action="store_true",
                        help="let the robot run without node 2 (tilt sensor). Testing only.")
    args = parser.parse_args()

    nav = Navigator(tilt_check=not args.no_tilt_check)
    stop = threading.Event()
    # Shares nav's MQTT client (publish is thread-safe); daemon so a crash here
    # can't keep the program alive
    vision = threading.Thread(target=vision_loop, args=(nav.client, stop), daemon=True)
    vision.start()

    dashboard = Dashboard()
    dashboard.start()

    try:
        nav.run()               # blocks until Ctrl+C, then stops the robot
    finally:
        stop.set()
        vision.join(timeout=5)
        dashboard.stop()
        gateway.stop()


if __name__ == "__main__":
    main()
