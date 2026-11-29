# TTOS 1.0 Python HTTP GET example (/share/python/examples/http_get.py)
import socket
import sys


def main():
    if len(sys.argv) < 2:
        print("Verwendung: python http_get.py <host> [port=80] [pfad=/]")
        sys.exit(2)

    host = sys.argv[1]
    port = int(sys.argv[2]) if len(sys.argv) >= 3 else 80
    path = sys.argv[3] if len(sys.argv) >= 4 else "/"

    req = f"GET {path} HTTP/1.0\r\nHost: {host}\r\n\r\n".encode("utf-8")
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.settimeout(5)
        s.connect((host, port))
        s.sendall(req)

        received = bytearray()
        while len(received) < 8192:
            chunk = s.recv(min(1024, 8192 - len(received)))
            if not chunk:
                break
            received.extend(chunk)

    print(bytes(received).decode("utf-8", "replace"))


main()
