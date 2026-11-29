// TT-UI TypeScript example from docs/GUI_AND_APPS.md section 2 (ASCII)
import * as tt_ui from "tt_ui";

const app: tt_ui.Window = new tt_ui.Window({ title: "Hallo TTOS", width: 360, height: 220 });
const label: tt_ui.Widget = app.add_label("Willkommen auf TTOS 1.0!", { x: 20, y: 30 });
const input_box: tt_ui.Widget = app.add_input({
    placeholder: "Ziel-IP eingeben...",
    x: 20,
    y: 70,
    width: 320,
});

app.add_button("Scan starten", {
    x: 20,
    y: 120,
    on_click: (): void => {
        label.set_text(`Pruefe Ziel: ${input_box.get_text()} ...`);
    },
});

app.run();
