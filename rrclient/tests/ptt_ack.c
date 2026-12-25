// This is part of RustyRig: https://github.com/PripyatAutomations/rustyrig-fw
// SPDX-License-Identifier: GPL-2.0-only
// See doc/LICENSE for the full GNU General Public License version 2 text.
#include <assert.h>
#include "rrclient/events.c"
#include "rrclient/frontend.c"

bool dying, restarting;
time_t now;
const char *login_user = NULL;
rrconn_t *ws_conn;
enum GuiMode ui_mode;
void rrclient_supervision_clear(rrconn_t *client) {
   (void)client;
}

static unsigned confirmations;
static unsigned room_list_requests;
static unsigned room_rejoin_calls;
static char listed_rooms[128];
static bool confirmed;
static dict *observed;
bool ui_print(const char *window, const char *fmt, ...) {
   return true;
}

bool cmd_list(int argc, char **args) {
   assert(argc == 0 && args == NULL);
   room_list_requests++;

   return false;
}

const char *rrclient_media_active_room(void) {
   return "#site-rig0";
}

const struct rr_client_media_chan *rrclient_media_current_channel(bool tx) {
   return NULL;
}

char vfo_state_get_active(void) {
   return 'A';
}

bool vfo_set_dict(const char *vfo, dict *d) {
   assert(!vfo);

   if (dict_get_type(d, "cat.state.ptt") != VAL_END) {
      dict_add_bool(observed, "ptt", dict_get_bool(d, "cat.state.ptt", false));
      dict_add(observed, "vfo", dict_get(d, "cat.state.vfo", "A"));
   }

   return false;
}

static unsigned server_grants;
static char server_grant_room[128], server_grant_vfo;
static bool server_grant_state;
void rrclient_media_ptt_confirmed(const char *room, char vfo, bool active) {
   server_grants++;
   snprintf(server_grant_room, sizeof(server_grant_room), "%s", room);
   server_grant_vfo = vfo;
   server_grant_state = active;
}
bool userlist_add_or_update(dict *d) {
   return true;
}
void userlist_ptt_released(const char *name, const char *room, char vfo) {
   (void)name;
   (void)room;
   (void)vfo;
}
void vfo_note_ptt_fault(const char *room, char vfo, const char *reason) {
   (void)room;
   (void)vfo;
   (void)reason;
}

void userlist_clear_all(void) {
}

void rrclient_rooms_clear(void) {
}

void rrclient_rooms_disconnect(void) {
}

void rrclient_rooms_set_available(const char *rooms) {
   snprintf(listed_rooms, sizeof(listed_rooms), "%s", rooms ? rooms : "");
}

const char *rrclient_room_available_iter(unsigned int index) {
   (void)index;

   return NULL;
}

void rrclient_rooms_rejoin_available(void) {
   room_rejoin_calls++;
}

const char *ui_active_window_name(void) {
   return "status";
}

void Log(logpriority_t priority, const char *subsys, const char *fmt, ...) {
}

static void acknowledge(bool active) {
   confirmations++;
   confirmed = active;
}

static void connection_update(int state) {
   (void)state;
}

static void ptt_online(bool online) {
   (void)online;
}

int main(void) {
   /* Local Routing PTT is a typed, source-qualified control edge.
    * A server-confirmed key transition may drive that source, but never
    * creates a room transport cable or independently authorizes TX. */
   const rrclient_routing_ptt_signal_t high = rrclient_manual_ptt_signal(true);
   const rrclient_routing_ptt_signal_t low = rrclient_manual_ptt_signal(false);
   assert(!strcmp(high.source, RRCLIENT_ROUTING_PTT_LOCAL));
   assert(!strcmp(low.source, RRCLIENT_ROUTING_PTT_LOCAL));
   assert(high.raised && !low.raised);
   rr_frontend_ops_t ops = {.name = "test", .ptt_set_state = acknowledge, .conn_button_update = connection_update, .ptt_set_online = ptt_online};
   registered_ops = &ops;
   /* LIST is requested only for the authorized RustyRig WebSocket session,
    * never for an IRC network or a connectionless callback. */
   rrconn_t session = {.is_ws = true, .authenticated = true};
   ws_conn = &session;
   login_user = strdup("operator");
   observed = dict_new();
   rrclient_handle_connection("connected", "{\"auth\":{\"user\":\"operator\"}}", NULL, NULL);
   assert(room_list_requests == 0);
   rrclient_handle_connection("authorized", NULL, ws_conn, NULL);
   assert(room_list_requests == 1);
   rrclient_handle_room_list(NULL, "{\"talk\":{\"rooms\":\"#rig #channel\"}}", NULL, NULL);
   assert(!strcmp(listed_rooms, "#rig #channel") && room_rejoin_calls == 1);
   rrclient_handle_cat(NULL, "{\"cat\":{\"cmd\":\"ptt\",\"user\":\"OPERATOR\",\"vfo\":\"A\",\"ptt\":true}}", NULL, NULL);
   /* An authenticated, owner-attributed PTT confirmation must reach the
    * room encoder even before a relay's user roster catches up. */
   rrclient_handle_cat(NULL, "{\"cat\":{\"cmd\":\"ptt\",\"user\":\"OPERATOR\",\"room\":\"#site-rig0\",\"vfo\":\"A\",\"ptt\":true}}", ws_conn, NULL);
   assert(server_grants == 1 && server_grant_state);
   assert(!strcmp(server_grant_room, "#site-rig0") && server_grant_vfo == 'A');
   rrclient_handle_cat(NULL, "{\"cat\":{\"cmd\":\"ptt\",\"user\":\"someone-else\",\"room\":\"#site-rig0\",\"vfo\":\"A\",\"ptt\":true}}", ws_conn, NULL);
   assert(server_grants == 1);
   rrclient_handle_cat(NULL, "{\"cat\":{\"room\":\"#site-rig0\",\"state\":{\"ptt\":true,\"vfo\":\"A\"}}}", ws_conn, NULL);
   assert(server_grants == 1); /* Anonymous rig state cannot grant TX. */
   assert(confirmations == 1 && confirmed);
   assert(dict_get_bool(observed, "ptt", false));
   assert(!strcmp(dict_get(observed, "vfo", ""), "A"));
   rrclient_handle_cat(NULL, "{\"cat\":{\"cmd\":\"ptt\",\"user\":\"other\",\"vfo\":\"A\",\"ptt\":true}}", NULL, NULL);
   rrclient_handle_cat(NULL, "{\"cat\":{\"cmd\":\"ptt\",\"user\":\"operator\",\"vfo\":\"B\",\"ptt\":true}}", NULL, NULL);
   rrclient_handle_cat(NULL, "{\"cat\":{\"state\":{\"vfo\":\"A\",\"freq\":14075000}}}", NULL, NULL);
   assert(confirmations == 1);
   rrclient_handle_userinfo(NULL, "{\"talk\":{\"user\":\"operator\",\"tx\":true,\"ptt-vfo\":\"A\"}}", NULL, NULL);
   /* CAT and userinfo may echo the same grant via separate relay paths.
    * A duplicate confirmation must not toggle PTT a second time. */
   assert(confirmations == 1 && confirmed);
   rrclient_handle_userinfo(NULL, "{\"talk\":{\"user\":\"other\",\"tx\":false}}", NULL, NULL);
   assert(confirmations == 1);
   rrclient_handle_userinfo(NULL, "{\"talk\":{\"user\":\"operator\",\"tx\":false}}", NULL, NULL);
   assert(confirmations == 2 && !confirmed);
   dict_free(observed);
   registered_ops = NULL;
   puts("PASS: room-list request after auth and native PTT confirmation/ownership handling");
}

void vfo_state_disconnect(void) {
}
