/* Local RustyScript manager.
 * SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_GTK_SCRIPTS_H
#define RRCLIENT_GTK_SCRIPTS_H
void gtk_scripts_open(void);
void gtk_scripts_debug_open(void);
/* Open debugger with non-executing resource context, preserving typed input. */
void gtk_scripts_debug_open_context(const char *owner, const char *resource_id);
void gtk_scripts_macro_open(void);
void gtk_scripts_shutdown(void);
#endif
