#!/usr/bin/env python3
"""
Servidor HTTP local para NX-SpeedTest (cero TLS, cero cuello de botella de ISP).
Permite medir el techo REAL de red de tu Nintendo Switch + NX-Realtek en LAN.

Uso:
  python3 tools/lan_speed_server.py --port 8088
"""
import argparse
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CHUNK_SIZE = 256 * 1024
PAYLOAD_CHUNK = os.urandom(CHUNK_SIZE)
DOWN_TOTAL_BYTES = 512 * 1024 * 1024  # 512 MB streaming


class SpeedHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, format, *args):
        pass

    def do_GET(self):
        if self.path.startswith("/ping"):
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.send_header("Connection", "keep-alive")
            self.end_headers()
            self.wfile.write(b"OK")
            return

        if self.path.startswith("/down"):
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(DOWN_TOTAL_BYTES))
            self.send_header("Connection", "close")
            self.end_headers()
            remaining = DOWN_TOTAL_BYTES
            try:
                while remaining > 0:
                    n = min(CHUNK_SIZE, remaining)
                    self.wfile.write(PAYLOAD_CHUNK[:n])
                    remaining -= n
            except (BrokenPipeError, ConnectionResetError):
                pass
            return

        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_POST(self):
        if self.path.startswith("/up"):
            length = int(self.headers.get("Content-Length", "0"))
            remaining = length
            try:
                while remaining > 0:
                    data = self.rfile.read(min(CHUNK_SIZE, remaining))
                    if not data:
                        break
                    remaining -= len(data)
            except (BrokenPipeError, ConnectionResetError):
                return
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"OK")
            return

        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8088)
    args = parser.parse_args()

    srv = ThreadingHTTPServer((args.host, args.port), SpeedHandler)
    print(f"NX-SpeedTest LAN server activo en http://{args.host}:{args.port}")
    print("Rutas: /ping | /down | /up  (Ctrl+C para salir)")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nServidor detenido.")


if __name__ == "__main__":
    main()
