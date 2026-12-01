// Async TCP echo example for TTOS QuickJS (connect_async + recv_async)
// Usage: qjs /share/js/examples/async_echo.js <host> <port>
import * as socket from "socket";

function bytes_to_str(u8) {
    let s = "";
    for (let i = 0; i < u8.length; ++i) {
        s += String.fromCharCode(u8[i]);
    }
    return s;
}

async function main() {
    if (scriptArgs.length < 3) {
        console.log("Verwendung: qjs /share/js/examples/async_echo.js <host> <port>");
        ttos.exit(2);
    }
    const host = scriptArgs[1];
    const port = parseInt(scriptArgs[2], 10);
    if (!Number.isInteger(port) || port < 1 || port > 65535) {
        console.log("Ungueltiger Port");
        ttos.exit(2);
    }

    const sock = await socket.connect_async(host, port, 10000);
    const banner = await sock.recv_async(128, 3000);
    if (banner !== null) {
        console.log("Banner:", bytes_to_str(banner).trim());
    }

    const msg = "Hallo von TTOS async_echo\n";
    await sock.send_async(msg, 3000);
    const reply = await sock.recv_async(128, 3000);
    if (reply !== null) {
        console.log("Echo:", bytes_to_str(reply).trim());
    }
    sock.close();
}

main().catch((err) => {
    console.error("Fehler:", err);
    ttos.exit(1);
});
