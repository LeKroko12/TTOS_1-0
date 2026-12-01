// TTOS 1.0 JavaScript clipboard example (/share/js/examples/clip.js)

function main() {
    if (scriptArgs.length < 2) {
        console.log(ttos.clipboard_get());
    } else {
        ttos.clipboard_set(scriptArgs.slice(1).join(" "));
    }
}

main();
