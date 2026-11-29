// TTOS 1.0 JavaScript AI host bridge example (/share/js/examples/ai_frage.js)

function main() {
    if (scriptArgs.length < 2) {
        console.log("Verwendung: qjs ai_frage.js <frage ...>");
        ttos.exit(2);
    }

    const prompt = scriptArgs.slice(1).join(" ");
    const ans = ttos.ai_ask(prompt);
    console.log(ans);
}

main();
