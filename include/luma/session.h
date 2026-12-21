/* The graphical session: who starts whom, and the channels between them.
 *
 *   init (root)
 *     windowserver      owns the screen and the input devices
 *     authd             administrative operations (<base/system.h>)
 *     audiod            mixes the sound of all programs
 *     loginwindow       login and lock screens, starts the user's session
 *       luma            the desktop shell, runs as the user who logged in
 *         applications  started by the shell, also on behalf of each other
 *
 * Rights in the window server.  When it starts, the window server creates
 * LUMA_TOKENS (root, mode 0600), one line per token:
 *     <rights, decimal> <32 hex digits>
 * for the rights SHELL|LOCK (loginwindow), SHELL|CAPTURE (luma) and CAPTURE.
 * loginwindow reads the file and hands the second and third token to the shell
 * in LUMA_TOKEN and LUMA_CAPTURE_TOKEN.  The shell removes both from the
 * environment of the applications it starts; only applications that belong to
 * the system (root) and declare the capability "capture" get the third one as
 * their LUMA_TOKEN.
 *
 * Both sockets below are SOCK_SEQPACKET with one JSON object per packet; the
 * servers check the peer with SO_PEERCRED: only the session's user and root. */
#ifndef LUMA_SESSION_H
#define LUMA_SESSION_H

#define LUMA_TOKENS "/Temporary/run/windowserver.tokens"

/* Desktop shell, "%u" = uid.
 *   {"type": "notify", ...}                        see <base/system.h>
 *   {"type": "launch", "app": id, "files": [...]}  -> {"ok": true, "pid": n}
 *                                                  or {"ok": false, "error": s}
 *   {"type": "show", "what": "launcher" | "search" | "control" | "calendar" |
 *                            "about" | "power"}    -> {"ok": true}
 *   {"type": "status"} -> {"ok": true, "user": s, "since": unix time} */
#define LUMA_SHELL_SOCKET_FORMAT "/Temporary/run/shell-%u.sock"

/* loginwindow.
 *   {"op": "lock"}                   cover the screen, ask for the password
 *   {"op": "logout"}                 end the session (the shell has already
 *                                    asked the applications to quit)
 *   {"op": "restart"} {"op": "off"}  the same, then shut down
 *   {"op": "status"}                 -> {"ok": true, "user": s, "locked": b} */
#define LUMA_SESSION_SOCKET "/Temporary/run/session.sock"

/* Exit status of the shell with which it asks to be left alone: a normal
 * logout.  Any other end is a crash; loginwindow then starts it again, at most
 * three times a minute, and otherwise returns to the login screen. */
#define LUMA_SHELL_LOGOUT 0

#endif
