#!/data/data/com.termux/files/usr/bin/bash
# AI Keychain — run the phone server on Android (Termux), so the keychain works
# anywhere with just your phone's hotspot.
#
# On the phone, in Termux (phone on the same Wi-Fi as the laptop server):
#     curl -fsSL http://<laptop-ip>:5000/setup/termux.sh | bash
# Re-running it updates the code and keeps your notes, chat and API key.
set -e

SRC="${AIKC_SOURCE:-__SOURCE__}"          # filled in by the server that hands out this script
DEST="$HOME/ai-keychain"

echo "== AI Keychain phone server setup =="
echo "[1/5] Termux packages (python, build tools for cffi)"
pkg update -y >/dev/null
pkg install -y python libffi clang make pkg-config openssl termux-tools >/dev/null

echo "[2/5] Server code from $SRC"
mkdir -p "$DEST"
curl -fsSL "$SRC/setup/bundle.tar.gz" | tar -xz -C "$DEST"
cd "$DEST/phone_server"
chmod +x run_server.sh

echo "[3/5] Python packages (a few minutes the first time)"
pip install --disable-pip-version-check -q websockets flask requests python-dotenv vosk-termux

echo "[4/5] Offline speech model (~40 MB, once)"
python download_vosk_model.py

echo "[5/5] Start automatically whenever Termux opens"
LINE='[ -x "$HOME/ai-keychain/phone_server/run_server.sh" ] && "$HOME/ai-keychain/phone_server/run_server.sh" start >/dev/null 2>&1'
touch "$HOME/.bashrc"
grep -qF "ai-keychain/phone_server/run_server.sh" "$HOME/.bashrc" || echo "$LINE" >> "$HOME/.bashrc"

./run_server.sh restart
echo
echo "Done. The server runs on this phone now."
echo "  1. Turn on the hotspot (2.4 GHz band) - the keychain joins it and finds this phone."
echo "  2. Open the AI Keychain app > Settings > Switch server, and add your NVIDIA API key."
echo "  3. Android: Settings > Apps > Termux > Battery > No restrictions (keeps it running)."
