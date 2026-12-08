# Plays sounds on the Pi's speaker (NS4168 I2S amp, set up by scripts/setup_audio.sh).
# Needs mpg123:  sudo apt install mpg123
import shutil
import subprocess
from pathlib import Path

SOUNDS_DIR = Path(__file__).resolve().parent.parent / "sounds"
QUACK = SOUNDS_DIR / "quack.mp3"
VOLUME = 32768          # 0..32768; the I2S amp has no volume control, so turn it down here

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
    # -q: quiet, but errors (like no sound card) still print to the terminal
    _player = subprocess.Popen(["mpg123", "-q", "-f", str(VOLUME), str(path)],
                               stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    # Speaker test:  python src/sound.py
    print(f"sound: playing {QUACK}")
    play()
    if _player is None:
        raise SystemExit(1)
    if _player.wait() == 0:
        print("sound: done. Heard nothing? Check the amp wiring and run: aplay -l")
    else:
        print("sound: mpg123 failed (error above). Did you run scripts/setup_audio.sh and reboot?")
