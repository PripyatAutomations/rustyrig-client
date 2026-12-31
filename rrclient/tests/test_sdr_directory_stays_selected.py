#!/usr/bin/env python3
"""The SDR directory must remain selected through local SDR tab lifecycle."""
from pathlib import Path

root=Path(__file__).resolve().parents[2]
directory=(root/"rrclient/gtk/gtk.receiver-directory.c").read_text()
chat=(root/"rrclient/gtk/gtk.chat.c").read_text()
assert '"rr-sdr-directory-page"' in directory
assert 'if (select && !strcmp(room, "&local-sdr"))' in chat
assert 'g_object_get_data(G_OBJECT(current),"rr-sdr-directory-page")' in chat
assert 'if(current && g_object_get_data' in chat
assert 'gtk_chat_room_remove_internal(tab->room,TRUE);' in chat
assert 'if (!explicit_close && !g_ascii_strcasecmp(room,"&local-sdr"))' in chat
assert 'gtk_chat_room_remove_internal(room,FALSE);' in chat
assert 'GtkWidget *selected=gtk_notebook_get_nth_page' in chat
assert 'gtk_notebook_page_num(notebook,selected)' in chat
print("SDR directory navigation preservation: PASS")
