# TT-UI example from docs/GUI_AND_APPS.md section 2 (ASCII)
import tt_ui

app = tt_ui.Window(title="Hallo TTOS", width=360, height=220)
label = app.add_label("Willkommen auf TTOS 1.0!", x=20, y=30)
input_box = app.add_input(placeholder="Ziel-IP eingeben...", x=20, y=70, width=320)


def on_click():
    label.set_text(f"Pruefe Ziel: {input_box.get_text()} ...")


app.add_button("Scan starten", x=20, y=120, on_click=on_click)
app.run()
