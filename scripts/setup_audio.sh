#!/bin/bash
# One-time Pi setup for the NS4168 I2S amp (wiring in README.md).
# Run on the Pi from the repo root:  bash scripts/setup_audio.sh   then reboot.
# Safe to run more than once.
set -e

CONFIG=/boot/firmware/config.txt            # Bookworm and later
[ -f "$CONFIG" ] || CONFIG=/boot/config.txt # older Raspberry Pi OS

sudo apt install -y mpg123

sudo cp "$CONFIG" "$CONFIG.bak"
echo "Backed up $CONFIG to $CONFIG.bak"

# Built-in headphone audio off, so the amp is the only sound card
sudo sed -i 's/^dtparam=audio=on/dtparam=audio=off/' "$CONFIG"
# HDMI audio off too
sudo sed -i '/^dtoverlay=vc4-kms-v3d/{/noaudio/!s/$/,noaudio/}' "$CONFIG"

# Sound out of the I2S pins (GPIO 18, 19, 21). The NS4168 needs no setup from the
# Pi, so the generic hifiberry-dac driver works for it.
if ! grep -q '^dtoverlay=hifiberry-dac' "$CONFIG"; then
    # [all] so it applies whatever model section the file ends in
    printf '\n[all]\n# Duck Mopper: NS4168 I2S amp\ndtparam=audio=off\ndtoverlay=hifiberry-dac\n' \
        | sudo tee -a "$CONFIG" > /dev/null
fi

echo "Done. Reboot (sudo reboot), then check:"
echo "  aplay -l              # should show snd_rpi_hifiberry_dac"
echo "  python src/sound.py   # should quack"
