#!/usr/bin/env bash
# AI Keychain phone server control:  ./run_server.sh {start|stop|restart|status|logs}
# Works on Linux and in Termux on Android.
set -u
cd "$(dirname "$0")"
PIDFILE=data/server.pid
LOG=data/stdout.log
mkdir -p data
PY=$(command -v python3 || command -v python)

running() { [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; }

start() {
  if running; then echo "already running (pid $(cat "$PIDFILE"))"; return 0; fi
  # Termux: keep the CPU awake so Android doesn't freeze the server with the screen off.
  command -v termux-wake-lock >/dev/null 2>&1 && termux-wake-lock
  if command -v setsid >/dev/null 2>&1; then
    setsid nohup "$PY" note_taker_server.py >"$LOG" 2>&1 </dev/null &
  else
    nohup "$PY" note_taker_server.py >"$LOG" 2>&1 </dev/null &
  fi
  echo $! >"$PIDFILE"
  sleep 2
  if running; then echo "started (pid $(cat "$PIDFILE"))"; tail -n 4 "$LOG"; else echo "failed to start:"; tail -n 20 "$LOG"; return 1; fi
}

stop() {
  if running; then kill "$(cat "$PIDFILE")"; sleep 1; echo "stopped"; else echo "not running"; fi
  rm -f "$PIDFILE"
  command -v termux-wake-unlock >/dev/null 2>&1 && termux-wake-unlock
  return 0
}

case "${1:-start}" in
  start) start ;;
  stop) stop ;;
  restart) stop; start ;;
  status) if running; then echo "running (pid $(cat "$PIDFILE"))"; else echo "stopped"; fi ;;
  logs) tail -n 50 -f data/server.log ;;
  *) echo "usage: $0 {start|stop|restart|status|logs}"; exit 2 ;;
esac
