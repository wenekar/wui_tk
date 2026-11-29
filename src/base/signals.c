/* Signal disposition helpers for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/platform.h"

#include <stddef.h>

#ifndef _WIN32

bool wui_tk_signal_ignore(int signo, struct sigaction *old) {
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    sigemptyset(&ignore.sa_mask);
    return sigaction(signo, &ignore, old) == 0;
}

void wui_tk_signal_restore(int signo, const struct sigaction *old) {
    sigaction(signo, old, NULL);
}

#else

bool wui_tk_signal_ignore(int signo, struct sigaction *old) {
    (void)signo;
    (void)old;
    return false;
}

void wui_tk_signal_restore(int signo, const struct sigaction *old) {
    (void)signo;
    (void)old;
}

#endif
