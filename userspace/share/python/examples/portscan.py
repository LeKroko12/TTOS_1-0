# TTOS 1.0 Python TCP port scanner example (/share/python/examples/portscan.py)
import socket
import sys


def parse_ports(spec):
    ports = []
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            lo_s, hi_s = part.split("-", 1)
            lo = int(lo_s)
            hi = int(hi_s)
            if lo < 1 or hi > 65535 or lo > hi:
                raise ValueError("Ungueltiger Portbereich: " + part)
            for p in range(lo, hi + 1):
                ports.append(p)
        else:
            p = int(part)
            if p < 1 or p > 65535:
                raise ValueError("Ungueltiger Port: " + part)
            ports.append(p)
    return ports


def main():
    if len(sys.argv) < 2:
        print("Verwendung: python portscan.py <host> [ports]")
        sys.exit(2)

    host = sys.argv[1]
    port_spec = sys.argv[2] if len(sys.argv) >= 3 else "22,80,443,8080"
    ports = parse_ports(port_spec)
    ip = socket.gethostbyname(host)
    print(f"Scanne {host} ({ip})...")

    for port in ports:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.5)
        try:
            s.connect((ip, port))
            print(f"{port} offen")
        except OSError as exc:
            err = getattr(exc, "errno", None)
            if err is None and exc.args:
                err = exc.args[0]
            if err in (13, 100):
                raise
            print(f"{port} zu")
        finally:
            s.close()


main()
