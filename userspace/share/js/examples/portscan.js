// TTOS 1.0 JavaScript TCP port scanner example (/share/js/examples/portscan.js)
import * as socket from "socket";

function parse_ports(spec) {
    const ports = [];
    for (const raw of spec.split(",")) {
        const part = raw.trim();
        if (!part) {
            continue;
        }
        const dash = part.indexOf("-");
        if (dash >= 0) {
            const lo = parseInt(part.slice(0, dash), 10);
            const hi = parseInt(part.slice(dash + 1), 10);
            if (!Number.isInteger(lo) || !Number.isInteger(hi) || lo < 1 || hi > 65535 || lo > hi) {
                throw new Error("Ungueltiger Portbereich: " + part);
            }
            for (let p = lo; p <= hi; ++p) {
                ports.push(p);
            }
        } else {
            const p = parseInt(part, 10);
            if (!Number.isInteger(p) || p < 1 || p > 65535) {
                throw new Error("Ungueltiger Port: " + part);
            }
            ports.push(p);
        }
    }
    return ports;
}

function main() {
    if (scriptArgs.length < 2) {
        console.log("Verwendung: qjs portscan.js <host> [ports]");
        ttos.exit(2);
    }

    const host = scriptArgs[1];
    const spec = scriptArgs.length >= 3 ? scriptArgs[2] : "22,80,443,8080";
    const ports = parse_ports(spec);
    const ip = socket.resolve(host);
    console.log(`Scanne ${host} (${ip})...`);

    for (const port of ports) {
        try {
            const s = socket.connect(ip, port, 500);
            s.close();
            console.log(`${port} offen`);
        } catch (e) {
            if (e instanceof ttos.OSError && (e.code === -1 || e.code === -23 || e.code === -29)) {
                throw e;
            }
            console.log(`${port} zu`);
        }
    }
}

main();
