#!/bin/bash
# Serve nugsurf test pages on the LAN for the Mac SE / emulator.
cd "$(dirname "$0")"
PORT=${1:-8080}
IP=$(ipconfig getifaddr en0 2>/dev/null || ipconfig getifaddr en1 2>/dev/null || echo "YOUR_LAN_IP")
echo "nugsurf test pages:"
echo "  http://$IP:$PORT/"
echo "  http://$IP:$PORT/scroll.html"
echo "  http://$IP:$PORT/gallery.html"
echo "  http://$IP:$PORT/limits.html"
echo
echo "In nugsurf: Cmd-L, paste one of those URLs, Return."
echo "Ctrl-C to stop."
exec python3 -m http.server "$PORT" --bind 0.0.0.0
