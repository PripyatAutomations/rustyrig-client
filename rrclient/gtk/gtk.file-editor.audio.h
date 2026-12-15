/* SPDX-License-Identifier: GPL-2.0-only
 * Local audio device inventory and setup panel for the GTK client. */
#ifndef RRCLIENT_GTK_FILE_EDITOR_AUDIO_H
#define RRCLIENT_GTK_FILE_EDITOR_AUDIO_H
#include <gtk/gtk.h>
GtkWidget *rrclient_audio_setup_panel(void);
void gtk_client_audio_setup_open(void);
#endif
