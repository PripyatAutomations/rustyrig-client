//
// rrclient/gtk/gtk.notify.h:
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#if !defined(__rrclient_gtk_notify_h)
#define __rrclient_gtk_notify_h

#include <stdbool.h>
#ifdef RR_GTK_HAS_LIBNOTIFY
#include <libnotify/notify.h>
#endif

#ifdef RR_GTK_HAS_LIBNOTIFY
/* Backend-neutral urgency values; callers must not depend on libnotify headers. */
enum { RR_UI_NOTIFY_URGENCY_LOW=0, RR_UI_NOTIFY_URGENCY_NORMAL=1, RR_UI_NOTIFY_URGENCY_HIGH=2 };

extern bool ui_notify_init(void);
extern void ui_notify_fini(void);
extern bool ui_notify_message(const char *title, const char *message, int urgency, int timeout);
#endif

#endif
