// SPDX-License-Identifier: GPL-2.0-only
/* Private local API tokens. Do not use generic client_settings: it is
 * routinely exported as plaintext configuration and DB backups. */
#include <rrclient/api.keys.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <errno.h>
#include <string.h>

#define RR_API_KEYS_GROUP "providers"
#define RR_API_KEYS_LIMIT 8192

static gchar *credential_path(void) {
   return g_build_filename(g_get_user_config_dir(),"rustyrig","api-keys.ini",NULL);
}
gboolean rrclient_api_key_valid_id(const char *id) {
   if(!id || !*id || strlen(id)>80)return FALSE;
   for(const unsigned char *p=(const unsigned char *)id;*p;p++)
      if(!g_ascii_isalnum(*p) && *p!='.' && *p!='-' && *p!='_')return FALSE;
   return TRUE;
}
static GKeyFile *load_keys(GError **error) {
   GKeyFile *key=g_key_file_new();
   gchar *path=credential_path();
   GStatBuf st;
   if(g_lstat(path,&st)==0) {
#ifndef G_OS_WIN32
      /* Reject symlinks and overly broad permissions rather than leak tokens. */
      if(!S_ISREG(st.st_mode) || (st.st_mode & 077)) {
         g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_ACCES,
                             "API key file must be regular and private (0600)");
         g_key_file_unref(key);g_free(path);return NULL;
      }
#endif
      if(!g_key_file_load_from_file(key,path,G_KEY_FILE_NONE,error)) {
         g_key_file_unref(key);g_free(path);return NULL;
      }
   } else if(errno!=ENOENT) {
      g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),
                  "Cannot inspect API key file: %s",g_strerror(errno));
      g_key_file_unref(key);g_free(path);return NULL;
   }
   g_free(path);
   return key;
}
static gboolean store_keys(GKeyFile *key,GError **error) {
   gchar *path=credential_path();
   gchar *dir=g_path_get_dirname(path);
   gboolean ok=FALSE;
   if(g_mkdir_with_parents(dir,0700)<0) {
      g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),
                  "Cannot create private key directory: %s",g_strerror(errno));
   } else {
      gsize length=0;
      gchar *data=g_key_file_to_data(key,&length,error);
      if(data) {
         /* Atomic replacement; the resulting file is private from creation. */
         ok=g_file_set_contents_full(path,data,(gssize)length,
               G_FILE_SET_CONTENTS_CONSISTENT,0600,error);
         memset(data,0,length);
         g_free(data);
      }
   }
   g_free(dir);g_free(path);
   return ok;
}
gchar *rrclient_api_key_get(const char *id) {
   if(!rrclient_api_key_valid_id(id))return NULL;
   GKeyFile *key=load_keys(NULL);
   if(!key)return NULL;
   gchar *result=g_key_file_get_string(key,RR_API_KEYS_GROUP,id,NULL);
   g_key_file_unref(key);
   return result;
}
gboolean rrclient_api_key_set(const char *id,const char *value,GError **error) {
   if(!rrclient_api_key_valid_id(id) || !value || !*value ||
      strlen(value)>RR_API_KEYS_LIMIT) {
      g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
                          "Invalid provider identifier or API key length");
      return FALSE;
   }
   GKeyFile *key=load_keys(error);
   if(!key)return FALSE;
   g_key_file_set_string(key,RR_API_KEYS_GROUP,id,value);
   gboolean ok=store_keys(key,error);
   g_key_file_unref(key);
   return ok;
}
gboolean rrclient_api_key_remove(const char *id,GError **error) {
   if(!rrclient_api_key_valid_id(id)) {
      g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,
                          "Invalid provider identifier");
      return FALSE;
   }
   GKeyFile *key=load_keys(error);
   if(!key)return FALSE;
   (void)g_key_file_remove_key(key,RR_API_KEYS_GROUP,id,NULL);
   gboolean ok=store_keys(key,error);
   g_key_file_unref(key);
   return ok;
}
gchar **rrclient_api_key_list(void) {
   GKeyFile *key=load_keys(NULL);
   if(!key)return g_new0(gchar *,1);
   gchar **ids=g_key_file_get_keys(key,RR_API_KEYS_GROUP,NULL,NULL);
   g_key_file_unref(key);
   return ids?ids:g_new0(gchar *,1);
}
