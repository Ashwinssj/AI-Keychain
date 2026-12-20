"""AI Keychain phone server package.

Modules
-------
config      settings loaded from ``phone_server/.env`` (reloadable at runtime)
llm         NVIDIA chat-completions client (thinking disabled, OLED-safe output)
stt         offline Vosk speech-to-text with level normalisation
store       JSON-backed notes and chat history (thread-safe)
hub         shared runtime state: device session, app clients, event log
device_ws   WebSocket protocol spoken by the XIAO ESP32C3 keychain
app_ws      live WebSocket channel used by the mobile app
discovery   UDP responder so the keychain can find this server by itself
web         Flask REST API + mobile app (PWA) static files
"""

__version__ = "2.0.0"
