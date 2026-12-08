# Pi camera: grabs frames for the spill detector.
import time

from picamera2 import Picamera2

# ----------- Constants ----------
FRAME_SIZE = (640, 480)     # CLIP shrinks to 224x224 anyway, so bigger only costs time
FRAME_FORMAT = "BGR888"     # picamera2's "BGR888" gives arrays in RGB order, which PIL/CLIP want
WARMUP_S = 2.0              # let auto-exposure settle before the first real frame


class Camera:
    def __init__(self):
        self.cam = Picamera2()
        # Preview config, not still: stills reconfigure the sensor every shot and are slow
        self.cam.configure(self.cam.create_preview_configuration(
            main={"size": FRAME_SIZE, "format": FRAME_FORMAT}))

    def start(self):
        self.cam.start()
        time.sleep(WARMUP_S)

    def read(self):
        """One frame as a numpy array, shape (height, width, 3), RGB."""
        return self.cam.capture_array()

    def stop(self):
        self.cam.stop()
        self.cam.close()


if __name__ == "__main__":
    # Hardware test: save one frame. If test.jpg looks blue-tinted, swap
    # FRAME_FORMAT to "RGB888".
    from PIL import Image

    cam = Camera()
    cam.start()
    try:
        frame = cam.read()
        print("frame shape:", frame.shape)
        Image.fromarray(frame).save("test.jpg")
        print("Saved test.jpg")
    finally:
        cam.stop()
