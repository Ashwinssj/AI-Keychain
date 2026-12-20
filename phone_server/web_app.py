#!/usr/bin/env python3
"""Kept for old instructions: the dashboard is now the mobile app served by
note_taker_server.py on port 5000. Running this file starts that server."""

import asyncio

from note_taker_server import main

if __name__ == "__main__":
    print("web_app.py is merged into note_taker_server.py - starting the full server.")
    asyncio.run(main())
