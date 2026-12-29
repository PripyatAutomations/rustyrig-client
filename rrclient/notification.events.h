// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRCLIENT_NOTIFICATION_EVENTS_H
#define RRCLIENT_NOTIFICATION_EVENTS_H
/* Local event bus request for desktop notifications.
 * JSON payload: {"title":"...","body":"...","id":"...","source":"script|core"}
 * Events remain visible to subscribers; builtin core listener presents them.
 * IDs replace prior notifications; no shell evaluation and no remote relay.
 */
#define RRCLIENT_DESKTOP_NOTIFICATION_EVENT "client.desktop.notification.request"
#endif
