#include "ttos.h"

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    const char* path = "/home/documents/log.txt";
    int64_t fd = ttos_open(path, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_APPEND);
    if (fd < 0) {
        printf("writer: Fehler beim Oeffnen von %s: %s (%lld)\n",
               path, ttos_strerror(fd), (long long)fd);
        return 1;
    }

    char line[128];
    int n = snprintf(line, sizeof(line),
                     "writer: Eintrag von pid=%u bei uptime=%llu ms\n",
                     ttos_getpid(),
                     (unsigned long long)ttos_uptime_ms());
    if (n < 0) {
        ttos_close((int)fd);
        return 1;
    }
    size_t len = strlen(line);
    int64_t wr = ttos_write((int)fd, line, len);
    int64_t crc = ttos_close((int)fd);

    if (wr != (int64_t)len || crc < 0) {
        int64_t err = (wr < 0) ? wr : crc;
        printf("writer: Schreibfehler: %s (%lld)\n", ttos_strerror(err), (long long)err);
        return 1;
    }

    printf("writer: Zeile an %s angehaengt.\n", path);
    return 0;
}
