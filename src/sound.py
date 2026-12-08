# Plays sounds on the Pi's speaker. Needs mpg123:  sudo apt install mpg123
import shutil
import subprocess
from pathlib import Path

SOUNDS_DIR = Path(__file__).resolve().parent.parent / "sounds"
QUACK = SOUNDS_DIR / "quack.mp3"

_player = None          # the mpg123 process that's playing, if any
_warned = False


def play(path=QUACK):
    """Start playing in the background and return right away.
    Skipped if a sound is still playing, so quacks don't pile up."""
    global _player, _warned
    if _player is not None and _player.poll() is None:
        return
    if shutil.which("mpg123") is None or not Path(path).exists():
        if not _warned:
            print(f"sound: can't play {path} (missing file, or run: sudo apt install mpg123)")
            _warned = True
        return
    _player = subprocess.Popen(["mpg123", "-q", str(path)],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


if __name__ == "__main__":
    # Speaker test:  python src/sound.py
    play()
    _player and _player.wait()
