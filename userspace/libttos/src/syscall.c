/* TTOS 1.0 - libttos syscall stubs, wrappers and error strings (spec rev 4 §10.3) */

#include "ttos.h"
#include "libc_internal.h"

int64_t ttos_syscall0(uint64_t nr) {
    int64_t ret = (int64_t)nr;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     :
                     : "memory");
    return ret;
}

int64_t ttos_syscall1(uint64_t nr, uint64_t a1) {
    int64_t ret = (int64_t)nr;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     : "D"(a1)
                     : "memory");
    return ret;
}

int64_t ttos_syscall2(uint64_t nr, uint64_t a1, uint64_t a2) {
    int64_t ret = (int64_t)nr;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     : "D"(a1), "S"(a2)
                     : "memory");
    return ret;
}

int64_t ttos_syscall3(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3) {
    int64_t ret = (int64_t)nr;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     : "D"(a1), "S"(a2), "d"(a3)
                     : "memory");
    return ret;
}

int64_t ttos_syscall4(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    int64_t ret = (int64_t)nr;
    register uint64_t r10 __asm__("r10") = a4;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     : "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                     : "memory");
    return ret;
}

int64_t ttos_syscall5(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    int64_t ret = (int64_t)nr;
    register uint64_t r10 __asm__("r10") = a4;
    register uint64_t r8 __asm__("r8") = a5;
    __asm__ volatile("int $0x80"
                     : "+a"(ret)
                     : "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                     : "memory");
    return ret;
}

/* ---- process ------------------------------------------------------------ */

_Noreturn void ttos_exit(int64_t code) {
    __ttos_stdio_flush();
    (void)ttos_syscall1(TTOS_SYS_EXIT, (uint64_t)code);
    for (;;) {
        __asm__ volatile("pause" ::: "memory");
    }
}

void ttos_yield(void) {
    (void)ttos_syscall0(TTOS_SYS_YIELD);
}

void ttos_sleep_ms(uint64_t ms) {
    (void)ttos_syscall1(TTOS_SYS_SLEEP_MS, ms);
}

uint32_t ttos_getpid(void) {
    return (uint32_t)ttos_syscall0(TTOS_SYS_GETPID);
}

uint64_t ttos_uptime_ms(void) {
    return (uint64_t)ttos_syscall0(TTOS_SYS_UPTIME_MS);
}

int64_t ttos_spawn(const char* path, const char* args) {
    size_t plen = path ? strlen(path) : 0;
    size_t alen = args ? strlen(args) : 0;
    return ttos_syscall4(TTOS_SYS_SPAWN, (uint64_t)(uintptr_t)path, plen,
                         (uint64_t)(uintptr_t)args, alen);
}

int64_t ttos_wait(uint32_t pid, int64_t* status, uint32_t flags) {
    return ttos_syscall3(TTOS_SYS_WAIT, pid, (uint64_t)(uintptr_t)status, flags);
}

int64_t ttos_kill(uint32_t pid) {
    return ttos_syscall1(TTOS_SYS_KILL, pid);
}

int64_t ttos_proc_list(ttos_proc_info_t* out, size_t max) {
    return ttos_syscall2(TTOS_SYS_PROC_LIST, (uint64_t)(uintptr_t)out, max);
}

int64_t ttos_sysinfo(ttos_sysinfo_t* out) {
    return ttos_syscall1(TTOS_SYS_SYSINFO, (uint64_t)(uintptr_t)out);
}

int64_t ttos_cap_request(uint64_t cap) {
    return ttos_syscall1(TTOS_SYS_CAP_REQUEST, cap);
}

void ttos_log(const char* msg) {
    if (!msg) {
        return;
    }
    (void)ttos_syscall2(TTOS_SYS_LOG, (uint64_t)(uintptr_t)msg, strlen(msg));
}

int64_t ttos_time(void) {
    return ttos_syscall0(TTOS_SYS_TIME);
}

void* ttos_mmap_anon(size_t len) {
    int64_t r = ttos_syscall1(TTOS_SYS_MMAP_ANON, len);
    if (r < 0) {
        return NULL;
    }
    return (void*)(uintptr_t)r;
}

/* ---- files -------------------------------------------------------------- */

int64_t ttos_open(const char* path, uint32_t flags) {
    size_t plen = path ? strlen(path) : 0;
    return ttos_syscall3(TTOS_SYS_OPEN, (uint64_t)(uintptr_t)path, plen, flags);
}

int64_t ttos_close(int fd) {
    return ttos_syscall1(TTOS_SYS_CLOSE, (uint64_t)(int64_t)fd);
}

int64_t ttos_read(int fd, void* buf, size_t len) {
    return ttos_syscall3(TTOS_SYS_READ, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)buf, len);
}

int64_t ttos_write(int fd, const void* buf, size_t len) {
    return ttos_syscall3(TTOS_SYS_WRITE, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)buf, len);
}

int64_t ttos_stat(const char* path, ttos_stat_t* out) {
    size_t plen = path ? strlen(path) : 0;
    return ttos_syscall3(TTOS_SYS_STAT, (uint64_t)(uintptr_t)path, plen, (uint64_t)(uintptr_t)out);
}

int64_t ttos_readdir(const char* path, ttos_dirent_t* out, size_t max, size_t start) {
    size_t plen = path ? strlen(path) : 0;
    return ttos_syscall5(TTOS_SYS_READDIR, (uint64_t)(uintptr_t)path, plen,
                         (uint64_t)(uintptr_t)out, max, start);
}

int64_t ttos_mkdir(const char* path) {
    size_t plen = path ? strlen(path) : 0;
    return ttos_syscall2(TTOS_SYS_MKDIR, (uint64_t)(uintptr_t)path, plen);
}

int64_t ttos_unlink(const char* path) {
    size_t plen = path ? strlen(path) : 0;
    return ttos_syscall2(TTOS_SYS_UNLINK, (uint64_t)(uintptr_t)path, plen);
}

int64_t ttos_rename(const char* from, const char* to) {
    size_t flen = from ? strlen(from) : 0;
    size_t tlen = to ? strlen(to) : 0;
    return ttos_syscall4(TTOS_SYS_RENAME, (uint64_t)(uintptr_t)from, flen,
                         (uint64_t)(uintptr_t)to, tlen);
}

int64_t ttos_readline(char* buf, size_t cap) {
    if (!buf || cap == 0) {
        return TTOS_ERR_INVAL;
    }
    __ttos_stdio_flush();
    size_t pos = 0;
    int got_any = 0;
    for (;;) {
        char c = 0;
        int64_t r = ttos_read(TTOS_FD_STDIN, &c, 1);
        if (r < 0) {
            return r;
        }
        if (r == 0) {
            buf[pos] = '\0';
            return got_any ? (int64_t)pos : 0;
        }
        got_any = 1;
        if (c == '\n') {
            buf[pos] = '\0';
            return (int64_t)pos;
        }
        if (c == '\r') {
            continue;
        }
        if (pos + 1 < cap) {
            buf[pos++] = c;
        }
    }
}

/* ---- windows ------------------------------------------------------------ */

int64_t ttos_win_create(const ttos_win_desc_t* desc, ttos_win_info_t* info) {
    return ttos_syscall2(TTOS_SYS_WIN_CREATE, (uint64_t)(uintptr_t)desc, (uint64_t)(uintptr_t)info);
}

int64_t ttos_win_present(int64_t handle, const ttos_rect_t* dirty) {
    return ttos_syscall2(TTOS_SYS_WIN_PRESENT, (uint64_t)handle, (uint64_t)(uintptr_t)dirty);
}

int64_t ttos_win_poll(int64_t handle, ttos_event_t* ev, int64_t timeout_ms) {
    return ttos_syscall3(TTOS_SYS_WIN_POLL, (uint64_t)handle, (uint64_t)(uintptr_t)ev,
                         (uint64_t)timeout_ms);
}

int64_t ttos_win_destroy(int64_t handle) {
    return ttos_syscall1(TTOS_SYS_WIN_DESTROY, (uint64_t)handle);
}

int64_t ttos_win_set_title(int64_t handle, const char* title) {
    size_t tlen = title ? strlen(title) : 0;
    return ttos_syscall3(TTOS_SYS_WIN_SET_TITLE, (uint64_t)handle,
                         (uint64_t)(uintptr_t)title, tlen);
}

/* ---- error strings (matching Vfs::strerror, spec rev 6 §5.4 & §10.3) ---- */

const char* ttos_strerror(int64_t err) {
    switch (err) {
        case TTOS_OK:              return "OK";
        case TTOS_ERR_PERM:        return "Zugriff verweigert";
        case TTOS_ERR_NOENT:       return "Datei existiert nicht";
        case TTOS_ERR_EXIST:       return "Datei existiert bereits";
        case TTOS_ERR_NOTDIR:      return "Kein Verzeichnis";
        case TTOS_ERR_ISDIR:       return "Ist ein Verzeichnis";
        case TTOS_ERR_NOSPC:       return "Kein Speicherplatz verfuegbar";
        case TTOS_ERR_LOCKED:      return "Dateisystem ist gesperrt";
        case TTOS_ERR_ROFS:        return "Dateisystem ist schreibgeschuetzt";
        case TTOS_ERR_INVAL:       return "Ungueltiges Argument";
        case TTOS_ERR_TOOBIG:      return "Datei oder Puffer zu gross";
        case TTOS_ERR_NOTEMPTY:    return "Verzeichnis ist nicht leer";
        case TTOS_ERR_IO:          return "Ein-/Ausgabefehler";
        case TTOS_ERR_NOMEM:       return "Nicht genug Arbeitsspeicher";
        case TTOS_ERR_BADF:        return "Ungueltiger Dateideskriptor";
        case TTOS_ERR_FAULT:       return "Ungueltiger Speicherzeiger";
        case TTOS_ERR_NOSYS:       return "Unbekannter Systemaufruf";
        case TTOS_ERR_SRCH:        return "Prozess nicht gefunden";
        case TTOS_ERR_LIMIT:       return "Ressourcenlimit erreicht";
        case TTOS_ERR_AGAIN:       return "Vorgang wuerde blockieren";
        case TTOS_ERR_TIMEOUT:     return "Zeitueberschreitung";
        case TTOS_ERR_NOEXEC:      return "Ungueltiges Programmformat";
        case TTOS_ERR_NAMETOOLONG: return "Pfad oder Name zu lang";
        case TTOS_ERR_NETDOWN:     return "Netzwerk nicht verfuegbar";
        case TTOS_ERR_CONNREFUSED: return "Verbindung abgelehnt";
        case TTOS_ERR_CONNRESET:   return "Verbindung zurueckgesetzt";
        case TTOS_ERR_NOTCONN:     return "Nicht verbunden";
        case TTOS_ERR_ADDRINUSE:   return "Port bereits belegt";
        case TTOS_ERR_UNREACH:     return "Ziel nicht erreichbar";
        case TTOS_ERR_BLOCKED:     return "Von der Firewall blockiert";
        default:                   return "Unbekannter Fehler";
    }
}
