/* UCRT64 client compatibility for the globbing currently used by RustyRig:
 * '*' and '?' with flags == 0. The Unix implementation wins via -idirafter. */
#ifndef RRCLIENT_WIN_FNMATCH_H
#define RRCLIENT_WIN_FNMATCH_H
#ifdef _WIN32
#include <glib.h>
#define FNM_NOMATCH 1
static inline int fnmatch(const char *pattern, const char *candidate, int flags) {
   if (flags != 0 || !pattern || !candidate) {
      return FNM_NOMATCH;
   }
   return g_pattern_match_simple(pattern, candidate) ? 0 : FNM_NOMATCH;
}
#else
#include_next <fnmatch.h>
#endif
#endif
