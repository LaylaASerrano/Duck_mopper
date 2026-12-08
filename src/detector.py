# CLIP: scores how likely a camera frame shows a spill on the floor.
# Zero-shot, so no training: it compares the frame against the text labels below.
import torch
from PIL import Image
from transformers import CLIPModel, CLIPProcessor

# ----------- Constants ----------
MODEL_NAME = "openai/clip-vit-base-patch32"     # ~600 MB download on first run, cached after
LABELS = ["a photo of a liquid spill on the floor",
          "a photo of a puddle of water on the floor",
          "a photo of a clean dry floor"]
SPILL_LABELS = 2            # the first N labels count as "spill"
SPILL_THRESHOLD = 0.6       # spill score above this = spill


class SpillDetector:
    def __init__(self):
        self.model = CLIPModel.from_pretrained(MODEL_NAME).eval()
        self.proc = CLIPProcessor.from_pretrained(MODEL_NAME)

    def spill_score(self, frame) -> float:
        """0..1, how much CLIP thinks the RGB frame matches the spill labels."""
        inputs = self.proc(text=LABELS, images=Image.fromarray(frame),
                           return_tensors="pt", padding=True)
        with torch.no_grad():
            probs = self.model(**inputs).logits_per_image.softmax(dim=1)[0]
        return probs[:SPILL_LABELS].sum().item()


if __name__ == "__main__":
    # Hardware test: camera + CLIP in a loop, prints each result and how long it took
    import time
    from camera import Camera

    det = SpillDetector()
    cam = Camera()
    cam.start()
    try:
        while True:
            t0 = time.monotonic()
            score = det.spill_score(cam.read())
            print("SPILL" if score > SPILL_THRESHOLD else "clear",
                  f"{score:.2f}  ({time.monotonic() - t0:.2f} s)")
    except KeyboardInterrupt:
        pass
    finally:
        cam.stop()
