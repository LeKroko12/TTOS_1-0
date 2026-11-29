// Async/Promise/Timer execution order demo for TTOS QuickJS (ASCII)

function delay(ms, value) {
    return new Promise((resolve) => {
        setTimeout(() => resolve(value), ms);
    });
}

async function run_demo() {
    const order = [];

    console.log("1. Synchroner Start");
    order.push("sync-1");

    setTimeout(() => {
        console.log("4. setTimeout(..., 0) Makrotask");
        order.push("timeout-0");
    }, 0);

    Promise.resolve().then(() => {
        console.log("3. Promise.then Mikrotask");
        order.push("microtask");
    });

    order.push("sync-2");
    console.log("2. Synchrones Ende (vor await)");

    const r1 = await delay(20, "A");
    const r2 = await delay(10, "B");
    order.push(`await:${r1}+${r2}`);
    console.log("5. Nach await:", r1, r2);

    const both = await Promise.all([delay(15, 1), delay(5, 2)]);
    order.push(`all:${both.join(",")}`);
    console.log("6. Promise.all:", both);
    console.log("Reihenfolge:", order.join(" -> "));
}

run_demo();
