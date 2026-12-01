# TTOS 1.0 Python clipboard example (/share/python/examples/clip.py)
import sys
import ttos


def main():
    if len(sys.argv) < 2:
        print(ttos.clipboard_get())
    else:
        ttos.clipboard_set(" ".join(sys.argv[1:]))


main()
