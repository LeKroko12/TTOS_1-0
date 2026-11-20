# Console greeting example for TTOS MicroPython

name = input("Wie heisst du? ")
if not name:
    name = "Welt"
print("Hallo,", name, "- willkommen auf TTOS 1.0!")
