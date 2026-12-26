//
// rrclient/ws.auth.c
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// Do not pay money for this, except donations to the project, if you wish to.
// The software is not for sale. It is freely available, always.
//
// Licensed under MIT license, if built without mongoose or GPL if built with.

#include "build_config.h" /* VERSION/HARDWARE come from the client profile. */
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <openssl/crypto.h>
#include <time.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <librrprotocol/crypto.h>
#include <librustyaxe/core.h>
#include <librustyaxe/transport.h>
#include <librrprotocol/rrprotocol.h>

extern dict *cfg;
extern time_t now;
extern const char *server_name;
extern char session_token[HTTP_TOKEN_LEN + 1]; // Compatibility view of the selected native connection

/* Native keys are user+server scoped and created with owner-only permissions.
 * A successful enrollment ACK is stored separately from the private key so a
 * failed first enrollment can still fall back to the bootstrap password. */
#ifndef _WIN32
static char *ws_identity_path(const char *user, bool enrolled) {
   if (!user || !*user || !server_name || !*server_name) return NULL;
   char *identity = g_strdup_printf("%s\n%s", server_name, user);
   if (!identity) return NULL;
   char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, identity, -1);
   g_free(identity);
   if (!digest) return NULL;
   char *dir = g_build_filename(g_get_user_config_dir(), "rustyrig", "keys", NULL);
   char *name = g_strdup_printf("%s.%s", digest, enrolled ? "enrolled" : "pem");
   char *path = dir && name ? g_build_filename(dir, name, NULL) : NULL;
   g_free(name);
   g_free(digest);
   g_free(dir);
   return path;
}

static bool ws_ensure_private_directory(const char *path) {
   char *dir = g_path_get_dirname(path);
   bool ok = dir && g_mkdir_with_parents(dir, 0700) == 0;
   struct stat st;
   if (ok) ok = lstat(dir, &st) == 0 && S_ISDIR(st.st_mode) &&
                st.st_uid == geteuid() && !(st.st_mode & 0077);
   g_free(dir);
   return ok;
}

static rr_crypto_key_t *ws_local_identity(const char *user, bool create) {
   char *path = ws_identity_path(user, false);
   if (!path || !ws_ensure_private_directory(path)) {
      g_free(path);
      return NULL;
   }
   struct stat st;
   rr_crypto_key_t *key = NULL;
   if (lstat(path, &st) == 0) {
      if (S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 0077))
         key = rr_crypto_key_load_pem(path);
   } else if (errno == ENOENT && create) {
      key = rr_crypto_ed25519_generate();
      int fd = key ? open(path, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600) : -1;
      if (fd < 0) {
         rr_crypto_key_free(key);
         key = NULL;
      } else {
         FILE *out = fdopen(fd, "w");
         bool saved = out && rr_crypto_key_write_pem_stream(key, out);
         if (out) {
            if (fflush(out) != 0 || fsync(fileno(out)) != 0) saved = false;
            if (fclose(out) != 0) saved = false;
         } else close(fd);
         if (!saved) {
            unlink(path);
            rr_crypto_key_free(key);
            key = NULL;
         }
      }
   }
   g_free(path);
   return key;
}

static char *ws_identity_key_id(const unsigned char raw[32]) {
   char *digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, raw, 32);
   if (!digest) return NULL;
   char *id = g_strdup_printf("device-%.24s", digest);
   g_free(digest);
   return id;
}

static bool ws_identity_enrolled(const char *user) {
   char *path = ws_identity_path(user, true);
   char *private_path = ws_identity_path(user, false);
   struct stat marker, key;
   bool ok = path && private_path && lstat(path, &marker) == 0 &&
             S_ISREG(marker.st_mode) && marker.st_uid == geteuid() &&
             !(marker.st_mode & 0077) && lstat(private_path, &key) == 0 &&
             S_ISREG(key.st_mode) && key.st_uid == geteuid() &&
             !(key.st_mode & 0077);
   g_free(path);
   g_free(private_path);
   return ok;
}

static bool ws_send_key_proof(rrconn_t *cptr, const char *user, const char *nonce) {
   if (!cptr || !user || !nonce || !*nonce || !cptr->native_transport ||
       !(rr_transport_capabilities(cptr->native_transport) & RR_TRANSPORT_TLS_AUTHENTICATED) ||
       !ws_identity_enrolled(user)) return false;
   rr_crypto_key_t *key = ws_local_identity(user, false);
   unsigned char public_key[32], signature[64];
   bool ok = key && rr_crypto_ed25519_public_bytes(key, public_key);
   char *id = ok ? ws_identity_key_id(public_key) : NULL;
   char *payload = id ? g_strdup_printf("rustyrig-key-login-v1\n%s\n%s\n%s", user, nonce, cptr->token) : NULL;
   ok = payload && rr_crypto_ed25519_sign(key, payload, strlen(payload), signature);
   char *encoded = ok ? g_base64_encode(signature, sizeof(signature)) : NULL;
   dict *msg = encoded ? dict_new() : NULL;
   if (msg) {
      dict_add(msg, "msg.type", "auth");
      dict_add(msg, "auth.cmd", "key-proof");
      dict_add(msg, "auth.method", "ed25519-v1");
      dict_add(msg, "auth.user", user);
      dict_add(msg, "auth.key-id", id);
      dict_add(msg, "auth.signature", encoded);
      dict_add(msg, "auth.token", cptr->token);
      ok = ws_send_dict(NULL, cptr, msg, WEBSOCKET_OP_TEXT);
      dict_free(msg);
   } else ok = false;
   OPENSSL_cleanse(signature, sizeof(signature));
   g_free(encoded);
   g_free(payload);
   g_free(id);
   rr_crypto_key_free(key);
   return ok;
}

static bool ws_enroll_native_identity(rrconn_t *cptr, const char *user) {
   if (!cptr || !cptr->authenticated || !user || !strcasecmp(user, "guest") || ws_identity_enrolled(user) ||
       !cptr->native_transport ||
       !(rr_transport_capabilities(cptr->native_transport) & RR_TRANSPORT_TLS_AUTHENTICATED))
      return false;
   rr_crypto_key_t *key = ws_local_identity(user, true);
   unsigned char public_key[32], signature[64];
   bool ok = key && rr_crypto_ed25519_public_bytes(key, public_key);
   char *id = ok ? ws_identity_key_id(public_key) : NULL;
   char *b64 = ok ? g_base64_encode(public_key, sizeof(public_key)) : NULL;
   char *payload = b64 ? g_strdup_printf("rustyrig-enroll-key-v1\n%s\n%s\n%s", user, cptr->token, b64) : NULL;
   ok = payload && rr_crypto_ed25519_sign(key, payload, strlen(payload), signature);
   char *sig = ok ? g_base64_encode(signature, sizeof(signature)) : NULL;
   dict *msg = sig ? dict_new() : NULL;
   if (msg) {
      dict_add(msg, "msg.type", "auth");
      dict_add(msg, "auth.cmd", "enroll-key");
      dict_add(msg, "auth.user", user);
      dict_add(msg, "auth.token", cptr->token);
      dict_add(msg, "auth.key-id", id);
      dict_add(msg, "auth.public-key", b64);
      dict_add(msg, "auth.signature", sig);
      ok = ws_send_dict(NULL, cptr, msg, WEBSOCKET_OP_TEXT);
      dict_free(msg);
   } else ok = false;
   OPENSSL_cleanse(signature, sizeof(signature));
   g_free(sig); g_free(payload); g_free(id); g_free(b64);
   rr_crypto_key_free(key);
   return ok;
}

static bool ws_mark_identity_enrolled(const char *user, const char *key_id) {
   rr_crypto_key_t *key = ws_local_identity(user, false);
   unsigned char public_key[32];
   bool valid = key && rr_crypto_ed25519_public_bytes(key, public_key);
   char *expected = valid ? ws_identity_key_id(public_key) : NULL;
   char *path = expected && key_id && !strcmp(key_id, expected) ? ws_identity_path(user, true) : NULL;
   bool written = path && ws_ensure_private_directory(path);
   if (written) {
      int fd = open(path, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
      if (fd >= 0) {
         if (close(fd) != 0) {
            unlink(path);
            written = false;
         }
      } else if (errno == EEXIST) {
         struct stat st;
         written = lstat(path, &st) == 0 && S_ISREG(st.st_mode) &&
                   st.st_uid == geteuid() && !(st.st_mode & 0077);
      } else written = false;
   }
   g_free(path); g_free(expected);
   rr_crypto_key_free(key);
   return written;
}


static bool ws_confirm_native_identity(rrconn_t *cptr, const char *user) {
   if (!cptr || !cptr->authenticated || !user || !ws_identity_enrolled(user) ||
       !cptr->native_transport ||
       !(rr_transport_capabilities(cptr->native_transport) & RR_TRANSPORT_TLS_AUTHENTICATED))
      return false;
   rr_crypto_key_t *key = ws_local_identity(user, false);
   unsigned char public_key[32], signature[64];
   bool ok = key && rr_crypto_ed25519_public_bytes(key, public_key);
   char *id = ok ? ws_identity_key_id(public_key) : NULL;
   char *payload = id ? g_strdup_printf("rustyrig-confirm-key-v1\n%s\n%s", user, cptr->token) : NULL;
   ok = payload && rr_crypto_ed25519_sign(key, payload, strlen(payload), signature);
   char *sig = ok ? g_base64_encode(signature, sizeof(signature)) : NULL;
   dict *msg = sig ? dict_new() : NULL;
   if (msg) {
      dict_add(msg, "msg.type", "auth");
      dict_add(msg, "auth.cmd", "confirm-key");
      dict_add(msg, "auth.user", user);
      dict_add(msg, "auth.token", cptr->token);
      dict_add(msg, "auth.key-id", id);
      dict_add(msg, "auth.signature", sig);
      ok = ws_send_dict(NULL, cptr, msg, WEBSOCKET_OP_TEXT);
      dict_free(msg);
   } else ok = false;
   OPENSSL_cleanse(signature, sizeof(signature));
   g_free(sig); g_free(payload); g_free(id);
   rr_crypto_key_free(key);
   return ok;
}

#else
/* The Win64 client retains password login until secure native key storage is available. */
static bool ws_identity_enrolled(const char *user) { (void)user; return false; }
static bool ws_send_key_proof(rrconn_t *c, const char *u, const char *n) { (void)c; (void)u; (void)n; return false; }
static bool ws_enroll_native_identity(rrconn_t *c, const char *u) { (void)c; (void)u; return false; }
static bool ws_mark_identity_enrolled(const char *u, const char *k) { (void)u; (void)k; return false; }
static bool ws_confirm_native_identity(rrconn_t *c, const char *u) { (void)c; (void)u; return false; }
#endif

bool ws_handle_client_auth_msg(rrconn_t *cptr, dict *d) {
   bool rv = true;

   if (!cptr || !d) {
      Log(LOG_WARN, "http.ws", "auth_msg: got msg from cptr:<%p> msg:<%p>", cptr, d);

      return false;
   }

   const char *cmd = dict_get(d, "auth.cmd", NULL);
   const char *nonce = dict_get(d, "auth.nonce", NULL);
   const char *user = dict_get(d, "auth.user", NULL);

   // An auth error (e.g. kicked: invalid login/password) is fatal for this
   // session. Emit an event for the program/UI and don't process further.
   // PARITY: www/js/webui.auth.js webui_parse_auth_msg() error branch
   const char *error = dict_get(d, "auth.error", NULL);

   if (error) {
      event_emit_dict("auth.error", cptr, d);
      rv = true;
      goto cleanup;
   }

   /* Password changes are acknowledged explicitly by the server. Never store the new password until the success reply is received. */
   if (cmd && !strcasecmp(cmd, "password-changed")) {
      event_emit_dict("client.password-change.accepted", cptr, d);
      if (cfg_get_bool("security.prefer-cert-auth", false) && cptr->authenticated && cptr->chatname[0])
         ws_enroll_native_identity(cptr, cptr->chatname);
      goto cleanup;
   }
   if (cmd && !strcasecmp(cmd, "key-enrolled")) {
      const char *enrolled_user = dict_get(d, "auth.user", "");
      if (ws_mark_identity_enrolled(enrolled_user, dict_get(d, "auth.key-id", ""))) {
         if (!ws_confirm_native_identity(cptr, enrolled_user))
            Log(LOG_WARN, "auth.ws", "Device key enrolled for %s, but confirmation could not be sent; check TLS and local key permissions", enrolled_user);
      } else {
         Log(LOG_WARN, "auth.ws", "Device key enrollment acknowledged for %s, but a secure local marker could not be saved; check RustyRig key-directory permissions", enrolled_user);
      }
      goto cleanup;
   }
   if (cmd && !strcasecmp(cmd, "key-confirmed")) {
      Log(LOG_AUDIT, "auth.ws", "Device key confirmed and password login disabled for %s", dict_get(d, "auth.user", ""));
      goto cleanup;
   }
   if (cmd && !strcasecmp(cmd, "key-confirmation-failed")) {
      Log(LOG_WARN, "auth.ws", "Device key confirmation failed; password login remains enabled");
      goto cleanup;
   }
   if (cmd && !strcasecmp(cmd, "key-enrollment-failed")) {
      Log(LOG_WARN, "auth.ws", "Server refused device key enrollment");
      goto cleanup;
   }

   if (cmd && !strcasecmp(cmd, "password-change-failed")) {
      event_emit_dict("client.password-change.failed", cptr, d);
      goto cleanup;
   }

   // Must always send a command and username during auth
   if (!cmd || !user) {
      rv = true;
      goto cleanup;
   }

   if (cmd && strcasecmp(cmd, "challenge") == 0) {
      const char *token = dict_get(d, "auth.token", NULL);
      if (!token || !*token || strlen(token) >= sizeof(cptr->token) ||
          strlen(token) > HTTP_TOKEN_LEN) {
         Log(LOG_WARN, "auth.ws",
             "Rejected malformed authentication challenge from %s: missing or oversized token (max %zu bytes)",
             server_name ? server_name : "(server)",
             MIN(sizeof(cptr->token)-1, (size_t)HTTP_TOKEN_LEN));
         dict_add(d, "auth.error",
                  "Server sent an invalid authentication challenge token. Check client/server protocol versions.");
         event_emit_dict("auth.error", cptr, d);
         rv = false;
         goto cleanup;
      }
      snprintf(cptr->token, sizeof(cptr->token), "%s", token);
      memset(session_token, 0, HTTP_TOKEN_LEN + 1);
      snprintf(session_token, HTTP_TOKEN_LEN + 1, "%s", token);
      const char *login_pass = cptr->server ? cptr->server->pass : get_server_property(server_name, "server.pass");
      Log(LOG_AUDIT, "auth.ws", "Got login challenge from server %s", server_name);

      const char *method = dict_get(d, "auth.method", "");
      bool sent = !strcmp(method, "ed25519-v1")
                  ? ws_send_key_proof(cptr, user, nonce)
                  : !strcmp(method, "tls-password-v1") && ws_send_passwd(cptr, user, login_pass, nonce);
      if (!sent) {
         const bool verified_tls = cptr->native_transport &&
            (rr_transport_capabilities(cptr->native_transport) &
             RR_TRANSPORT_TLS_AUTHENTICATED);
         const char *reason = !verified_tls ?
            "Authentication requires verified TLS. Check the server certificate or SPKI pin." :
            !nonce || !*nonce ?
            "Server challenge has no nonce; cannot safely authenticate." :
            !strcmp(method, "ed25519-v1") && !ws_identity_enrolled(user) ?
            "Server requested a device key not enrolled here. Restore the enrolled key or contact the server administrator." :
            !strcmp(method, "tls-password-v1") && (!login_pass || !*login_pass) ?
            "Server requested password login, but this profile has no password configured." :
            strcmp(method, "ed25519-v1") && strcmp(method, "tls-password-v1") ?
            "Unsupported server authentication method. Update client/server." :
            "Could not send authentication proof. Check key permissions and connection logs.";
         Log(LOG_WARN, "auth.ws", "Cannot authenticate with %s: %s",
             server_name ? server_name : "(server)", reason);
         dict_add(d, "auth.error", reason);
         event_emit_dict("auth.error", cptr, d);
         rv = false;
         goto cleanup;
      }
      event_emit_dict("logging-in", cptr, d);
   } else if (cmd && strcasecmp(cmd, "authorized") == 0) {
      cptr->authenticated = true;
      snprintf(cptr->chatname, sizeof(cptr->chatname), "%s", user);
      event_emit_dict("authorized", cptr, d);

      if (dict_get_bool(d, "auth.password-change-required", false)) {
         event_emit_dict("client.password-change.required", cptr, d);
      } else {
         if (cfg_get_bool("security.prefer-cert-auth", false)) ws_enroll_native_identity(cptr, user);
      }
   }

cleanup:

   return rv;
}

bool ws_send_login(rrconn_t *cptr, const char *login_user) {
   if (!cptr || !login_user || !*login_user) {
      Log(LOG_WARN, "auth.ws", "Cannot send LOGIN: %s",
          !cptr ? "server connection unavailable" :
                  "empty username; set the profile login name");
      return false;
   }
   Log(LOG_INFO, "rrproto.auth", "Sending initial LOGIN!");
   dict *auth_msg = dict_new();

   if (!auth_msg) {
      return false;
   }
   dict_add(auth_msg, "msg.type", "auth");
   dict_add(auth_msg, "auth.cmd", (cfg_get_bool("security.prefer-cert-auth", false) && ws_identity_enrolled(login_user)) ? "key-login" : "login");
   dict_add(auth_msg, "auth.user", login_user);
   bool sent = ws_send_dict(NULL, cptr, auth_msg, WEBSOCKET_OP_TEXT);
   dict_free(auth_msg);

   return sent;
}

// Hashes the user stored password with the server nonce and returns it
/* No reusable password verifier or legacy SHA-1 wire response is sent. The initial password is delivered once over an authenticated TLS channel.
 */
bool ws_send_passwd(rrconn_t *cptr, const char *user, const char *passwd, const char *nonce) {
   if (!cptr || !user || !passwd || !nonce || !*nonce || strlen(passwd) > 256 || !cptr->native_transport ||
       !(rr_transport_capabilities(cptr->native_transport) & RR_TRANSPORT_TLS_AUTHENTICATED)) {
      Log(LOG_WARN, "auth", "TLS-verified connection and valid password are required");

      return false;
   }
   dict *message = dict_new();

   if (!message) {
      return false;
   }
   dict_add(message, "msg.type", "auth");
   dict_add(message, "auth.cmd", "pass");
   dict_add(message, "auth.method", "tls-password-v1");
   dict_add(message, "auth.user", user);
   dict_add(message, "auth.pass", passwd);
   dict_add(message, "auth.token", cptr->token);
   bool sent = ws_send_dict(NULL, cptr, message, WEBSOCKET_OP_TEXT);
   dict_free(message);

   return sent;
}

bool ws_send_logout(rrconn_t *cptr, const char *user, const char *token) {
   if (!user || !token || !cptr) {
      Log(LOG_DEBUG, "auth.ws", "send_logout cptr:<%p> user:<%p> |%s|", cptr, user, user);

      return false;
   }

   dict *auth_msg = dict_new();

   if (!auth_msg) {
      return false;
   }
   dict_add(auth_msg, "msg.type", "auth");
   dict_add(auth_msg, "auth.cmd", "logout");
   dict_add(auth_msg, "auth.user", user);
   dict_add(auth_msg, "auth.token", token);
   bool sent = ws_send_dict(NULL, cptr, auth_msg, WEBSOCKET_OP_TEXT);
   dict_free(auth_msg);

   return sent;
}

bool ws_send_hello(rrconn_t *cptr) {
   if (!cptr) {
      Log(LOG_DEBUG, "auth.ws", "send_hello cptr:<%p>", cptr);

      return false;
   }
   char msgbuf[512];
   const char *codec = "mu08,mu08";
   int rate = 16000;
   dict *hello = dict_new();

   if (!hello) {
      return false;
   }
   dict_add(hello, "msg.type", "hello");
   dict_add(hello, "hello.swver", VERSION);
   dict_add(hello, "hello.hwver", HARDWARE);
   // Connections which aren't ordinary users (e.g. webcam feeds) announce a
   // role; the server flags them and keeps them out of the user lists.
   // PARITY: librrprotocol/srv.http.c (hello.role parsing)
   const char *role = cfg_get("client.role");

   if (role && role[0] != '\0') {
      dict_add(hello, "hello.role", (char *)role);
   }
   bool sent = ws_send_dict(NULL, cptr, hello, WEBSOCKET_OP_TEXT);
   dict_free(hello);

   return sent;
}
