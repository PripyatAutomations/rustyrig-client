// SPDX-License-Identifier: GPL-2.0-only
/* Native, dependency-free UI-schema consistency test. No GTK event loop. */
#include <rrclient/modem.ui.h>
#include <rrclient/modem.capabilities.h>
#include <assert.h>
#include <stdio.h>

int main(void) {
   for (size_t i = 0; i < rr_modem_descriptor_count(); ++i) {
      const rr_modem_descriptor_t *worker = rr_modem_descriptor_at(i);
      const rr_modem_ui_descriptor_t *ui = rr_modem_ui_find(worker->engine);
      assert(ui && ui->engine && ui->display_name && ui->rx_pin_label);
      assert(ui->modes && *ui->modes);
      assert(ui->min_value <= ui->default_value &&
             ui->default_value <= ui->max_value);
      assert(rr_modem_ui_mode_supported(ui, rr_modem_ui_default_mode(ui)));
      assert(rr_modem_ui_default_value(ui) == ui->default_value);
      assert(rr_modem_ui_value_allowed(ui, ui->default_value));
   }
   const rr_modem_ui_descriptor_t *olivia = rr_modem_ui_find("olivia");
   assert(olivia && rr_modem_ui_has_parameter(olivia));
   assert(rr_modem_ui_has_mode_choice(olivia));
   assert(!strcmp(rr_modem_ui_default_mode(olivia), "8"));
   assert(!rr_modem_ui_mode_supported(olivia, "bogus"));
   assert(!strcmp(olivia->value_label, "Bandwidth (Hz)"));
   assert(rr_modem_ui_has_value_choices(olivia));
   assert(rr_modem_ui_value_allowed(olivia, 125));
   assert(rr_modem_ui_value_allowed(olivia, 2000));
   assert(!rr_modem_ui_value_allowed(olivia, 400));
   const rr_modem_ui_descriptor_t *contestia = rr_modem_ui_find("contestia");
   assert(contestia && rr_modem_ui_has_value_choices(contestia));
   assert(!rr_modem_ui_value_allowed(contestia, 1800));
   const rr_modem_ui_descriptor_t *ft8 = rr_modem_ui_find("ft8");
   assert(ft8 && !rr_modem_ui_has_parameter(ft8));
   assert(!rr_modem_ui_has_mode_choice(ft8));
   assert(!*rr_modem_ui_default_mode(ft8));
   assert(rr_modem_ui_find("unrecognized-worker") == NULL);
   puts("PASS: shared modem descriptors and dynamic GUI fields");
   return 0;
}
