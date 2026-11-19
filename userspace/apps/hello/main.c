#include "ttos.h"

int main(int argc, char** argv) {
    uint32_t pid = ttos_getpid();
    printf("Hallo von Ring 3! pid=%u\n", pid);
    for (int i = 0; i < argc; ++i) {
        printf("argv[%d]=%s\n", i, argv[i] ? argv[i] : "(null)");
    }
    return 0;
}
