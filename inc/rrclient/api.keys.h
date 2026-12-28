/* SPDX-License-Identifier: GPL-2.0-only
 * Per-user API credentials; separate from client.db and portable settings.
 * Values are private to the local client, never broadcast to remote hosts. */
#ifndef RRCLIENT_API_KEYS_H
#define RRCLIENT_API_KEYS_H
#include <glib.h>
G_BEGIN_DECLS
gboolean rrclient_api_key_valid_id(const char *id);
gchar *rrclient_api_key_get(const char *id);
gboolean rrclient_api_key_set(const char *id,const char *value,GError **error);
gboolean rrclient_api_key_remove(const char *id,GError **error);
/* Free with g_strfreev(). Never includes credential values. */
gchar **rrclient_api_key_list(void);
G_END_DECLS
#endif
