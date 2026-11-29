// Console greeting example for TTOS QuickJS (ASCII)

let name = ttos.readline("Name: ");
if (!name) {
    name = "Welt";
}
console.log("Hallo,", name, "- willkommen auf TTOS 1.0!");
