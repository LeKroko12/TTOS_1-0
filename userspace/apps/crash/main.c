#include "ttos.h"

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    puts("crash: schreibe nach Adresse 0...");
    volatile uint64_t* bad = (volatile uint64_t*)0;
    *bad = 0xDEADBEEFULL;
    return 1;
}
