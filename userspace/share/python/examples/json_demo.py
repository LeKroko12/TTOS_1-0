# JSON and RegExp demo for TTOS MicroPython (ASCII)
import json
import re

with open("/share/js/examples/data.json", "r") as f:
    items = json.load(f)

sorted_items = sorted(items, key=lambda entry: entry["name"])

print("Alle Eintraege (sortiert):")
for entry in sorted_items:
    print(f"  {entry['name']}: kind={entry['kind']} lang={entry['lang']} port={entry['port']}")

pattern = re.compile(r"^(runtime|example)$")
print("Gefiltert (runtime oder example):")
for entry in sorted_items:
    if pattern.match(entry["kind"]):
        print(f"  {entry['name']} ({entry['lang']})")
