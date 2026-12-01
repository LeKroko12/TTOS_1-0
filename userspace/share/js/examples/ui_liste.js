// TTOS 1.0 TT-UI example: List, Tabs, Menu Button, Confirm Dialog and Editor
import * as tt_ui from "tt_ui";

const win = new tt_ui.Window("TT-UI Liste & Editor", 540, 380, true);

const tabs = win.add_tabs(8, 8, 524, 330, ["Liste", "Editor"]);
tabs.set_anchor(tt_ui.ANCHOR_LEFT | tt_ui.ANCHOR_TOP | tt_ui.ANCHOR_RIGHT | tt_ui.ANCHOR_BOTTOM);

const lst = win.add_list(8, 8, 504, 240, [["Name", 220], ["Wert", 120], ["Hinweis", 140]]);
lst.set_parent(tabs, 0);
lst.set_anchor(tt_ui.ANCHOR_LEFT | tt_ui.ANCHOR_TOP | tt_ui.ANCHOR_RIGHT | tt_ui.ANCHOR_BOTTOM);
lst.add_row(["Alpha", "30", "erster Eintrag"], 1);
lst.add_row(["Beta", "10", "zweiter Eintrag"], 2);
lst.add_row(["Gamma", "20", "dritter Eintrag"], 3);

const status = win.add_label("Bereit", 8, 348);
status.set_anchor(tt_ui.ANCHOR_LEFT | tt_ui.ANCHOR_RIGHT | tt_ui.ANCHOR_BOTTOM);

const ed = win.add_editor(8, 8, 504, 280);
ed.set_parent(tabs, 1);
ed.set_anchor(tt_ui.ANCHOR_LEFT | tt_ui.ANCHOR_TOP | tt_ui.ANCHOR_RIGHT | tt_ui.ANCHOR_BOTTOM);
ed.set_language(tt_ui.LANG_JS);
ed.set_text("// Beispiel in JavaScript\nfunction hallo(name) {\n    console.log(\"Hallo\", name);\n}\n");

const mb = win.add_menu_button("Aktionen", 8, 256, 120, ["Sortieren", "Liste leeren..."], (idx) => {
    if (idx === 0) {
        lst.sort(1, true);
        status.set_text("Nach Wert sortiert");
    } else if (idx === 1) {
        win.confirm("Bestaetigung", "Alle Eintraege loeschen?", ["Abbrechen", "Loeschen"], (btn) => {
            if (btn === 1) {
                lst.clear();
                status.set_text("Liste geleert");
            } else {
                status.set_text("Abgebrochen");
            }
        });
    }
});
mb.set_parent(tabs, 0);
mb.set_anchor(tt_ui.ANCHOR_LEFT | tt_ui.ANCHOR_BOTTOM);

win.run();
