/*
 * TTOS 1.0 - libttos <ctype.h> (spec rev 4 §10.5, owner kernel_core)
 * ASCII only. Declarations are compatible with ttos.h.
 */
#ifndef TTOS_LIBC_CTYPE_H
#define TTOS_LIBC_CTYPE_H

#ifdef __cplusplus
extern "C" {
#endif

int isdigit(int c);
int isalpha(int c);
int isalnum(int c);
int isspace(int c);
int isupper(int c);
int islower(int c);
int isxdigit(int c);
int isprint(int c);
int isgraph(int c);
int ispunct(int c);
int iscntrl(int c);
int toupper(int c);
int tolower(int c);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_CTYPE_H */
