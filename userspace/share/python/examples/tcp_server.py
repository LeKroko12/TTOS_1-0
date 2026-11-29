# TTOS 1.0 Python TCP server example (/share/python/examples/tcp_server.py)
import socket


def main():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.bind(("", 8000))
    srv.listen(1)
    print("TCP-Server lauscht auf Port 8000 (Ctrl+C beendet)...")

    try:
        while True:
            conn, peer = srv.accept()
            print(f"Verbunden mit {peer[0]}:{peer[1]}")
            try:
                conn.sendall(b"Hallo von TTOS\n")
                buf = b""
                while True:
                    data = conn.recv(512)
                    if not data:
                        break
                    buf += data
                    while b"\n" in buf:
                        idx = buf.find(b"\n") + 1
                        line = buf[:idx]
                        buf = buf[idx:]
                        conn.sendall(line)
                if buf:
                    conn.sendall(buf)
            except OSError as exc:
                print(f"Verbindungsfehler: {exc}")
            finally:
                conn.close()
    finally:
        srv.close()


main()
