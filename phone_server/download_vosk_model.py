#!/usr/bin/env python3
"""
Download a Vosk speech-recognition model for the AI Keychain Note Taker.

Downloads vosk-model-small-en-us-0.15 (~40 MB, ~50 MB extracted) from the
official Alpha Cephei model server and unpacks it to ~/vosk-model-small-en-us-0.15.

Run once:
    python download_vosk_model.py

Then point VOSK_MODEL_DIR at that folder (the default) or set it in .env.
"""

import os
import tarfile
from pathlib import Path
from urllib.request import urlretrieve

MODEL_NAME = "vosk-model-small-en-us-0.15"
MODEL_URL = (
    f"https://alphacephei.com/vosk/models/{MODEL_NAME}.tar.gz"
)
OUT_DIR = Path(os.getenv("VOSK_MODEL_DIR",
                         os.path.expanduser(f"~/{MODEL_NAME}")))
TAR_PATH = Path(os.path.expanduser(f"~/{MODEL_NAME}.tar.gz"))


def main():
    if (OUT_DIR / "conf" / "model.conf").exists() or (OUT_DIR / "model.conf").exists():
        print(f"[model] already present at {OUT_DIR}")
        return

    print(f"[model] downloading {MODEL_NAME} (~40 MB) ...")
    print(f"[model] url: {MODEL_URL}")
    urlretrieve(MODEL_URL, str(TAR_PATH))
    print(f"[model] downloaded to {TAR_PATH}")

    print("[model] extracting ...")
    with tarfile.open(str(TAR_PATH), "r:gz") as tf:
        try:
            tf.extractall(path=str(OUT_DIR.parent), filter="data")
        except TypeError:  # Python < 3.12
            tf.extractall(path=str(OUT_DIR.parent))
    # tar extracts a top-level folder named MODEL_NAME
    extracted = OUT_DIR.parent / MODEL_NAME
    if extracted != OUT_DIR:
        extracted.rename(OUT_DIR)
    TAR_PATH.unlink(missing_ok=True)
    print(f"[model] model ready at {OUT_DIR}")
    print()
    print("Usage:")
    print(f'  export VOSK_MODEL_DIR="{OUT_DIR}"')
    print("  python note_taker_server.py")
    print()
    print("Or add to ~/.bashrc / .env:")
    print(f'  VOSK_MODEL_DIR={OUT_DIR}')


if __name__ == "__main__":
    main()
