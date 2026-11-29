# TTOS 1.0 Python AI host bridge example (/share/python/examples/ai_frage.py)
import sys
import ttos


def main():
    if len(sys.argv) < 2:
        print("Verwendung: python ai_frage.py <frage ...>")
        sys.exit(2)

    prompt = " ".join(sys.argv[1:])
    ans = ttos.ai_ask(prompt)
    print(ans)


main()
