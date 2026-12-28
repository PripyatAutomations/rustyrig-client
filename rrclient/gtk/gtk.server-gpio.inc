/* SPDX-License-Identifier: GPL-2.0-only
 * Server-owned GPIO device inventory/Properties editor.
 * No local libgpiod access: all operations use the selected profile. */
#include "gtk.server-gpio.model.h"
#include "gtk.server-gpio.paint.h"
static char srvgpio_profile[128];
static char srvgpio_preferred_chip[256];
static gboolean srvgpio_refreshing;
static gboolean srvgpio_send(const char *action,const char *text);
static guint srvgpio_status_timer;
static gboolean srvgpio_status_tick(gpointer unused) {
   (void)unused;
   if (audio_canvas && gtk_widget_get_mapped(audio_canvas) &&
       *audio_profile && !g_strcmp0(audio_profile,selected()) &&
       !srvgpio_refreshing && srvgpio_model.blocks && srvgpio_model.blocks->len)
      (void)srvgpio_send("gpio-status","");
   return G_SOURCE_CONTINUE;
}

static gboolean srvgpio_send(const char *action,const char *text) {
   if (!*audio_profile || g_strcmp0(audio_profile,selected())) return FALSE;
   return routing_admin_command_event(audio_status,audio_profile,action,text?text:"",NULL,NULL);
}
static void srvgpio_refresh(void) {
   if (srvgpio_send("gpio-list",""))
      srvgpio_refreshing=TRUE;
}
static gboolean srvgpio_result(const char *action,dict *row,const char *profile) {
   if (g_strcmp0(profile,audio_profile) || g_strcmp0(selected(),audio_profile)) return TRUE;
   if (!g_strcmp0(action,"begin")) {
      g_strlcpy(srvgpio_profile,profile,sizeof(srvgpio_profile));
      srvgpio_model_apply(action,row);
   } else if (!g_strcmp0(action,"status-end")) {
      if (audio_canvas) gtk_widget_queue_draw(audio_canvas);
   } else if (!g_strcmp0(action,"end")) {
      srvgpio_refreshing=FALSE;
      if (audio_status && !dict_get_bool(row,"available",FALSE))
         audio_status_set("Server GPIO provider not installed or unavailable");
      audio_size_canvas();
      audio_place_new_gpio_if_ready();
   } else if (!g_strcmp0(action,"changed") || !g_strcmp0(action,"queued")) {
      srvgpio_refresh();
   } else {
      srvgpio_model_apply(action,row);
   }
   return TRUE;
}
static void srvgpio_fill_lines(GtkComboBox *box,gpointer lines_combo) {
   GtkComboBoxText *lines=GTK_COMBO_BOX_TEXT(lines_combo);
   gtk_combo_box_text_remove_all(lines);
   const gchar *chip=gtk_combo_box_get_active_id(box);
   if (!chip) return;
   for (guint i=0;srvgpio_model.lines && i<srvgpio_model.lines->len;i++) {
      const srvgpio_line_t *item=g_ptr_array_index(srvgpio_model.lines,i);
      if (strcmp(chip,item->chip)) continue;
      gchar *id=g_strdup_printf("%u",item->offset);
      gchar *label=g_strdup_printf("%u  %s%s%s",item->offset,item->name,
                   item->used?"  BUSY ":"",item->used?item->consumer:"");
      if (!item->used) gtk_combo_box_text_append(lines,id,label);
      g_free(label);g_free(id);
   }
   gtk_combo_box_set_active(GTK_COMBO_BOX(lines),0);
}
/* The kernel GPIO chip offset is the authoritative electrical identity.
 * Never present it as a Raspberry Pi header/BCM pin number: those layouts
 * require an explicit board mapping rather than an unsafe guess. */
typedef struct {
   GtkGrid *grid;
   GtkComboBoxText *selection;
} srvgpio_pin_picker_t;
static void srvgpio_pin_selected(GtkToggleButton *button,gpointer user) {
   srvgpio_pin_picker_t *picker=user;
   if (!gtk_toggle_button_get_active(button)) return;
   const char *offset=g_object_get_data(G_OBJECT(button),"gpio-line-offset");
   if (offset)
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(picker->selection),offset);
}
static void srvgpio_pin_picker_refresh(GtkComboBox *combo,gpointer user) {
   srvgpio_pin_picker_t *picker=user;
   const char *chip=gtk_combo_box_get_active_id(combo);
   GList *children=gtk_container_get_children(GTK_CONTAINER(picker->grid));
   for (GList *p=children;p;p=p->next) gtk_widget_destroy(GTK_WIDGET(p->data));
   g_list_free(children);
   gtk_combo_box_text_remove_all(picker->selection);
   if (!chip) return;
   GSList *group=NULL;
   guint ordinal=0;
   gboolean picked=FALSE;
   for (guint i=0;srvgpio_model.lines && i<srvgpio_model.lines->len;i++) {
      const srvgpio_line_t *line=g_ptr_array_index(srvgpio_model.lines,i);
      if (strcmp(chip,line->chip)) continue;
      char *offset=g_strdup_printf("%u",line->offset);
      char *text=g_strdup_printf("GPIO %u\n%s%s",line->offset,
                 line->name[0]?line->name:"(unnamed)",
                 line->used?"\nBUSY":"");
      GtkWidget *button=gtk_radio_button_new_with_label(group,text);
      group=gtk_radio_button_get_group(GTK_RADIO_BUTTON(button));
      gtk_button_set_relief(GTK_BUTTON(button),GTK_RELIEF_NONE);
      gtk_widget_set_tooltip_text(button,line->used ?
          (line->consumer[0]?line->consumer:"Line already claimed") :
          "Available kernel GPIO line; click to select");
      gtk_widget_set_sensitive(button,!line->used);
      gtk_widget_set_hexpand(button,TRUE);
      gtk_widget_set_size_request(button,118,66);
      g_object_set_data_full(G_OBJECT(button),"gpio-line-offset",g_strdup(offset),g_free);
      gtk_grid_attach(picker->grid,button,(gint)(ordinal%4u),(gint)(ordinal/4u),1,1);
      ordinal++;
      if (!line->used) {
         char *label=g_strdup_printf("GPIO %u (%s)",line->offset,line->name);
         gtk_combo_box_text_append(picker->selection,offset,label);
         g_free(label);
         g_signal_connect(button,"toggled",G_CALLBACK(srvgpio_pin_selected),picker);
         if (!picked) {
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(picker->selection),offset);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button),TRUE);
            picked=TRUE;
         }
      }
      g_free(text);
      g_free(offset);
   }
   if (!ordinal) {
      GtkWidget *empty=gtk_label_new("No GPIO lines reported for this chip");
      gtk_grid_attach(picker->grid,empty,0,0,4,1);
   }
   gtk_widget_show_all(GTK_WIDGET(picker->grid));
}
static void srvgpio_output_direction_changed(GtkToggleButton *output,gpointer selector) {
   GtkWidget *bias=GTK_WIDGET(selector);
   const gboolean is_output=gtk_toggle_button_get_active(output);
   gtk_widget_set_sensitive(bias,!is_output);
   if (is_output) gtk_combo_box_set_active_id(GTK_COMBO_BOX(bias),"0");
}
static void srvgpio_dialog(const char *klass,const srvgpio_block_t *existing) {
   srvgpio_block_t snapshot={0};
   if(existing) {snapshot=*existing;existing=&snapshot;}
   if (!*audio_profile || g_strcmp0(audio_profile,selected())) return;
   if (!srvgpio_model.chips || !srvgpio_model.chips->len) {
      srvgpio_refresh();
      audio_status_set("Requesting server GPIO inventory. Reopen Add > External when refreshed.");
      return;
   }
   GtkWidget *dialog=gtk_dialog_new_with_buttons(existing?"GPIO Properties":"Select GPIO Chip and Line",
                   NULL,GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,
                   existing?(!strcmp(existing->source,"routing")?"Apply":"Close"):"Create",GTK_RESPONSE_OK,NULL);
   GtkWidget *grid=gtk_grid_new();
   gtk_grid_set_row_spacing(GTK_GRID(grid),6);
   gtk_grid_set_column_spacing(GTK_GRID(grid),9);
   gtk_container_set_border_width(GTK_CONTAINER(grid),12);
   gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),grid,TRUE,TRUE,0);
   GtkWidget *name=gtk_entry_new(),*pin_label=gtk_entry_new(),*chip=gtk_combo_box_text_new(),*line=gtk_combo_box_text_new();
   GtkWidget *output=gtk_check_button_new_with_label("Output (otherwise input)");
   GtkWidget *invert=gtk_check_button_new_with_label("Active-low");
   GtkWidget *safe=gtk_check_button_new_with_label("Safe value = 1");
   GtkWidget *bias=gtk_combo_box_text_new();
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(bias),"0","As-is (default)");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(bias),"1","Pull-up");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(bias),"2","Pull-down");
   gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(bias),"3","Bias disabled");
   gtk_combo_box_set_active_id(GTK_COMBO_BOX(bias),"0");
   g_signal_connect(output,"toggled",G_CALLBACK(srvgpio_output_direction_changed),bias);
   const char *labels[]={"Block name","Server GPIO chip","GPIO line"};
   GtkWidget *fields[]={name,chip,line};
   for (int i=0;i<(existing?3:2);i++) {
      GtkWidget *label=gtk_label_new(labels[i]);
      gtk_widget_set_halign(label,GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid),label,0,i,1,1);
      gtk_grid_attach(GTK_GRID(grid),fields[i],1,i,1,1);
   }
   for (guint i=0;i<srvgpio_model.chips->len;i++) {
      const srvgpio_chip_t *c=g_ptr_array_index(srvgpio_model.chips,i);
      gchar *label=g_strdup_printf("%s — %s (%u lines)",c->path,c->label,c->lines);
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(chip),c->path,label);
      g_free(label);
   }
   srvgpio_pin_picker_t picker={0};
   if (!existing) {
      GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                     GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
      gtk_widget_set_size_request(scroll,-1,340);
      picker.grid=GTK_GRID(gtk_grid_new());
      picker.selection=GTK_COMBO_BOX_TEXT(line);
      gtk_grid_set_column_spacing(picker.grid,5);
      gtk_grid_set_row_spacing(picker.grid,5);
      gtk_container_add(GTK_CONTAINER(scroll),GTK_WIDGET(picker.grid));
      gtk_grid_attach(GTK_GRID(grid),scroll,0,2,2,1);
      gtk_widget_set_tooltip_text(scroll,
         "Chip-relative GPIO offsets, not physical header pin numbers");
      g_signal_connect(chip,"changed",
                       G_CALLBACK(srvgpio_pin_picker_refresh),&picker);
   } else {
      g_signal_connect(chip,"changed",G_CALLBACK(srvgpio_fill_lines),line);
   }
   gtk_combo_box_set_active(GTK_COMBO_BOX(chip),0);
   if (!existing && *srvgpio_preferred_chip)
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(chip),srvgpio_preferred_chip);
   if (existing) {
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(chip),existing->chip);
      /* A claimed line is intentionally hidden from the add dialog. Show
       * it explicitly in read-only Properties instead of displaying line 0. */
      gchar *offset=g_strdup_printf("%u",existing->offset);
      if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(line),offset)) {
         gchar *claim=g_strdup_printf("%u — owned by %s",existing->offset,
                                     existing->owner[0]?existing->owner:"server");
         gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(line),offset,claim);
         gtk_combo_box_set_active_id(GTK_COMBO_BOX(line),offset);
         g_free(claim);
      }
      g_free(offset);
   }
   gtk_grid_attach(GTK_GRID(grid),output,1,3,1,1);
   gtk_grid_attach(GTK_GRID(grid),invert,1,4,1,1);
   gtk_grid_attach(GTK_GRID(grid),safe,1,5,1,1);
   GtkWidget *alias_title=gtk_label_new("Pin label");
   gtk_widget_set_halign(alias_title,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),alias_title,0,9,1,1);
   gtk_grid_attach(GTK_GRID(grid),pin_label,1,9,1,1);
   gtk_entry_set_placeholder_text(GTK_ENTRY(pin_label),"e.g. PTT, COS, Fan relay");
   GtkWidget *bias_label=gtk_label_new("Input bias");
   gtk_widget_set_halign(bias_label,GTK_ALIGN_START);
   gtk_grid_attach(GTK_GRID(grid),bias_label,0,6,1,1);
   gtk_grid_attach(GTK_GRID(grid),bias,1,6,1,1);
   GtkWidget *note=gtk_label_new(existing?
      "Edit the named pin in place. Line offset and chip are locked to preserve existing wires; the server checks and safely reconfigures direction, bias and polarity.":
      "Select an available GPIO by chip-relative offset. Outputs start at their safe value; the server validates input pull bias when claiming the line.");
   gtk_label_set_line_wrap(GTK_LABEL(note),TRUE);
   gtk_grid_attach(GTK_GRID(grid),note,0,7,2,1);
   if (existing) {
      gtk_entry_set_text(GTK_ENTRY(name),existing->id);
      gtk_entry_set_text(GTK_ENTRY(pin_label),existing->pin_label[0]?existing->pin_label:existing->id);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(output),existing->output);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(invert),existing->active_low);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(safe),existing->safe);
      gchar *saved_bias=g_strdup_printf("%u",existing->bias);
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(bias),saved_bias);
      g_free(saved_bias);
      GtkWidget *state=gtk_label_new(existing->fault?"FAULT":!existing->online?"OFFLINE":
                             !existing->observed?"Value unknown":existing->value?"HIGH":"LOW");
      gtk_grid_attach(GTK_GRID(grid),state,1,8,1,1);
      gtk_widget_set_sensitive(name,FALSE);
      gtk_widget_set_sensitive(chip,FALSE);
      gtk_widget_set_sensitive(line,FALSE);
      const gboolean editable=!strcmp(existing->source,"routing");
      gtk_widget_set_sensitive(output,editable);
      gtk_widget_set_sensitive(invert,editable);
      gtk_widget_set_sensitive(safe,editable);
      gtk_widget_set_sensitive(bias,editable && !existing->output);
   }
   gtk_widget_show_all(dialog);
   const gint response=gtk_dialog_run(GTK_DIALOG(dialog));
   if (response==GTK_RESPONSE_OK && existing && !strcmp(existing->source,"routing")) {
      const char *alias=gtk_entry_get_text(GTK_ENTRY(pin_label));
      const gboolean out=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(output));
      const gboolean low=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(invert));
      const gboolean initial=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(safe));
      const char *pull=gtk_combo_box_get_active_id(GTK_COMBO_BOX(bias));
      const guint bias_value=pull?(guint)atoi(pull):0;
      if(alias && *alias && (strcmp(alias,existing->pin_label) ||
         out!=existing->output || low!=existing->active_low ||
         initial!=existing->safe || bias_value!=existing->bias)) {
         dict *arg=dict_new();
         dict_add(arg,"name",existing->id);
         dict_add(arg,"pin_label",alias);
         dict_add_bool(arg,"output",out);
         dict_add_bool(arg,"active_low",low);
         dict_add_bool(arg,"safe",initial);
         dict_add(arg,"bias",pull?pull:"0");
         char *json=dict2json(arg);
         if(!srvgpio_send("gpio-update",json))
            audio_status_set("Unable to send GPIO pin settings update");
         else audio_status_set("GPIO pin reconfiguration requested; awaiting server confirmation.");
         free(json);dict_free(arg);
      }
   } else if (response==GTK_RESPONSE_OK && !existing) {
      const char *id=gtk_entry_get_text(GTK_ENTRY(name));
      const char *path=gtk_combo_box_get_active_id(GTK_COMBO_BOX(chip));
      const char *offset=gtk_combo_box_get_active_id(GTK_COMBO_BOX(line));
      if (id && *id && path && offset) {
         dict *arg=dict_new();
         dict_add(arg,"name",id);
         /* The stable id is independent of the operator-facing name. */
         const char *alias=gtk_entry_get_text(GTK_ENTRY(pin_label));
         if (alias && *alias) dict_add(arg,"pin_label",alias);
         dict_add(arg,"chip",path);
         dict_add(arg,"offset",offset);
         dict_add(arg,"device_class",klass?klass:"gpio");
         dict_add_bool(arg,"output",gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(output)));
         dict_add_bool(arg,"active_low",gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(invert)));
         dict_add_bool(arg,"safe",gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(safe)));
         const char *selected_bias=gtk_combo_box_get_active_id(GTK_COMBO_BOX(bias));
         dict_add(arg,"bias",selected_bias?selected_bias:"0");
         char *json=dict2json(arg);
         if (!srvgpio_send("gpio-configure",json)) {
            audio_status_set("Unable to send server GPIO configuration");
         } else {
            g_strlcpy(graph_editor_active->place_gpio_pending,id,
               sizeof(graph_editor_active->place_gpio_pending));
            audio_status_set("GPIO requested; waiting for server confirmation before placement.");
         }
         free(json);
         dict_free(arg);
      }
   }
   gtk_widget_destroy(dialog);
}
static void srvgpio_add_menu(GtkMenuItem *item,gpointer kind) {
   (void)item;
   srvgpio_dialog((const char *)kind,NULL);
}
static void srvgpio_properties_menu(GtkMenuItem *item,gpointer data) {
   (void)item;
   srvgpio_dialog(NULL,(const srvgpio_block_t *)data);
}
static void srvgpio_remove_menu(GtkMenuItem *item,gpointer data) {
   (void)item;
   const srvgpio_block_t *b=data;
   if (b && !strcmp(b->source,"routing"))
      (void)srvgpio_send("gpio-remove",b->id);
}
static void srvgpio_toggle_menu(GtkMenuItem *item,gpointer data) {
   (void)item;
   const srvgpio_block_t *b=data;
   if (!b || !b->output || !b->online || strcmp(b->source,"routing")) return;
   dict *arg=dict_new();
   dict_add(arg,"name",b->id);
   dict_add_bool(arg,"value",b->value<=0);
   char *json=dict2json(arg);
   (void)srvgpio_send("gpio-set",json);
   free(json);dict_free(arg);
}
static void srvgpio_flush_positions(void) {
   for (guint i=0;srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
      srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
      if (!b->moved || strcmp(b->source,"routing")) continue;
      dict *data=dict_new();
      dict_add(data,"name",b->id);
      dict_add_double(data,"x",b->x);
      dict_add_double(data,"y",b->y);
      char *json=dict2json(data);
      if (srvgpio_send("gpio-move",json)) b->moved=FALSE;
      else audio_status_set("Unable to save GPIO graph position on server");
      free(json);dict_free(data);
   }
}
static gboolean srvgpio_link_edit(guint from,unsigned from_pin,guint to,unsigned to_pin,
                                     gboolean enable) {
   const guint base=audio_trunk_base()+
         (audio_document ? audio_document->trunk_count*2u : 0u);
   const guint count=srvgpio_controller_count();
   if (from<base || to<base || from>=base+count || to>=base+count)
      return FALSE;
   const srvgpio_block_t *a=NULL,*b=NULL;
   guint source_pin=G_MAXUINT,target_pin=G_MAXUINT;
   if(!srvgpio_controller_port_decode(from-base,from_pin,&a,&source_pin) ||
      !srvgpio_controller_port_decode(to-base,to_pin,&b,&target_pin) ||
      !a || !b || target_pin!=0 || !b->output ||
      !strcmp(a->id,b->id) ||
      (source_pin!=1 && source_pin!=3 && source_pin!=4) ||
      (source_pin>=3 && strcmp(a->klass,"relay")))
      return FALSE;
   dict *data=dict_new();
   dict_add(data,"source",a->id);
   dict_add(data,"target",b->id);
   dict_add_int(data,"source_pin",source_pin);
   char *json=dict2json(data);
   gboolean queued=srvgpio_send(enable?"gpio-connect":"gpio-disconnect",json);
   free(json);dict_free(data);
   if(queued) audio_status_set("GPIO control wire requested; server confirmation pending.");
   return queued;
}
/* One visual block owns every configured line from a chip. The editor
 * still edits individual hardware leases so names, polarity and safe values
 * can be changed without renumbering any saved Boolean endpoints. */
static void srvgpio_controller_dialog(guint controller) {
   const char *current_chip=srvgpio_controller_chip(controller);
   if (!current_chip) return;
   char chip[256];
   g_strlcpy(chip,current_chip,sizeof(chip));
   GtkWidget *dialog=gtk_dialog_new_with_buttons(
      "GPIO Controller Pins",NULL,GTK_DIALOG_MODAL,
      "_Close",GTK_RESPONSE_CLOSE,
      "Edit Pin…",GTK_RESPONSE_APPLY,
      "Add Pin…",GTK_RESPONSE_ACCEPT,NULL);
   gtk_dialog_add_button(GTK_DIALOG(dialog),"_Toggle Output",GTK_RESPONSE_YES);
   gtk_dialog_add_button(GTK_DIALOG(dialog),"_Remove Pin",GTK_RESPONSE_REJECT);
   GtkWidget *body=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
   GtkWidget *label=gtk_label_new(chip);
   gtk_label_set_xalign(GTK_LABEL(label),0.);
   gtk_container_set_border_width(GTK_CONTAINER(body),12);
   gtk_box_pack_start(GTK_BOX(body),label,FALSE,FALSE,4);
   GtkWidget *picker=gtk_combo_box_text_new();
   const guint count=srvgpio_controller_lines(controller);
   for(guint i=0;i<count;i++) {
      const srvgpio_block_t *b=srvgpio_controller_line(controller,i);
      char *name=g_strdup_printf("GPIO %u  %s  (%s, %s)",
            b->offset,b->pin_label[0]?b->pin_label:b->id,
            b->output?"OUT":"IN",
            b->online?"online":"offline");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(picker),b->id,name);
      g_free(name);
   }
   gtk_combo_box_set_active(GTK_COMBO_BOX(picker),0);
   gtk_box_pack_start(GTK_BOX(body),picker,FALSE,FALSE,4);
   gtk_widget_show_all(body);
   const gint answer=gtk_dialog_run(GTK_DIALOG(dialog));
   const char *selected=gtk_combo_box_get_active_id(GTK_COMBO_BOX(picker));
   char *id=g_strdup(selected);
   gtk_widget_destroy(dialog);
   if(answer==GTK_RESPONSE_ACCEPT) {
      g_strlcpy(srvgpio_preferred_chip,chip,sizeof(srvgpio_preferred_chip));
      srvgpio_dialog("gpio",NULL);
      srvgpio_preferred_chip[0]=0;
   }
   else if(id && (answer==GTK_RESPONSE_APPLY ||
                  answer==GTK_RESPONSE_REJECT || answer==GTK_RESPONSE_YES)) {
      for(guint i=0;srvgpio_model.blocks && i<srvgpio_model.blocks->len;i++) {
         const srvgpio_block_t *b=g_ptr_array_index(srvgpio_model.blocks,i);
         if(strcmp(b->id,id)) continue;
         if(answer==GTK_RESPONSE_APPLY) srvgpio_dialog(NULL,b);
         else if(answer==GTK_RESPONSE_YES) {
            if(b->output) srvgpio_toggle_menu(NULL,(gpointer)b);
            else audio_status_set("Selected pin is configured as an input.");
         } else if(!strcmp(b->source,"routing")) {
            GtkWidget *confirm=gtk_message_dialog_new(NULL,GTK_DIALOG_MODAL,
                  GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
                  "Remove GPIO %u (%s) from this controller?",b->offset,
                  b->pin_label[0]?b->pin_label:b->id);
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),
                  "The server refuses removal while this pin still has wires. "
                  "All other pins on the chip remain configured.");
            gtk_dialog_add_buttons(GTK_DIALOG(confirm),"_Cancel",GTK_RESPONSE_CANCEL,
                                   "_Remove",GTK_RESPONSE_ACCEPT,NULL);
            const gint response=gtk_dialog_run(GTK_DIALOG(confirm));
            gtk_widget_destroy(confirm);
            if(response==GTK_RESPONSE_ACCEPT)
               srvgpio_remove_menu(NULL,(gpointer)b);
         }
         break;
      }
   }
   g_free(id);
}
static void srvgpio_controller_menu(GdkEventButton *event,guint controller) {
   /* Right click remains a normal block context action, not one menu per
    * physical line. A single Pin Manager contains each configured socket. */
   if(controller>=srvgpio_controller_count()) return;
   srvgpio_controller_dialog(controller);
}


/* Only the canvas adapter knows how to lay out its graph and trunk index. */
static void srvgpio_symbols_draw(cairo_t *cr,const server_audio_view_t *graph) {
   if (!graph) return;
   const guint base=audio_trunk_base()+(audio_document?audio_document->trunk_count*2u:0);
   srvgpio_model_paint(cr,graph->nodes,graph->count,base);
}
